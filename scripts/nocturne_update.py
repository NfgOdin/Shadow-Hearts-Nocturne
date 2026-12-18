#!/usr/bin/env python3
# Written by NFG.
"""Shadow Hearts: Nocturne — Update Checker & Smart Incremental Auto-Updater.

Checks the latest GitHub commit on the user's chosen release channel:
  - 'main'    (Stable, playtest-verified releases)
  - 'nightly' (Opt-in latest features, Koudelka updates & fixes)

Works seamlessly on BOTH Git clones and standalone ZIP / bootstrapper installs.
Preserves all saves, keys.ini, mods, unpacked virtual discs, and portable tools,
and incrementally rebuilds ONLY the games you actually have installed.
"""
from __future__ import annotations

import argparse
import ctypes
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.request
import zipfile

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
REPO_ROOT = os.path.dirname(SCRIPT_DIR)
REPO_SLUG = "NfgOdin/Shadow-Hearts-Nocturne"
VALID_CHANNELS = ("main", "nightly", "NfgOdin", "NfgAnarchy", "NVIDIA-only")
DEV_CHANNELS = ("NfgOdin", "NfgAnarchy")
# Special builds: hardware-specific work on its own branch that never merges into the core branches.
# NVIDIA-only is NFG-RTX (DLSS, Reflex, DXR) and needs NVIDIA Streamline, fetched only for this channel.
SPECIAL_CHANNELS = ("NVIDIA-only",)
_CHANNEL_MAP = {c.lower(): c for c in VALID_CHANNELS}
_SYNC_MANIFEST_NAME = ".nocturne_sync_manifest.json"
_PROTECTED_TOP_ENTRIES = {
    "games", "tools", "third_party", "build", "generated", "bug_reports",
    "screenshots", "saves", "backups", "mods", "dumps", "isos", "cache", "updates",
    ".git", ".agents", "install_config.json", "launcher.ini", "keys.ini",
    "achievements.json", "cards_collection.json",
}


def canonical_channel(raw: str | None) -> str:
    """Normalize a channel name to its exact GitHub branch casing (default 'main')."""
    key = str(raw or "").strip().lower()
    return _CHANNEL_MAP.get(key, "main")


def is_dev_channel(channel: str | None) -> bool:
    """Return True for unsupported local-build developer testing branches."""
    return canonical_channel(channel) in DEV_CHANNELS


def is_special_channel(channel: str | None) -> bool:
    """Return True for opt-in hardware-specific special builds (NFG-RTX)."""
    return canonical_channel(channel) in SPECIAL_CHANNELS


def is_local_build_channel(channel: str | None) -> bool:
    """Channels with no GitHub Actions binaries: the engine is compiled on the player's PC."""
    return is_dev_channel(channel) or is_special_channel(channel)


def ensure_special_build_sdks(channel: str, repo_root: str = REPO_ROOT) -> None:
    """Download what a special build needs before its engine compiles. Runs after update_repo_source, so it uses
    the fetch scripts from the branch being built.

    NFG-RTX needs NVIDIA Streamline (only that SDK: the engine includes nothing else from third_party/nvidia) and
    Microsoft DXC, which compiles its D3D12 shaders when the game starts. The Vulkan path never uses DXC, so a PC
    that has only run Vulkan may not have it, and without it NFG-RTX cannot start (seen on a player's RTX 3060).
    The engine build copies third_party/dxc next to the exes."""
    if canonical_channel(channel) != "NVIDIA-only":
        return
    if not os.path.isfile(os.path.join(repo_root, "third_party", "nvidia", "streamline", "include", "sl.h")):
        script = os.path.join(repo_root, "scripts", "fetch_nvidia_sdks.py")
        if not os.path.isfile(script):
            raise RuntimeError(f"NFG-RTX needs NVIDIA Streamline, but {script} is missing from the NVIDIA-only source.")
        subprocess.run([sys.executable, script, "--only", "streamline"], cwd=repo_root, check=True)
    if os.name == "nt" and not os.path.isfile(os.path.join(repo_root, "third_party", "dxc", "dxcompiler.dll")):
        dxc_script = os.path.join(repo_root, "scripts", "fetch_dxc.sh")
        if not os.path.isfile(dxc_script):
            raise RuntimeError(f"NFG-RTX needs Microsoft DXC, but {dxc_script} is missing from the NVIDIA-only source.")
        print("  Downloading Microsoft DXC (dxcompiler.dll + dxil.dll) for NFG-RTX...", flush=True)
        subprocess.run([ui.resolve_portable_sh(repo_root), dxc_script], cwd=repo_root, check=True)


def _channel_arg(raw: str) -> str:
    key = str(raw or "").strip().lower()
    if key not in _CHANNEL_MAP:
        raise argparse.ArgumentTypeError(
            f"invalid channel '{raw}' (choose from {', '.join(VALID_CHANNELS)})"
        )
    return _CHANNEL_MAP[key]

sys.path.insert(0, SCRIPT_DIR)
import nocturne_setup as setup  # noqa: E402
import nocturne_ui as ui  # noqa: E402


def _git_cmd(args: list[str]) -> str:
    git_exe = shutil.which("git") or os.path.join(REPO_ROOT, "tools", "portable", "mingit", "cmd", "git.exe")
    if not os.path.isdir(os.path.join(REPO_ROOT, ".git")):
        return ""
    try:
        res = subprocess.run(
            [git_exe] + args,
            cwd=REPO_ROOT,
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
            timeout=10,
        )
        if res.returncode == 0:
            return res.stdout.strip()
    except Exception:
        pass
    return ""


def _hex_sha(raw: str | None) -> str:
    """A commit id the launcher reported ('unknown' and other junk come back empty)."""
    v = str(raw or "").strip().lower()
    return v if len(v) >= 7 and all(c in "0123456789abcdef" for c in v) else ""


def detect_local_version(cfg: dict, build_commit: str | None = None, channel_hint: str | None = None) -> dict:
    """Return local channel, commit SHA, date, and subject (combining git + install_config.json).

    A release zip has no .git folder and ships no install_config.json, so until an update stamps
    installed_commit nothing here says what is installed. build_commit is the commit the launcher
    was built from (its build stamp, passed with --local-commit) and fills that gap. It comes after
    installed_commit: an update can install a prebuilt engine from an older docs-only commit
    (_prebuilt_matches_target), and then the stamp lags the commit the update recorded.
    channel_hint (the channel being checked) stands in when nothing records the local channel.
    """
    git_sha = _git_cmd(["rev-parse", "HEAD"])
    git_branch = _git_cmd(["rev-parse", "--abbrev-ref", "HEAD"])
    git_date = _git_cmd(["show", "-s", "--format=%cs", "HEAD"])
    git_subj = _git_cmd(["show", "-s", "--format=%s", "HEAD"])

    raw_ch = str(cfg.get("update_channel") or "").strip().lower()
    if raw_ch in _CHANNEL_MAP:
        channel = _CHANNEL_MAP[raw_ch]
    elif git_branch.lower() in _CHANNEL_MAP:
        channel = _CHANNEL_MAP[git_branch.lower()]
    elif str(channel_hint or "").strip().lower() in _CHANNEL_MAP:
        channel = canonical_channel(channel_hint)
    else:
        channel = "main"

    recorded = str(cfg.get("installed_commit") or "").strip()
    sha = git_sha or recorded or _hex_sha(build_commit)
    date = git_date or str(cfg.get("installed_date") or "").strip()
    subj = git_subj or str(cfg.get("installed_subject") or "").strip()
    return {
        "channel": channel,
        "sha": sha,
        "short_sha": sha[:7] if sha else "unknown",
        "date": date,
        "subject": subj,
        "is_git": bool(git_sha),
        "git_branch": git_branch,
    }


def fetch_github_latest(channel: str, timeout: float = 10.0) -> dict:
    """Query GitHub API for the latest commit on `channel` ('main', 'nightly', 'NfgOdin', or 'NfgAnarchy')."""
    if str(channel or "").strip().lower() not in _CHANNEL_MAP:
        raise ValueError(f"Unsupported channel: {channel}")
    channel = canonical_channel(channel)
    url = f"https://api.github.com/repos/{REPO_SLUG}/commits/{channel}"
    req = urllib.request.Request(
        url,
        headers={
            "Accept": "application/vnd.github+json",
            "User-Agent": "ShadowHeartsNocturne-Updater/1.0",
        },
    )
    try:
        with urllib.request.urlopen(req, timeout=timeout) as resp:
            data = json.loads(resp.read().decode("utf-8", errors="replace"))
    except urllib.error.HTTPError as exc:
        raise RuntimeError(f"GitHub API returned HTTP {exc.code} for channel '{channel}'.") from exc
    except Exception as exc:
        raise RuntimeError(f"Could not reach GitHub ({exc}). Check your internet connection.") from exc

    sha = str(data.get("sha") or "").strip()
    commit = data.get("commit") or {}
    msg = str(commit.get("message") or "").splitlines()[0].strip() if commit.get("message") else ""
    committer = commit.get("committer") or commit.get("author") or {}
    raw_date = str(committer.get("date") or "")
    date_str = raw_date[:10] if len(raw_date) >= 10 else ""
    if not sha:
        raise RuntimeError("GitHub API response did not include a commit SHA.")
    return {
        "channel": channel,
        "sha": sha,
        "short_sha": sha[:7],
        "date": date_str,
        "subject": msg,
    }


def compare_versions(local: dict, remote: dict) -> dict:
    """Compare local installed version against remote GitHub commit."""
    same_channel = (local.get("channel") == remote.get("channel"))
    local_sha = (local.get("sha") or "").lower()
    remote_sha = (remote.get("sha") or "").lower()
    # A launcher build stamp is a 7-character short id, so a prefix of the remote's full id counts as the same commit.
    same_commit = bool(local_sha and remote_sha) and (
        local_sha == remote_sha or (len(local_sha) >= 7 and remote_sha.startswith(local_sha))
    )
    up_to_date = same_commit and same_channel
    return {
        "channel": remote["channel"],
        "local_sha": local.get("sha", ""),
        "local_short": local.get("short_sha", "unknown"),
        "local_date": local.get("date", ""),
        "local_subject": local.get("subject", ""),
        "remote_sha": remote["sha"],
        "remote_short": remote["short_sha"],
        "remote_date": remote["date"],
        "remote_subject": remote["subject"],
        "up_to_date": up_to_date,
        "update_available": not up_to_date,
        "channel_switch": not same_channel,
    }


_MAX_CHANGES = 30
_MAX_NOTE_CHARS = 280
_NOTE_KEY = "player-notes:"


def player_note(message: str) -> str:
    """The `Player-Notes:` line of a commit message: a few plain sentences for players (docs/COMMITS.md).

    Case doesn't matter, and indented lines right after it continue it (git's trailer folding).
    Cut at a word to _MAX_NOTE_CHARS. Empty when the commit has none.
    """
    out: list[str] = []
    taking = False
    for raw in str(message or "").splitlines():
        if taking:
            if raw[:1] in (" ", "\t") and raw.strip():
                out.append(raw.strip())
                continue
            break
        if raw.strip().lower().startswith(_NOTE_KEY):
            first = raw.strip()[len(_NOTE_KEY):].strip()
            if first:
                out.append(first)
            taking = True
    note = " ".join(out).strip()
    if len(note) > _MAX_NOTE_CHARS:
        cut = note[: _MAX_NOTE_CHARS - 3]
        sp = cut.rfind(" ")
        note = (cut[:sp] if sp > _MAX_NOTE_CHARS // 2 else cut).rstrip(" ,.;:") + "..."
    return note


def fetch_changes(local_sha: str, remote_sha: str, timeout: float = 6.0) -> tuple[list[str], list[str], int]:
    """What an update brings: the commit subjects between the installed build and the latest, newest first.

    Uses GitHub's Compare API, so it covers every build a player skipped, not just the last one.
    Merge commits are left out. Returns (up to _MAX_CHANGES lines as "subject (abc1234)", the player note of
    each line or "" (same length), total count). Any failure (offline, rate limit, unknown local commit, local
    build newer than the remote) gives ([], [], 0): the update check itself never depends on this.
    """
    lsha = _hex_sha(local_sha)
    rsha = _hex_sha(remote_sha)
    if len(lsha) < 7 or len(rsha) < 7 or rsha.startswith(lsha) or lsha.startswith(rsha):
        return [], [], 0
    url = f"https://api.github.com/repos/{REPO_SLUG}/compare/{lsha}...{rsha}"
    req = urllib.request.Request(
        url,
        headers={
            "Accept": "application/vnd.github+json",
            "User-Agent": "ShadowHeartsNocturne-Updater/1.0",
        },
    )
    try:
        with urllib.request.urlopen(req, timeout=timeout) as resp:
            data = json.loads(resp.read().decode("utf-8", errors="replace"))
    except Exception:
        return [], [], 0
    if not isinstance(data, dict) or str(data.get("status") or "").lower() not in ("ahead", "diverged"):
        return [], [], 0
    commits = data.get("commits")
    if not isinstance(commits, list):
        return [], [], 0
    lines: list[str] = []
    notes: list[str] = []
    for c in reversed(commits):  # the API lists oldest first
        if not isinstance(c, dict):
            continue
        parents = c.get("parents")
        if isinstance(parents, list) and len(parents) > 1:
            continue
        msg = str((c.get("commit") or {}).get("message") or "").strip()
        subject = msg.splitlines()[0].strip() if msg else ""
        if not subject:
            continue
        if len(subject) > 160:
            subject = subject[:157].rstrip() + "..."
        sha = str(c.get("sha") or "")[:7]
        lines.append(f"{subject} ({sha})" if sha else subject)
        notes.append(player_note(msg))
    # The API returns at most 250 commits; total_commits counts all of them (merges included).
    try:
        missing = max(0, int(data.get("total_commits") or 0) - len(commits))
    except (TypeError, ValueError):
        missing = 0
    total = len(lines) + missing
    return lines[:_MAX_CHANGES], notes[:_MAX_CHANGES], total


def detect_installed_games(install_dir: str) -> list[str]:
    """Return game IDs currently installed under install_dir/games/ (game.dll OR legacy per-game EXE)."""
    installed: list[str] = []
    for g in setup.GAMES:
        gdir = os.path.join(install_dir, "games", g["slug"])
        dll_path = os.path.join(gdir, "game.dll")
        exe_path = os.path.join(gdir, g["exe"])
        if os.path.isfile(dll_path) or os.path.isfile(exe_path):
            installed.append(g["id"])
    return installed


def _file_sha256(path: str) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        while True:
            chunk = f.read(65536)
            if not chunk:
                break
            h.update(chunk)
    return h.hexdigest()


def _copy_if_changed(src: str, dst: str) -> bool:
    """Copy src -> dst ONLY when content differs, preserving dst mtime for unchanged files (prevents Ninja rebuilds)."""
    if os.path.isfile(dst):
        try:
            if os.path.getsize(src) == os.path.getsize(dst) and _file_sha256(src) == _file_sha256(dst):
                return False
        except OSError:
            pass
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    shutil.copy2(src, dst)
    return True


def _wait_for_pid_exit(pid: int, timeout_s: float = 12.0) -> None:
    if pid <= 0:
        return
    deadline = time.monotonic() + timeout_s
    if os.name == "nt":
        SYNCHRONIZE = 0x00100000
        handle = ctypes.windll.kernel32.OpenProcess(SYNCHRONIZE, False, int(pid))
        if handle:
            try:
                ctypes.windll.kernel32.WaitForSingleObject(handle, int(timeout_s * 1000))
            finally:
                ctypes.windll.kernel32.CloseHandle(handle)
        return
    while time.monotonic() < deadline:
        try:
            os.kill(pid, 0)
            time.sleep(0.1)
        except OSError:
            return


def _atomic_replace_with_retry(src: str, dst: str, retries: int = 12, delay_s: float = 0.25) -> None:
    tmp_dst = dst + ".upd_tmp"
    shutil.copy2(src, tmp_dst)
    last_err: OSError | None = None
    for _ in range(max(1, retries)):
        try:
            os.replace(tmp_dst, dst)
            return
        except OSError as exc:
            last_err = exc
            time.sleep(delay_s)
    try:
        os.remove(tmp_dst)
    except OSError:
        pass
    if last_err is not None:
        raise last_err


def _rename_with_retry(src: str, dst: str, retries: int = 12, delay_s: float = 0.25) -> bool:
    for attempt in range(max(1, retries)):
        try:
            os.replace(src, dst)
            return True
        except OSError:
            if attempt + 1 < retries:
                time.sleep(delay_s)
    return False


def _swap_all_or_nothing(pairs: list[tuple[str, str]]) -> bool:
    """Replace every dst with its src, or leave every dst as it was.

    Each new file is copied next to its target first. Each existing target is then renamed to .upd_bak and the new
    file moved into place. If any step fails, every target already swapped gets its .upd_bak back, so the Launcher
    and both engines always come from one build.
    """
    staged: list[tuple[str, str]] = []
    try:
        for src, dst in pairs:
            tmp = dst + ".upd_tmp"
            shutil.copy2(src, tmp)
            staged.append((tmp, dst))
    except OSError:
        for tmp, _dst in staged:
            try:
                os.remove(tmp)
            except OSError:
                pass
        return False

    done: list[tuple[str, str | None]] = []  # (dst, backup or None when the target did not exist)
    ok = True
    for tmp, dst in staged:
        bak: str | None = None
        if os.path.exists(dst):
            bak = dst + ".upd_bak"
            if os.path.exists(bak):
                try:
                    os.remove(bak)
                except OSError:
                    pass
            if not _rename_with_retry(dst, bak):
                ok = False
                break
        if not _rename_with_retry(tmp, dst):
            if bak is not None:
                _rename_with_retry(bak, dst)
            ok = False
            break
        done.append((dst, bak))

    if not ok:
        for dst, bak in reversed(done):
            if bak is not None:
                _rename_with_retry(bak, dst)
            else:
                try:
                    os.remove(dst)
                except OSError:
                    pass
    for tmp, _dst in staged:
        if os.path.exists(tmp):
            try:
                os.remove(tmp)
            except OSError:
                pass
    if ok:
        # A backup that cannot be deleted yet (still in use) is removed before the next update reuses its name.
        for _dst, bak in done:
            if bak is not None:
                try:
                    os.remove(bak)
                except OSError:
                    pass
    return ok


def _relaunch_launcher(install_dir: str, launcher_exe_override: str | None = None) -> bool:
    candidates: list[str] = []
    if launcher_exe_override:
        candidates.append(launcher_exe_override)
    candidates.append(os.path.join(install_dir, "Shadow Hearts Nocturne.exe"))
    candidates.append(os.path.join(REPO_ROOT, "Shadow Hearts Nocturne.exe"))

    launcher_exe = ""
    for cand in candidates:
        if cand and os.path.isfile(cand):
            launcher_exe = os.path.abspath(cand)
            break
    if not launcher_exe:
        return False

    launch_cwd = os.path.dirname(launcher_exe) or install_dir
    if os.name == "nt":
        # Explicitly launch visibly (SW_SHOWNORMAL = 1) via ShellExecuteW so a hidden
        # updater helper (SW_HIDE) or exiting console window never hides/terminates the GUI.
        try:
            rc = int(ctypes.windll.shell32.ShellExecuteW(None, "open", launcher_exe, None, launch_cwd, 1))
            if rc > 32:
                return True
        except Exception:
            pass
        try:
            si = subprocess.STARTUPINFO()
            si.dwFlags |= subprocess.STARTF_USESHOWWINDOW
            si.wShowWindow = 1  # SW_SHOWNORMAL
            flags = getattr(subprocess, "DETACHED_PROCESS", 0) | getattr(subprocess, "CREATE_NEW_PROCESS_GROUP", 0)
            subprocess.Popen([launcher_exe], cwd=launch_cwd, startupinfo=si, creationflags=flags, close_fds=True)
            return True
        except OSError:
            return False

    try:
        subprocess.Popen([launcher_exe], cwd=launch_cwd, close_fds=True)
        return True
    except OSError:
        return False


def fetch_prebuilt_engine_release(channel: str, timeout: float = 10.0) -> dict | None:
    """Query GitHub Releases for rolling `engine-<channel>` prebuilt Windows binaries.
    Dev channels (NfgOdin, NfgAnarchy) and special builds (NVIDIA-only) never use GitHub Actions releases and build locally.
    """
    channel = canonical_channel(channel)
    if is_local_build_channel(channel):
        return None
    tag = f"engine-{channel}"
    url = f"https://api.github.com/repos/{REPO_SLUG}/releases/tags/{tag}"
    req = urllib.request.Request(
        url,
        headers={
            "Accept": "application/vnd.github+json",
            "User-Agent": "ShadowHeartsNocturne-Updater/1.0",
        },
    )
    try:
        with urllib.request.urlopen(req, timeout=timeout) as resp:
            data = json.loads(resp.read().decode("utf-8", errors="replace"))
    except Exception:
        return None
    assets = {str(a.get("name") or ""): str(a.get("browser_download_url") or "") for a in (data.get("assets") or [])}
    if "nocturne-engine-win64.zip" not in assets or "engine-manifest.json" not in assets:
        return None
    try:
        mreq = urllib.request.Request(
            assets["engine-manifest.json"],
            headers={"User-Agent": "ShadowHeartsNocturne-Updater/1.0"},
        )
        with urllib.request.urlopen(mreq, timeout=timeout) as mresp:
            manifest = json.loads(mresp.read().decode("utf-8", errors="replace"))
    except Exception:
        return None
    return {
        "tag": tag,
        "zip_url": assets["nocturne-engine-win64.zip"],
        "manifest": manifest,
    }


def _apply_staged_extract(extract_dir: str, install_dir: str) -> bool:
    """Atomically swap already-extracted engine EXEs, DLLs, and localization packs into install_dir."""
    os.makedirs(install_dir, exist_ok=True)
    os.makedirs(os.path.join(install_dir, "engine"), exist_ok=True)
    expected = [
        ("Shadow Hearts Nocturne.exe", os.path.join(install_dir, "Shadow Hearts Nocturne.exe")),
        (os.path.join("engine", "nfg_ps2.exe"), os.path.join(install_dir, "engine", "nfg_ps2.exe")),
        (os.path.join("engine", "nfg_psx.exe"), os.path.join(install_dir, "engine", "nfg_psx.exe")),
    ]
    for rel_src, _dst in expected:
        if not os.path.isfile(os.path.join(extract_dir, rel_src)):
            return False
    pairs = [(os.path.join(extract_dir, rel_src), dst) for rel_src, dst in expected]
    opt_texconv = os.path.join(extract_dir, "engine", "nfg_texconv.exe")
    if os.path.isfile(opt_texconv):
        pairs.append((opt_texconv, os.path.join(install_dir, "engine", "nfg_texconv.exe")))
    if not _swap_all_or_nothing(pairs):
        return False
    # Clean up pre-rebrand legacy engine binaries so stale EXEs do not linger
    for legacy_exe in ("nocturne_ps2.exe", "nocturne_psx.exe", "nocturne_texconv.exe"):
        legacy_path = os.path.join(install_dir, "engine", legacy_exe)
        if os.path.isfile(legacy_path):
            try:
                os.remove(legacy_path)
            except OSError:
                pass
    for fn in os.listdir(extract_dir):
        if fn.lower().endswith(".dll"):
            ui.copy_dll_if_needed(os.path.join(extract_dir, fn), os.path.join(install_dir, fn))
    # Native mod plugins we build ourselves (the AI Player bridge); the catalog installs them from here.
    zip_plugins = os.path.join(extract_dir, "engine", "plugins")
    if os.path.isdir(zip_plugins):
        dst_plugins = os.path.join(install_dir, "engine", "plugins")
        os.makedirs(dst_plugins, exist_ok=True)
        for fn in os.listdir(zip_plugins):
            if fn.lower().endswith(".dll"):
                _atomic_replace_with_retry(os.path.join(zip_plugins, fn), os.path.join(dst_plugins, fn))
    # The AI Player program that talks to that bridge.
    zip_aip = os.path.join(extract_dir, "tools", "ai_player")
    if os.path.isdir(zip_aip):
        for root_p, _dirs, files in os.walk(zip_aip):
            rel_dir = os.path.relpath(root_p, extract_dir)
            os.makedirs(os.path.join(install_dir, rel_dir), exist_ok=True)
            for fn in files:
                if fn.lower().endswith((".py", ".cmd", ".md", ".json")):
                    _atomic_replace_with_retry(os.path.join(root_p, fn), os.path.join(install_dir, rel_dir, fn))
    zip_lang_dir = os.path.join(extract_dir, "assets", "lang")
    if os.path.isdir(zip_lang_dir):
        dst_lang_dir = os.path.join(install_dir, "assets", "lang")
        os.makedirs(dst_lang_dir, exist_ok=True)
        for fn in os.listdir(zip_lang_dir):
            if fn.lower().endswith(".json"):
                _atomic_replace_with_retry(os.path.join(zip_lang_dir, fn), os.path.join(dst_lang_dir, fn))
    zip_credits = os.path.join(extract_dir, "assets", "credits.json")
    if os.path.isfile(zip_credits):
        os.makedirs(os.path.join(install_dir, "assets"), exist_ok=True)
        _atomic_replace_with_retry(zip_credits, os.path.join(install_dir, "assets", "credits.json"))
    zip_scripts = os.path.join(extract_dir, "scripts")
    if os.path.isdir(zip_scripts):
        dst_scripts = os.path.join(install_dir, "scripts")
        os.makedirs(dst_scripts, exist_ok=True)
        for fn in os.listdir(zip_scripts):
            if fn.lower().endswith((".py", ".ps1")):
                _atomic_replace_with_retry(os.path.join(zip_scripts, fn), os.path.join(dst_scripts, fn))
    return True


def _is_engine_ignored_path(path: str) -> bool:
    """Return True if `path` matches .github/workflows/release-engine.yml `paths-ignore`."""
    norm = str(path or "").replace("\\", "/").lstrip("/")
    if not norm:
        return False
    return norm.lower().endswith(".md") or norm.startswith("docs/")


def _prebuilt_matches_target(manifest_sha: str, target_sha: str, timeout: float = 8.0) -> bool:
    """Return True if the prebuilt engine at `manifest_sha` is binary-equivalent to `target_sha`.

    Exact SHA match always succeeds immediately. When they differ (for example, after a
    docs-only commit skipped by release-engine.yml `paths-ignore: ['**.md', 'docs/**']`),
    query GitHub's Compare API and accept the prebuilt engine ONLY if `target_sha` is ahead
    of `manifest_sha` and 100% of changed files are ignored docs/markdown paths.
    """
    msha = str(manifest_sha or "").strip().lower()
    tsha = str(target_sha or "").strip().lower()
    if not tsha or not msha or msha == tsha:
        return True
    url = f"https://api.github.com/repos/{REPO_SLUG}/compare/{msha}...{tsha}"
    req = urllib.request.Request(
        url,
        headers={
            "Accept": "application/vnd.github+json",
            "User-Agent": "ShadowHeartsNocturne-Updater/1.0",
        },
    )
    try:
        with urllib.request.urlopen(req, timeout=timeout) as resp:
            data = json.loads(resp.read().decode("utf-8", errors="replace"))
    except Exception:
        return False
    if str(data.get("status") or "").lower() != "ahead":
        return False
    files = data.get("files")
    if not isinstance(files, list) or not files:
        return False
    return all(_is_engine_ignored_path(str(f.get("filename") or "")) for f in files)


def _stage_prebuilt_engine(
    channel: str,
    target_sha: str,
    extract_dir: str,
    emit=None,
) -> tuple[bool, str]:
    """Download, SHA-256 verify, and extract prebuilt engine zip into extract_dir while Launcher stays open."""
    def _progress(pct: int, stage: str, detail: str) -> None:
        if emit is not None:
            emit(pct, stage, detail)

    _progress(22, "release", f"Checking prebuilt engine release ({channel})...")
    rel = fetch_prebuilt_engine_release(channel)
    if not rel:
        return False, "No prebuilt engine release found; local build required."
    manifest_sha = str(rel["manifest"].get("commit") or "").strip().lower()
    if not _prebuilt_matches_target(manifest_sha, target_sha):
        return False, f"Prebuilt engine is at {manifest_sha[:7]} (latest is {target_sha[:7]}); local build required."

    os.makedirs(extract_dir, exist_ok=True)
    zip_path = os.path.join(os.path.dirname(extract_dir), "engine.zip")
    try:
        req = urllib.request.Request(rel["zip_url"], headers={"User-Agent": "ShadowHeartsNocturne-Updater/1.0"})
        with urllib.request.urlopen(req, timeout=60) as resp, open(zip_path, "wb") as out:
            total = int(resp.headers.get("Content-Length") or 0)
            done = 0
            t0 = time.monotonic()
            last_emit = 0.0
            _progress(25, "download", "Downloading shared engine & launcher...")
            while True:
                chunk = resp.read(65536)
                if not chunk:
                    break
                out.write(chunk)
                done += len(chunk)
                now = time.monotonic()
                if now - last_emit >= 0.12 or (total > 0 and done >= total):
                    elapsed = max(0.05, now - t0)
                    mb = done / (1024 * 1024)
                    spd = mb / elapsed
                    if total > 0:
                        tmb = total / (1024 * 1024)
                        pct = 25 + int(min(1.0, done / total) * 55)
                        _progress(pct, "download", f"Downloading engine ({mb:.1f} / {tmb:.1f} MiB @ {spd:.1f} MiB/s)")
                    else:
                        _progress(50, "download", f"Downloading engine ({mb:.1f} MiB @ {spd:.1f} MiB/s)")
                    last_emit = now

        expected_sha = str(rel["manifest"].get("sha256") or "").strip().lower()
        if expected_sha:
            _progress(82, "verify", "Verifying SHA-256 checksum...")
            h = hashlib.sha256()
            with open(zip_path, "rb") as hf:
                for chunk in iter(lambda: hf.read(65536), b""):
                    h.update(chunk)
            actual_sha = h.hexdigest().lower()
            if actual_sha != expected_sha:
                raise RuntimeError(f"SHA-256 mismatch (expected {expected_sha[:12]}, got {actual_sha[:12]})")

        _progress(87, "extract", "Extracting verified binaries...")
        with zipfile.ZipFile(zip_path, "r") as zf:
            zf.extractall(extract_dir)
    finally:
        if os.path.isfile(zip_path):
            try:
                os.remove(zip_path)
            except OSError:
                pass

    for rel_src in (
        "Shadow Hearts Nocturne.exe",
        os.path.join("engine", "nfg_ps2.exe"),
        os.path.join("engine", "nfg_psx.exe"),
    ):
        if not os.path.isfile(os.path.join(extract_dir, rel_src)):
            return False, f"Engine archive missing {rel_src}"
    return True, "ok"


def try_install_prebuilt_engine(channel: str, target_sha: str, install_dir: str, quiet: bool = False) -> bool:
    """Download & stage prebuilt Shadow Hearts Nocturne.exe + engine/nfg_ps2.exe + engine/nfg_psx.exe."""
    rel = fetch_prebuilt_engine_release(channel)
    if not rel:
        return False
    manifest_sha = str(rel["manifest"].get("commit") or "").strip().lower()
    if not _prebuilt_matches_target(manifest_sha, target_sha):
        # Release build for this commit is still running on GitHub Actions; fall back cleanly to local build.
        if not quiet:
            print(ui.paint(
                f"  [note] Prebuilt engine release is at {manifest_sha[:7]} (latest commit is {target_sha[:7]}); "
                "using fast local incremental engine build.",
                ui.Style.YELLOW,
            ))
        return False

    with tempfile.TemporaryDirectory(prefix="nocturne_eng_") as td:
        zip_path = os.path.join(td, "engine.zip")
        extract_dir = os.path.join(td, "extract")
        os.makedirs(extract_dir, exist_ok=True)
        try:
            if quiet:
                req = urllib.request.Request(rel["zip_url"], headers={"User-Agent": "ShadowHeartsNocturne-Updater/1.0"})
                with urllib.request.urlopen(req, timeout=60) as resp, open(zip_path, "wb") as out:
                    shutil.copyfileobj(resp, out)
            else:
                _download_zip_with_progress(rel["zip_url"], zip_path)
            expected_sha = str(rel["manifest"].get("sha256") or "").strip().lower()
            if expected_sha:
                h = hashlib.sha256()
                with open(zip_path, "rb") as hf:
                    for chunk in iter(lambda: hf.read(65536), b""):
                        h.update(chunk)
                actual_sha = h.hexdigest().lower()
                if actual_sha != expected_sha:
                    raise RuntimeError(f"SHA-256 mismatch for engine.zip (expected {expected_sha[:12]}, got {actual_sha[:12]})")
            with zipfile.ZipFile(zip_path, "r") as zf:
                zf.extractall(extract_dir)
        except Exception as exc:
            if not quiet:
                print(ui.paint(f"  [note] Prebuilt engine download skipped ({exc}); falling back to local build.", ui.Style.YELLOW))
            return False

        if not _apply_staged_extract(extract_dir, install_dir):
            return False
    if not quiet:
        print(ui.paint("  Installed prebuilt Nocturne engine & launcher (zero compiling needed!).", ui.Style.GREEN))
    return True


def _parse_semver(ver: str) -> tuple[int, ...]:
    parts: list[int] = []
    for tok in str(ver or "0").strip().split("."):
        digits = "".join(ch for ch in tok if ch.isdigit())
        parts.append(int(digits) if digits else 0)
    return tuple(parts) or (0,)


def sync_bundled_mods(install_dir: Path, installed_games: list[str]) -> None:
    """Upgrade already-installed public catalog mods when assets/mods/ has a newer version.
    Only syncs mods listed in assets/mods/catalog.json (never touches _staging/ or unreleased mods).
    Always preserves user settings (mod_config.ini, mod_state.ini, settings.json) and never
    touches custom/third-party mods.
    """
    preserve = {"settings.json", "mod_config.ini", "mod_state.ini"}
    try:
        import nocturne_mods
        nocturne_mods.ensure_mods_folders(install_dir, None)
        for _gslug in installed_games:
            nocturne_mods.ensure_mods_folders(install_dir, _gslug)
    except Exception:
        pass

    # Allowlist: only public mods explicitly listed in assets/mods/catalog.json.
    public_folders: set[str] = set()
    catalog_path = Path(REPO_ROOT) / "assets" / "mods" / "catalog.json"
    if catalog_path.is_file():
        try:
            cat = json.loads(catalog_path.read_text(encoding="utf-8"))
            for entry in cat.get("mods", []):
                folder = str(entry.get("folder", "")).strip()
                if folder:
                    public_folders.add(folder)
        except Exception:
            pass

    # Denylist for cleanup: official mods currently held in assets/mods/_staging/.
    # Matches both folder name AND official mod.json "id" so custom/third-party mods are never touched.
    staged_ids: dict[str, set[str]] = {}
    staging_root = Path(REPO_ROOT) / "assets" / "mods" / "_staging"
    if staging_root.is_dir():
        for staged_json in staging_root.glob("*/*/mod.json"):
            folder = staged_json.parent.name
            if folder in public_folders:
                continue
            try:
                meta = json.loads(staged_json.read_text(encoding="utf-8"))
                mid = str(meta.get("id", "")).strip()
                if mid:
                    staged_ids.setdefault(folder, set()).add(mid)
            except Exception:
                continue

    def _prune_staged(dst_root: Path) -> None:
        if not staged_ids or not dst_root.is_dir():
            return
        for dst_mod in sorted(dst_root.iterdir()):
            if not dst_mod.is_dir():
                continue
            expected_ids = staged_ids.get(dst_mod.name)
            if not expected_ids or dst_mod.name in public_folders:
                continue
            dst_json = dst_mod / "mod.json"
            if not dst_json.is_file():
                continue
            try:
                dst_meta = json.loads(dst_json.read_text(encoding="utf-8"))
                dst_id = str(dst_meta.get("id", "")).strip()
            except Exception:
                continue
            if dst_id not in expected_ids:
                continue
            shutil.rmtree(dst_mod, ignore_errors=True)
            print(ui.paint(
                f"  Removed unpublished bundled mod {dst_mod.name} (staged for future release)",
                ui.Style.YELLOW,
            ))

    def _upgrade_pair(src_root: Path, dst_root: Path) -> None:
        if not public_folders or not src_root.is_dir() or not dst_root.is_dir():
            return
        for src_mod in sorted(src_root.iterdir()):
            if not src_mod.is_dir() or src_mod.name not in public_folders:
                continue
            src_json = src_mod / "mod.json"
            dst_mod = dst_root / src_mod.name
            dst_json = dst_mod / "mod.json"
            if not src_json.is_file() or not dst_json.is_file():
                continue
            try:
                src_meta = json.loads(src_json.read_text(encoding="utf-8"))
                dst_meta = json.loads(dst_json.read_text(encoding="utf-8"))
            except Exception:
                continue
            src_ver_s = str(src_meta.get("version", "0.0.0"))
            dst_ver_s = str(dst_meta.get("version", "0.0.0"))
            if _parse_semver(src_ver_s) <= _parse_semver(dst_ver_s):
                continue
            for root_p, _dirs, files in os.walk(src_mod):
                rel_dir = Path(root_p).relative_to(src_mod)
                target_dir = dst_mod / rel_dir
                target_dir.mkdir(parents=True, exist_ok=True)
                for fn in files:
                    if fn.lower() in preserve:
                        continue
                    shutil.copy2(Path(root_p) / fn, target_dir / fn)
            print(ui.paint(
                f"  Upgraded bundled mod {src_mod.name} ({dst_ver_s} -> {src_ver_s}; user config preserved)",
                ui.Style.CYAN,
            ))

    slug_map = {g["id"]: g["slug"] for g in setup.GAMES}
    shared_src = Path(REPO_ROOT) / "assets" / "mods" / "shared"
    shared_dst = Path(install_dir) / "games" / "shared" / "mods"
    # Prune unpublished staged mods & upgrade public shared mods in games/shared/mods/
    _prune_staged(shared_dst)
    _upgrade_pair(shared_src, shared_dst)
    for gid in installed_games:
        slug = slug_map.get(gid, gid)
        dst_root = Path(install_dir) / "games" / slug / "mods"
        _prune_staged(dst_root)
        _upgrade_pair(Path(REPO_ROOT) / "assets" / "mods" / slug, dst_root)
        if slug != gid:
            _upgrade_pair(Path(REPO_ROOT) / "assets" / "mods" / gid, dst_root)
        # Also upgrade legacy per-game copies of shared mods if present
        _upgrade_pair(shared_src, dst_root)


def plan_game_dll_updates(
    install_dir: str,
    installed_games: list[str],
    force: bool = False,
    engine_root: str | None = None,
) -> list[tuple[str, str]]:
    """Return [(game_id, reason), ...] for installed games whose game.dll needs (re)building."""
    eng_base = engine_root or install_dir
    ps2_eng = os.path.join(eng_base, "engine", "nfg_ps2.exe")
    psx_eng = os.path.join(eng_base, "engine", "nfg_psx.exe")
    ps2_abi = ui.probe_engine_abi(ps2_eng, install_dir=eng_base)
    psx_abi = ui.probe_engine_abi(psx_eng, install_dir=eng_base)

    game_by_id = {g["id"]: g for g in setup.GAMES}
    needs: list[tuple[str, str]] = []
    for gid in installed_games:
        g = game_by_id[gid]
        dll_path = os.path.join(install_dir, "games", g["slug"], "game.dll")
        if force:
            needs.append((gid, "forced rebuild"))
            continue
        if not os.path.isfile(dll_path):
            needs.append((gid, "one-time migration from legacy EXE -> game.dll"))
            continue
        kind = "psx" if gid == "koudelka" else "ps2"
        eng_abi = psx_abi if kind == "psx" else ps2_abi
        if not eng_abi:
            continue
        dll_abi = ui.probe_game_dll_abi(dll_path, kind)
        if not dll_abi or dll_abi.get("abi") != eng_abi.get("abi") or dll_abi.get("layout") != eng_abi.get("layout"):
            needs.append((gid, "recompiler ABI updated"))
    return needs


def _download_zip_with_progress(url: str, dst_path: str) -> None:
    req = urllib.request.Request(url, headers={"User-Agent": "ShadowHeartsNocturne-Updater/1.0"})
    with urllib.request.urlopen(req, timeout=60) as resp:
        total = int(resp.headers.get("Content-Length") or 0)
        pbar = ui.ProgressBar("Download", total=max(1, total // 1024)) if total > 0 else None
        sp = ui.Spinner("Download", "Downloading latest source from GitHub...").start() if pbar is None else None
        done = 0
        with open(dst_path, "wb") as out:
            while True:
                chunk = resp.read(131072)
                if not chunk:
                    break
                out.write(chunk)
                done += len(chunk)
                if pbar is not None:
                    pbar.update(done // 1024, detail=f"{done / 1e6:.1f} / {total / 1e6:.1f} MB")
                elif sp is not None:
                    sp.set_detail(f"{done / 1e6:.1f} MB downloaded...")
        if pbar is not None:
            pbar.finish(f"{done / 1e6:.1f} MB")
        elif sp is not None:
            sp.finish(ok=True, summary=f"{done / 1e6:.1f} MB downloaded")


def _is_protected_rel_path(rel_posix: str) -> bool:
    norm = rel_posix.replace("\\", "/").lstrip("/")
    if not norm or norm.startswith("..") or "/../" in f"/{norm}/":
        return True
    top = norm.split("/", 1)[0].lower()
    return top in _PROTECTED_TOP_ENTRIES


def _soft_clean_stale_synced_files(repo_root: str, new_rel_files: set[str]) -> int:
    """Remove tracked source files left behind from a previous branch's ZIP sync (soft clean).
    Never touches games/, saves, keys.ini, mods, tools/, third_party/, build/, or user configs.
    """
    manifest_path = os.path.join(repo_root, _SYNC_MANIFEST_NAME)
    prev_files: list[str] = []
    if os.path.isfile(manifest_path):
        try:
            with open(manifest_path, "r", encoding="utf-8") as mf:
                data = json.load(mf)
            if isinstance(data, dict) and isinstance(data.get("files"), list):
                prev_files = [str(p) for p in data["files"]]
        except Exception:
            prev_files = []

    removed = 0
    for old_rel in prev_files:
        norm = old_rel.replace("\\", "/").lstrip("/")
        if norm in new_rel_files or _is_protected_rel_path(norm):
            continue
        target = os.path.join(repo_root, norm.replace("/", os.sep))
        if os.path.isfile(target):
            try:
                os.remove(target)
                removed += 1
            except OSError:
                pass

    try:
        with open(manifest_path, "w", encoding="utf-8") as mf:
            json.dump({"files": sorted(new_rel_files)}, mf, indent=2)
    except OSError:
        pass
    return removed


def update_repo_source(channel: str) -> str:
    """Update local source files to latest `channel` commit. Returns method used ('git' or 'zip')."""
    channel = canonical_channel(channel)
    # Try clean fast-forward git update if this is a git clone with clean tracked files
    if os.path.isdir(os.path.join(REPO_ROOT, ".git")):
        git_exe = shutil.which("git") or os.path.join(REPO_ROOT, "tools", "portable", "mingit", "cmd", "git.exe")
        status = _git_cmd(["status", "--porcelain", "-uno"])
        if not status:
            try:
                ui.run_spinner_cmd([git_exe, "fetch", "origin", channel], "Git Fetch", f"Fetching origin/{channel}...")
                cur_branch = _git_cmd(["rev-parse", "--abbrev-ref", "HEAD"])
                if cur_branch != channel:
                    # Switch cleanly to target branch (creating local tracking branch if needed)
                    check_local = subprocess.run(
                        [git_exe, "show-ref", "--verify", "--quiet", f"refs/heads/{channel}"],
                        cwd=REPO_ROOT,
                    )
                    if check_local.returncode == 0:
                        ui.run_spinner_cmd([git_exe, "checkout", channel], "Git Switch", f"Switching to {channel}...")
                    else:
                        ui.run_spinner_cmd([git_exe, "checkout", "-b", channel, f"origin/{channel}"], "Git Switch", f"Checking out {channel}...")
                ui.run_spinner_cmd([git_exe, "pull", "--ff-only", "origin", channel], "Git Pull", f"Fast-forwarding to latest {channel}...")
                return "git"
            except Exception as exc:
                print(ui.paint(f"  [note] Git fast-forward skipped ({exc}); falling back to clean GitHub archive sync...", ui.Style.YELLOW))

    # Standalone ZIP / bootstrapper sync (preserves games/, tools/portable/, third_party/, build/, generated/, saves, keys.ini)
    zip_url = f"https://github.com/{REPO_SLUG}/archive/refs/heads/{channel}.zip"
    new_rel_files: set[str] = set()
    with tempfile.TemporaryDirectory(prefix="nocturne_upd_") as td:
        zip_path = os.path.join(td, "repo.zip")
        extract_dir = os.path.join(td, "extract")
        os.makedirs(extract_dir, exist_ok=True)
        _download_zip_with_progress(zip_url, zip_path)
        with ui.Spinner("Extract", "Unpacking & syncing source files (saves & tools preserved)..."):
            with zipfile.ZipFile(zip_path, "r") as zf:
                zf.extractall(extract_dir)
            top = [os.path.join(extract_dir, d) for d in os.listdir(extract_dir) if os.path.isdir(os.path.join(extract_dir, d))]
            if len(top) != 1:
                raise RuntimeError("Unexpected GitHub archive structure.")
            src_root = top[0]
            for root, dirs, files in os.walk(src_root):
                rel = os.path.relpath(root, src_root)
                dst_dir = REPO_ROOT if rel == "." else os.path.join(REPO_ROOT, rel)
                os.makedirs(dst_dir, exist_ok=True)
                for fn in files:
                    rel_file = fn if rel == "." else os.path.join(rel, fn)
                    rel_posix = rel_file.replace("\\", "/")
                    if not _is_protected_rel_path(rel_posix):
                        new_rel_files.add(rel_posix)
                    _copy_if_changed(os.path.join(root, fn), os.path.join(dst_dir, fn))
    removed = _soft_clean_stale_synced_files(REPO_ROOT, new_rel_files)
    if removed > 0:
        print(ui.paint(f"  [soft clean] Removed {removed} stale source file(s) from previous branch (saves & games untouched).", ui.Style.CYAN))
    return "zip"


def stamp_installed_version(cfg: dict, channel: str, remote: dict | None = None) -> dict:
    """Persist channel + installed commit metadata in install_config.json."""
    cfg["update_channel"] = channel
    if remote and remote.get("sha"):
        cfg["installed_commit"] = remote["sha"]
        cfg["installed_date"] = remote.get("date", "")
        cfg["installed_subject"] = remote.get("subject", "")
    else:
        local = detect_local_version(cfg)
        if local.get("sha"):
            cfg["installed_commit"] = local["sha"]
            cfg["installed_date"] = local.get("date", "")
            cfg["installed_subject"] = local.get("subject", "")
    ui.save_install_config(cfg)
    return cfg


def print_status_card(cmp: dict) -> None:
    ch = canonical_channel(cmp.get("channel"))
    if ch == "nightly":
        ch_label = "Nightly (Opt-In)"
    elif is_special_channel(ch):
        ch_label = f"SPECIAL BUILD: NFG-RTX ({ch}, Local Build)"
    elif is_dev_channel(ch):
        ch_label = f"DEV BRANCH: {ch} (UNSUPPORTED / Local Build)"
    else:
        ch_label = "Stable (main)"
    print(f"  Release Channel  : {ui.paint(ch_label, ui.Style.BOLD, ui.Style.YELLOW if is_local_build_channel(ch) else ui.Style.CYAN)}")
    loc_line = cmp["local_short"]
    if cmp["local_date"]:
        loc_line += f" ({cmp['local_date']})"
    if cmp["local_subject"]:
        loc_line += f" — {cmp['local_subject'][:54]}"
    rem_line = cmp["remote_short"]
    if cmp["remote_date"]:
        rem_line += f" ({cmp['remote_date']})"
    if cmp["remote_subject"]:
        rem_line += f" — {cmp['remote_subject'][:54]}"
    print(f"  Installed Build  : {loc_line}")
    print(f"  Latest on GitHub : {rem_line}")
    if cmp["up_to_date"]:
        print(f"  Status           : {ui.paint('UP TO DATE — you have the latest build!', ui.Style.BOLD, ui.Style.GREEN)}")
    else:
        tag = "CHANNEL SWITCH / UPDATE AVAILABLE" if cmp["channel_switch"] else "UPDATE AVAILABLE"
        print(f"  Status           : {ui.paint(tag, ui.Style.BOLD, ui.Style.GOLD)}")
        changes = cmp.get("changes") or []
        if changes:
            print("  What's new       :")
            for line in changes[:10]:
                print(f"    - {line}")
            more = int(cmp.get("changes_total") or 0) - min(len(changes), 10)
            if more > 0:
                print(f"    (+{more} more)")


def run_interactive_updater(
    channel_override: str | None,
    force: bool,
    non_interactive: bool,
    relaunch: bool = False,
    apply_engine: bool = False,
    launcher_exe: str | None = None,
    skip_engine: bool = False,
    clean_build: bool = False,
) -> int:
    cfg = ui.load_install_config()
    local = detect_local_version(cfg)
    channel = canonical_channel(channel_override or local["channel"])

    install_dir = ui.resolve_install_dir()
    jobs = int(cfg.get("jobs") or ui.recommended_compile_jobs()[0])

    ui.print_banner(
        "SHADOW HEARTS: NOCTURNE — UPDATE CHECKER",
        f"Repository: {REPO_SLUG}  |  Install folder: {install_dir}",
    )

    while True:
        with ui.Spinner("GitHub", f"Checking latest '{channel}' commit..."):
            remote = fetch_github_latest(channel)
        local = detect_local_version(cfg)
        cmp = compare_versions(local, remote)
        print()
        print_status_card(cmp)

        if cmp["up_to_date"] and not force and not apply_engine:
            if non_interactive:
                if relaunch:
                    _relaunch_launcher(install_dir, launcher_exe)
                return 0
            other = "nightly" if channel == "main" else "main"
            other_lbl = "Nightly (opt-in latest)" if other == "nightly" else "Stable (main)"
            print()
            print(f"    [C] Switch release channel to {other_lbl}")
            print("    [R] Force re-download & rebuild installed game(s)")
            print("    [Enter] Return")
            try:
                ans = input("\n  Choice [Enter]: ").strip().lower()
            except EOFError:
                if relaunch:
                    _relaunch_launcher(install_dir, launcher_exe)
                return 0
            if ans == "c":
                channel = other
                cfg["update_channel"] = channel
                ui.save_install_config(cfg)
                continue
            if ans == "r":
                force = True
                break
            if relaunch:
                _relaunch_launcher(install_dir, launcher_exe)
            return 0
        break

    installed_games = detect_installed_games(install_dir)
    print()
    if installed_games:
        game_map = {g["id"]: g["title"] for g in setup.GAMES}
        print("  Installed games that will be incrementally updated (saves & keys.ini preserved):")
        for gid in installed_games:
            print(f"    • {game_map[gid]}")
    else:
        print("  No games built yet — source files will be updated so you can run the Setup Walkthrough.")

    if not non_interactive:
        other = "nightly" if channel == "main" else "main"
        print(f"\n  Options: [Y] Update now ({channel})  |  [C] Switch to {other}  |  [N] Cancel")
        while True:
            try:
                ans = input("  Proceed? [Y/c/n]: ").strip().lower()
            except EOFError:
                ans = "n"
            if ans in ("", "y", "yes"):
                break
            if ans == "c":
                channel = other
                cfg["update_channel"] = channel
                ui.save_install_config(cfg)
                return run_interactive_updater(channel, force=False, non_interactive=False, relaunch=relaunch, launcher_exe=launcher_exe)
            if ans in ("n", "no"):
                print("  Update cancelled.")
                return 0
            print("  Please enter Y, C, or N.")

    if not ui.ensure_apps_closed(ui.ALL_NOCTURNE_EXES, interactive=not non_interactive, pause_on_cancel=True):
        return ui.EXIT_USER_CANCELLED

    if skip_engine and not force:
        ui.print_section(f"[1/3] Source & shared engine ({channel} · {remote['short_sha']}) already verified & applied.")
    else:
        ui.print_section(f"[1/3] Updating source files to {channel} ({remote['short_sha']})...")
        method = update_repo_source(channel)
        ensure_special_build_sdks(channel)
        print(f"  Source updated via {method} to {remote['short_sha']} (unchanged file timestamps preserved).")

        ui.print_section(f"[2/3] Updating shared Nocturne Engine & Launcher ({channel})...")
        used_prebuilt = False
        if not force and not clean_build and not is_local_build_channel(channel):
            used_prebuilt = try_install_prebuilt_engine(channel, remote["sha"], install_dir, quiet=False)
        if not used_prebuilt:
            ui.build_and_stage_shared_engine(
                install_dir,
                jobs,
                build_branch=channel,
                build_commit=remote.get("short_sha") or str(remote.get("sha") or "")[:7],
                clean_build=clean_build,
                sync_game_dlls=False,  # the Updater rebuilds stale modules itself via plan_game_dll_updates below
            )

    if installed_games:
        sync_bundled_mods(Path(install_dir), installed_games)
        rebuild_plan = plan_game_dll_updates(install_dir, installed_games, force=force)
        if rebuild_plan:
            game_map = {g["id"]: g["title"] for g in setup.GAMES}
            ui.print_section(f"[3/3] Building {len(rebuild_plan)} game module(s) (-j {jobs})...")
            for gid, reason in rebuild_plan:
                print(f"    • {game_map[gid]} — {reason}")
            rc = setup.execute_build_queue(
                selected_ids=[gid for gid, _ in rebuild_plan],
                install_dir=install_dir,
                jobs=jobs,
                disc_plan={},
                delete_sources=False,
                make_desktop=False,
                make_startmenu=False,
                interactive_end=not non_interactive,
                game_dll_only=True,
            )
            if rc != 0:
                return rc
            stamp_installed_version(cfg, channel, remote)
        else:
            stamp_installed_version(cfg, channel, remote)
            ui.print_section("[3/3] Checking installed game modules (game.dll)...")
            print(ui.paint(
                f"  All {len(installed_games)} installed game module(s) are ABI-compatible — ZERO game recompiling needed!",
                ui.Style.BOLD,
                ui.Style.GREEN,
            ))
            ui.print_banner(
                f"Updated to {channel} ({remote['short_sha']})!",
                "Shared engine & launcher updated. All saves, keys.ini, mods & game.dll modules preserved.",
            )
    else:
        stamp_installed_version(cfg, channel, remote)
        ui.print_banner(
            f"Updated to {channel} ({remote['short_sha']})!",
            "Run [W] Step-by-Step Setup Walkthrough to install your games.",
        )
    if relaunch:
        _relaunch_launcher(install_dir, launcher_exe)
    return 0


def run_stage_update(channel_override: str | None, stage_dir: str, clean_build: bool = False) -> int:
    """Stage 1 of the in-Launcher Quick Update flow (runs while Launcher stays open).
    Downloads, SHA-256 verifies, and extracts engine binaries into `stage_dir`, streaming
    structured `NOCTURNE_UPD|<pct>|<stage>|<detail>` progress lines to stdout.
    """
    def emit(pct: int, stage: str, detail: str) -> None:
        clean = str(detail).replace("\r", " ").replace("\n", " ").replace("|", "/")
        print(f"NOCTURNE_UPD|{pct}|{stage}|{clean}", flush=True)

    cfg = ui.load_install_config()
    local = detect_local_version(cfg)
    channel = canonical_channel(channel_override or local["channel"])
    install_dir = ui.resolve_install_dir()

    # The swap step only waits for the Launcher to exit. A game left open keeps its engine EXE locked, so the swap
    # would replace the Launcher, fail on the engine, and the console fallback would refuse without relaunching.
    # Stop here instead, while the Launcher is still open to say so.
    launcher_exes = {"shadow hearts nocturne.exe", "nocturne_launcher.exe", "sh2launcher.exe"}
    open_games = ui.find_running_exes([n for n in ui.ALL_NOCTURNE_EXES if n.lower() not in launcher_exes])
    if open_games:
        labels = ", ".join(ui.EXE_LABELS.get(n, n) for n in open_games)
        emit(-1, "game_running", f"Close the game before updating ({labels}).")
        return 1

    os.makedirs(stage_dir, exist_ok=True)
    extract_dir = os.path.join(stage_dir, "extract")
    meta_path = os.path.join(stage_dir, "stage_meta.json")

    try:
        emit(5, "check", f"Checking GitHub ({channel}) for latest build...")
        remote = fetch_github_latest(channel)
        short_sha = remote.get("short_sha") or str(remote.get("sha") or "")[:7]
        emit(14, "source", f"Syncing repository scripts & assets ({short_sha})...")
        update_repo_source(channel)
        if is_special_channel(channel):
            emit(20, "sdk", "Downloading NVIDIA Streamline for the NFG-RTX special build...")
            ensure_special_build_sdks(channel)

        if is_local_build_channel(channel):
            prebuilt_ok = False
            note = f"{'Special build' if is_special_channel(channel) else 'Dev branch'} ({channel}) builds locally on your PC (no GitHub Actions binaries)."
        elif clean_build:
            prebuilt_ok = False
            note = "Clean build requested; local compile will run."
        else:
            prebuilt_ok, note = _stage_prebuilt_engine(channel, remote["sha"], extract_dir, emit=emit)
        installed_games = detect_installed_games(install_dir)
        needs_game_build = (
            plan_game_dll_updates(install_dir, installed_games, force=False, engine_root=extract_dir)
            if prebuilt_ok
            else [("engine", note)]
        )

        meta = {
            "channel": channel,
            "remote": remote,
            "prebuilt_ok": bool(prebuilt_ok),
            "needs_console": bool((not prebuilt_ok) or bool(needs_game_build)),
            "clean_build": bool(clean_build),
            "extract_dir": extract_dir,
            "note": note,
        }
        with open(meta_path, "w", encoding="utf-8") as mf:
            json.dump(meta, mf, indent=2)

        if meta["needs_console"]:
            if is_local_build_channel(channel):
                emit(95, "fallback", f"Local build ({channel}) ready — opening local build console...")
            else:
                emit(95, "fallback", "Local compile / ABI rebuild needed — opening build console...")
        else:
            emit(95, "ready", f"Verified {short_sha}! Applying files & restarting Launcher...")
        return 0
    except Exception as exc:
        emit(-1, "error", str(exc))
        return 1


AUTO_READY_DIR = "ready"
AUTO_RESULT_NAME = "auto_update_result.json"


def _auto_ready_meta(stage_root: str) -> dict | None:
    """The finished Auto Update download in `stage_root`, or None when there is none (or it is incomplete)."""
    ready = os.path.join(stage_root, AUTO_READY_DIR)
    meta_path = os.path.join(ready, "stage_meta.json")
    try:
        with open(meta_path, "r", encoding="utf-8") as mf:
            meta = json.load(mf)
    except (OSError, ValueError):
        return None
    if not isinstance(meta, dict) or not (meta.get("remote") or {}).get("sha"):
        return None
    if meta.get("prebuilt_ok"):
        extract_dir = os.path.join(ready, "extract")
        for rel_src in ("Shadow Hearts Nocturne.exe", os.path.join("engine", "nfg_ps2.exe"), os.path.join("engine", "nfg_psx.exe")):
            if not os.path.isfile(os.path.join(extract_dir, rel_src)):
                return None
    return meta


def run_auto_stage(channel_override: str | None, stage_root: str) -> int:
    """Auto Update, step 1, run by the Launcher in the background when it starts and finds an update.
    Downloads and verifies the prebuilt engine into `stage_root`/ready and touches nothing else: the source sync
    waits for the install step, so a game started in the meantime runs on a consistent install. Prints the same
    NOCTURNE_UPD lines as --stage-update; the last one is `ready` (installs on close) or `fallback` (needs a build).
    """
    def emit(pct: int, stage: str, detail: str) -> None:
        clean = str(detail).replace("\r", " ").replace("\n", " ").replace("|", "/")
        print(f"NOCTURNE_UPD|{pct}|{stage}|{clean}", flush=True)

    cfg = ui.load_install_config()
    local = detect_local_version(cfg)
    channel = canonical_channel(channel_override or local["channel"])
    install_dir = ui.resolve_install_dir()
    os.makedirs(stage_root, exist_ok=True)
    work = os.path.join(stage_root, f"tmp-{os.getpid()}")
    try:
        # Leftovers from a download that never finished (PC shut down, launcher killed).
        for name in os.listdir(stage_root):
            path = os.path.join(stage_root, name)
            if name.startswith("tmp-") and os.path.isdir(path) and time.time() - os.path.getmtime(path) > 6 * 3600:
                shutil.rmtree(path, ignore_errors=True)

        emit(5, "check", f"Checking GitHub ({channel}) for latest build...")
        remote = fetch_github_latest(channel)
        short_sha = remote.get("short_sha") or str(remote.get("sha") or "")[:7]
        have = _auto_ready_meta(stage_root)
        if have and str(have["remote"]["sha"]) == str(remote["sha"]) and canonical_channel(str(have.get("channel") or "")) == channel:
            emit(95, "fallback" if have.get("needs_console") else "ready", f"{short_sha} already downloaded.")
            return 0

        extract_dir = os.path.join(work, "extract")
        if is_local_build_channel(channel):
            prebuilt_ok = False
            note = f"{'Special build' if is_special_channel(channel) else 'Dev branch'} ({channel}) builds locally on your PC."
        else:
            prebuilt_ok, note = _stage_prebuilt_engine(channel, remote["sha"], extract_dir, emit=emit)
        needs_game_build = (
            plan_game_dll_updates(install_dir, detect_installed_games(install_dir), force=False, engine_root=extract_dir)
            if prebuilt_ok
            else [("engine", note)]
        )
        ready = os.path.join(stage_root, AUTO_READY_DIR)
        meta = {
            "channel": channel,
            "remote": remote,
            "prebuilt_ok": bool(prebuilt_ok),
            "needs_console": bool((not prebuilt_ok) or bool(needs_game_build)),
            "clean_build": False,
            "extract_dir": os.path.join(ready, "extract"),
            "source_deferred": True,
            "note": note,
        }
        os.makedirs(work, exist_ok=True)
        with open(os.path.join(work, "stage_meta.json"), "w", encoding="utf-8") as mf:
            json.dump(meta, mf, indent=2)
        shutil.rmtree(ready, ignore_errors=True)
        os.replace(work, ready)
        if meta["needs_console"]:
            emit(95, "fallback", f"{short_sha} needs a local build: {note}")
        else:
            emit(95, "ready", f"Verified {short_sha}; installs when the Launcher closes.")
        return 0
    except Exception as exc:
        shutil.rmtree(work, ignore_errors=True)
        emit(-1, "error", str(exc))
        return 1


def _write_auto_result(stage_root: str, result: dict) -> None:
    path = os.path.join(os.path.dirname(os.path.abspath(stage_root)), AUTO_RESULT_NAME)
    try:
        tmp = path + ".tmp"
        with open(tmp, "w", encoding="utf-8") as rf:
            json.dump(result, rf, indent=2)
        os.replace(tmp, path)
    except OSError:
        pass


def run_auto_apply(stage_root: str, wait_pid: int) -> int:
    """Auto Update, step 2, run hidden by the Launcher as it closes. Installs the download from run_auto_stage
    only when nothing of ours is running, the download is still the latest commit on its branch, and it needs no
    local build. Anything else leaves the install alone (the download stays for the next close, or is dropped when
    the branch has moved on). The outcome goes to updates/auto_update_result.json for the next Launcher start.
    Never relaunches and never opens a console.
    """
    _wait_for_pid_exit(wait_pid, timeout_s=12.0)
    meta = _auto_ready_meta(stage_root)
    if not meta or not meta.get("prebuilt_ok") or meta.get("needs_console"):
        return 0
    if ui.find_running_exes(list(ui.ALL_NOCTURNE_EXES)):
        return 0  # a game or a new Launcher is open; try again on the next close
    ready = os.path.join(stage_root, AUTO_READY_DIR)
    channel = canonical_channel(str(meta.get("channel") or ""))
    remote = meta.get("remote") or {}
    short_sha = str(remote.get("short_sha") or str(remote.get("sha") or "")[:7])
    try:
        latest = fetch_github_latest(channel)
    except Exception:
        return 1  # offline: keep the download
    if str(latest.get("sha")) != str(remote.get("sha")):
        shutil.rmtree(ready, ignore_errors=True)  # the branch moved on; the next start downloads the new one
        return 0
    install_dir = ui.resolve_install_dir()
    try:
        update_repo_source(channel)
    except Exception as exc:
        _write_auto_result(stage_root, {"ok": False, "short_sha": short_sha, "channel": channel, "error": str(exc)})
        return 1
    if not _apply_staged_extract(os.path.join(ready, "extract"), install_dir):
        _write_auto_result(stage_root, {"ok": False, "short_sha": short_sha, "channel": channel, "error": "file swap failed"})
        return 1
    installed_games = detect_installed_games(install_dir)
    if installed_games:
        sync_bundled_mods(Path(install_dir), installed_games)
    stamp_installed_version(ui.load_install_config(), channel, remote)
    shutil.rmtree(ready, ignore_errors=True)
    _write_auto_result(stage_root, {"ok": True, "short_sha": short_sha, "channel": channel, "subject": str(remote.get("subject") or "")})
    return 0


def run_self_update(
    channel_override: str | None,
    wait_pid: int,
    relaunch: bool,
    launcher_exe: str | None = None,
    staged_dir: str | None = None,
    clean_build: bool = False,
) -> int:
    """Fast headless self-update invoked by Shadow Hearts Nocturne.exe.
    When `staged_dir` is provided, Stage 1 already downloaded & verified the update while the
    Launcher showed a live progress bar — this step simply waits for exit, performs the ~0.5s
    atomic swap, syncs bundled mods, and relaunches immediately.
    """
    _wait_for_pid_exit(wait_pid, timeout_s=12.0)
    cfg = ui.load_install_config()
    local = detect_local_version(cfg)
    channel = canonical_channel(channel_override or local["channel"])
    install_dir = ui.resolve_install_dir()

    engine_already_applied = False
    if staged_dir:
        meta_path = os.path.join(staged_dir, "stage_meta.json")
        try:
            if os.path.isfile(meta_path):
                with open(meta_path, "r", encoding="utf-8") as mf:
                    meta = json.load(mf)
                channel = canonical_channel(str(meta.get("channel") or channel))
                clean_build = bool(clean_build or meta.get("clean_build"))
                remote = meta.get("remote") or {}
                extract_dir = str(meta.get("extract_dir") or os.path.join(staged_dir, "extract"))
                if meta.get("prebuilt_ok") and os.path.isdir(extract_dir):
                    if not _apply_staged_extract(extract_dir, install_dir):
                        # Nothing was changed (the swap rolls itself back). Give the player the Launcher back,
                        # where Quick Update can be retried; the console fallback would exit on its own here.
                        shutil.rmtree(staged_dir, ignore_errors=True)
                        if relaunch:
                            _relaunch_launcher(install_dir, launcher_exe)
                        return 1
                    else:
                        engine_already_applied = True
                        installed_games = detect_installed_games(install_dir)
                        if not meta.get("needs_console"):
                            if installed_games:
                                sync_bundled_mods(Path(install_dir), installed_games)
                            stamp_installed_version(cfg, channel, remote if remote else None)
                            shutil.rmtree(staged_dir, ignore_errors=True)
                            if relaunch:
                                _relaunch_launcher(install_dir, launcher_exe)
                            return 0
        except Exception:
            pass
        shutil.rmtree(staged_dir, ignore_errors=True)
    else:
        try:
            remote = fetch_github_latest(channel)
            update_repo_source(channel)
            ensure_special_build_sdks(channel)
            prebuilt_ok = (
                False
                if (clean_build or is_local_build_channel(channel))
                else try_install_prebuilt_engine(channel, remote["sha"], install_dir, quiet=True)
            )
            installed_games = detect_installed_games(install_dir)
            needs_game_build = plan_game_dll_updates(install_dir, installed_games, force=False) if prebuilt_ok else [("engine", "local build")]

            if prebuilt_ok and not needs_game_build:
                if installed_games:
                    sync_bundled_mods(Path(install_dir), installed_games)
                stamp_installed_version(cfg, channel, remote)
                if relaunch:
                    _relaunch_launcher(install_dir, launcher_exe)
                return 0
        except Exception:
            pass

    # Needs visible progress (one-time migration, ABI change, or local engine compile fallback).
    # Pass --apply so run_interactive_updater still builds/stages the engine even though
    # update_repo_source() above already fast-forwarded git HEAD to the target commit.
    cmd = [
        sys.executable, "-u", os.path.abspath(__file__),
        "--channel", channel,
        "--non-interactive",
        "--apply",
    ]
    if clean_build:
        cmd.append("--clean-build")
    if engine_already_applied:
        cmd.append("--skip-engine")
    if relaunch:
        cmd.append("--relaunch")
    if launcher_exe:
        cmd.extend(["--launcher-exe", launcher_exe])
    creationflags = getattr(subprocess, "CREATE_NEW_CONSOLE", 0)
    if os.name == "nt":
        si = subprocess.STARTUPINFO()
        si.dwFlags |= subprocess.STARTF_USESHOWWINDOW
        si.wShowWindow = 1  # SW_SHOWNORMAL (do not inherit SW_HIDE from launcher self-update)
        subprocess.Popen(cmd, cwd=REPO_ROOT, startupinfo=si, creationflags=creationflags)
    else:
        subprocess.Popen(cmd, cwd=REPO_ROOT, creationflags=creationflags)
    return 0


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description="Check for & install Shadow Hearts: Nocturne updates from GitHub.")
    ap.add_argument("--check", action="store_true", help="Only check for updates without modifying files")
    ap.add_argument("--json", action="store_true", help="Output check result as JSON (for Launcher integration)")
    ap.add_argument("--channel", type=_channel_arg, default=None, help="Release channel (main, nightly, NfgOdin, NfgAnarchy, or NVIDIA-only)")
    ap.add_argument("--local-commit", default=None, help="Commit the running launcher was built from (its build stamp), for installs without .git")
    ap.add_argument("--set-channel", type=_channel_arg, default=None, help="Persist preferred release channel and exit")
    ap.add_argument("--stamp", action="store_true", help="Stamp current installed_commit/channel into install_config.json")
    ap.add_argument("--force", action="store_true", help="Rebuild even if already on the latest commit")
    ap.add_argument("--clean-build", action="store_true", help="Wipe build/engine cache before compiling locally (opt-in clean rebuild)")
    ap.add_argument("--apply", action="store_true", help="Always build/stage engine & check game.dll ABI even if source HEAD matches remote")
    ap.add_argument("--skip-engine", action="store_true", help="Skip re-downloading source & engine when already applied by --self-update")
    ap.add_argument("--non-interactive", action="store_true", help="Do not prompt interactively")
    ap.add_argument("--self-update", action="store_true", help="Silent 1-click launcher self-update (opens console only if compiling is needed)")
    ap.add_argument("--stage-update", action="store_true", help="Stage 1: download, verify, and extract update with live progress lines while Launcher stays open")
    ap.add_argument("--stage-dir", default=None, help="Temporary staging folder for --stage-update")
    ap.add_argument("--staged-dir", default=None, help="Pre-staged folder produced by --stage-update for instant ~0.5s swap in --self-update")
    ap.add_argument("--relaunch", action="store_true", help="Relaunch Shadow Hearts Nocturne.exe after updating")
    ap.add_argument("--launcher-exe", default=None, help="Explicit Shadow Hearts Nocturne.exe path to relaunch after updating")
    ap.add_argument("--wait-pid", type=int, default=0, help="Wait for this PID to exit before swapping executables")
    ap.add_argument("--auto-stage", action="store_true", help="Auto Update: download & verify into --stage-dir/ready in the background, change nothing else")
    ap.add_argument("--auto-apply", action="store_true", help="Auto Update: install --staged-dir/ready after --wait-pid exits, if nothing of ours is running")
    args = ap.parse_args(argv)

    cfg = ui.load_install_config()

    if args.set_channel:
        cfg["update_channel"] = args.set_channel
        ui.save_install_config(cfg)
        if args.json:
            print(json.dumps({"ok": True, "channel": args.set_channel}))
        else:
            print(f"Update channel set to: {args.set_channel}")
        return 0

    if args.stamp:
        ch = args.channel or detect_local_version(cfg)["channel"]
        remote = None
        try:
            remote = fetch_github_latest(ch, timeout=6.0)
        except Exception:
            pass
        stamp_installed_version(cfg, ch, remote)
        return 0

    if args.check:
        local = detect_local_version(cfg, build_commit=args.local_commit, channel_hint=args.channel)
        channel = args.channel or local["channel"]
        try:
            remote = fetch_github_latest(channel)
            cmp = compare_versions(local, remote)
            cmp["ok"] = True
            if cmp["update_available"]:
                changes, notes, total = fetch_changes(cmp["local_sha"], cmp["remote_sha"])
                cmp["changes"] = changes
                cmp["change_notes"] = notes
                cmp["changes_total"] = total
            if args.json:
                print(json.dumps(cmp))
            else:
                print_status_card(cmp)
            return 0
        except Exception as exc:
            if args.json:
                print(json.dumps({"ok": False, "channel": channel, "error": str(exc)}))
                return 1
            print(ui.paint(f"[ERROR] {exc}", ui.Style.CRIMSON), file=sys.stderr)
            return 1

    if args.auto_stage:
        if not args.stage_dir:
            print("--auto-stage needs --stage-dir", file=sys.stderr)
            return 2
        return run_auto_stage(args.channel, args.stage_dir)
    if args.auto_apply:
        if not args.staged_dir:
            print("--auto-apply needs --staged-dir", file=sys.stderr)
            return 2
        return run_auto_apply(args.staged_dir, args.wait_pid)
    if args.stage_update:
        sdir = args.stage_dir or tempfile.mkdtemp(prefix="nocturne_upd_stage_")
        return run_stage_update(args.channel, stage_dir=sdir, clean_build=args.clean_build)

    if args.self_update:
        return run_self_update(
            args.channel,
            wait_pid=args.wait_pid,
            relaunch=args.relaunch,
            launcher_exe=args.launcher_exe,
            staged_dir=args.staged_dir,
            clean_build=args.clean_build,
        )

    return run_interactive_updater(
        args.channel,
        force=args.force,
        non_interactive=args.non_interactive,
        relaunch=args.relaunch,
        apply_engine=args.apply,
        launcher_exe=args.launcher_exe,
        skip_engine=args.skip_engine,
        clean_build=args.clean_build,
    )


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except KeyboardInterrupt:
        print("\nUpdate cancelled.")
        raise SystemExit(ui.EXIT_USER_CANCELLED)
    except Exception as exc:
        print(f"\n[ERROR] {exc}", file=sys.stderr)
        raise SystemExit(1)
