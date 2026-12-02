#!/usr/bin/env python3
"""Spam-safe community Credits & Notable Mentions updater for assets/credits.json.

Full multi-category tier ladder (excluding pinned Creators NfgOdin / NfgAnarchy & bots):
  - Playtesters & Bug Hunters (GitHub Issues labeled bug / confirmed / playtest,
    excluding invalid / duplicate / spam / wontfix / not_planned):
      * Tier 1: Playtester        (1+ verified issue)
      * Tier 2: Visual Scout      (verified issue with screenshot attached)
                Clip Chronicler   (verified issue with video clip attached)
      * Tier 3: Bug Hunter        (5+ verified issues — double-ring seal)
      * Tier 4: Elite Bug Hunter  (15+ verified issues — double-ring gold seal)
  - Mod & HD Pack Makers (Merged PRs touching assets/mods/ or tools/mod_studio/):
      * Tier 1: Mod Apprentice    (1 merged PR)
      * Tier 2: Mod Craftsman     (3+ merged PRs)
      * Tier 3: Master Modsmith   (5+ merged PRs — double-ring seal)
  - Translators & Artists (Merged PRs touching assets/lang/ or assets/covers|cards|icons/):
      * Tier 1: Scribe / Artist           (1 merged PR)
      * Tier 2: Senior Scribe / Illustrator (3+ merged PRs)
      * Tier 3: Grand Archivist           (5+ merged PRs — double-ring seal)
  - Special Thanks / Code Contributors (Other merged PRs):
      * Tier 1: Contributor       (1 merged PR)
      * Tier 2: Core Contributor  (3+ merged PRs)
      * Tier 3: Engine Architect  (10+ merged PRs — double-ring seal)
  - Stargazers:
      * Credited contributors who also starred the repo earn the bonus `stargazer: true` (★) flair.
      * The collective "GitHub Stargazers" thank-you card updates its live star count.

All manual entries ("manual": true), Supporters (PayPal opt-in), and Reddit Helpers are preserved untouched.
"""

from __future__ import annotations

import argparse
import datetime
import json
import os
import pathlib
import re
import sys
import urllib.error
import urllib.request
from typing import Any, Dict, Iterable, List, Optional, Set, Tuple

if hasattr(sys.stdout, "reconfigure"):
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
if hasattr(sys.stderr, "reconfigure"):
    sys.stderr.reconfigure(encoding="utf-8", errors="replace")

PINNED_CREATORS_LOWER = {"nfgodin", "nfganarchy"}
VERIFIED_ISSUE_LABELS = {"bug", "confirmed", "playtest"}
FEATURE_ISSUE_LABELS = {"enhancement", "feature", "feature-request"}
EXCLUDED_ISSUE_LABELS = {"invalid", "duplicate", "spam", "wontfix"}

_VIDEO_RE = re.compile(
    r"(\.(mp4|webm|mov|mkv)\b|youtube\.com/watch|youtu\.be/|streamable\.com/|clips\.twitch\.tv/)",
    re.IGNORECASE,
)
_IMAGE_RE = re.compile(
    r"(!\[[^\]]*\]\([^\)]+\)|<img\s[^>]*src=|\.(png|jpe?g|webp|gif)\b|github\.com/user-attachments/assets/)",
    re.IGNORECASE,
)


def _is_ignored_user(login: str) -> bool:
    low = (login or "").strip().lower()
    return (not low) or (low in PINNED_CREATORS_LOWER) or low.endswith("[bot]")


def _gh_get_json(url: str, token: str) -> Any:
    req = urllib.request.Request(
        url,
        headers={
            "Accept": "application/vnd.github+json",
            "User-Agent": "Shadow-Hearts-Nocturne-Credits-Sync/1.0",
            **({"Authorization": f"Bearer {token}"} if token else {}),
        },
    )
    with urllib.request.urlopen(req, timeout=20) as resp:
        return json.loads(resp.read().decode("utf-8"))


def _gh_paginate(base_url: str, token: str, max_pages: int = 10) -> List[Dict[str, Any]]:
    items: List[Dict[str, Any]] = []
    for page in range(1, max_pages + 1):
        sep = "&" if "?" in base_url else "?"
        chunk = _gh_get_json(f"{base_url}{sep}per_page=100&page={page}", token)
        if not isinstance(chunk, list) or not chunk:
            break
        items.extend(chunk)
        if len(chunk) < 100:
            break
    return items


def classify_pr_files(paths: Iterable[str]) -> Tuple[str, str]:
    """Return (section_key, base_kind) for a merged PR's changed file paths."""
    norm = [p.replace("\\", "/").lstrip("/") for p in paths]
    if any(p.startswith("assets/lang/") for p in norm):
        return ("translators", "translator")
    if any(p.startswith(("assets/covers/", "assets/cards/", "assets/icons/")) for p in norm):
        return ("translators", "artist")
    if any(p.startswith(("assets/mods/", "tools/mod_studio/")) for p in norm):
        return ("modders", "modder")
    return ("special_thanks", "contributor")


def _tester_tier(cnt: int, has_image: bool, has_video: bool) -> Tuple[int, str]:
    if cnt >= 15:
        return (4, "Elite Bug Hunter")
    if cnt >= 5:
        return (3, "Bug Hunter")
    if has_video:
        return (2, "Clip Chronicler")
    if has_image:
        return (2, "Visual Scout")
    return (1, "Playtester")


def _pr_tier(section: str, base_kind: str, cnt: int) -> Tuple[int, str]:
    if section == "modders":
        if cnt >= 5:
            return (3, "Master Modsmith")
        if cnt >= 3:
            return (2, "Mod Craftsman")
        return (1, "Mod Apprentice")
    if section == "translators":
        if cnt >= 5:
            return (3, "Grand Archivist")
        if cnt >= 3:
            return (2, "Illustrator" if base_kind == "artist" else "Senior Scribe")
        return (1, "Artist" if base_kind == "artist" else "Scribe")
    if cnt >= 10:
        return (3, "Engine Architect")
    if cnt >= 3:
        return (2, "Core Contributor")
    return (1, "Contributor")


def compute_auto_entries(
    issues: List[Dict[str, Any]],
    merged_prs: List[Dict[str, Any]],
    pr_files_by_number: Dict[int, List[str]],
    today_iso: str,
    stargazers: Optional[Set[str]] = None,
) -> Dict[str, List[Dict[str, Any]]]:
    """Compute spam-safe auto-promoted tiered entries grouped by credits.json section key."""
    stars_lower = {s.strip().lower() for s in (stargazers or set()) if s}

    # 1. Count verified playtest / bug issues + shipped feature requests per author
    issue_counts: Dict[str, int] = {}
    issue_has_img: Dict[str, bool] = {}
    issue_has_vid: Dict[str, bool] = {}
    issue_latest: Dict[str, str] = {}
    issue_display: Dict[str, str] = {}

    feat_counts: Dict[str, int] = {}
    feat_latest: Dict[str, str] = {}
    feat_display: Dict[str, str] = {}

    for it in issues:
        if "pull_request" in it:
            continue
        state = (it.get("state") or "").lower()
        reason = (it.get("state_reason") or "").lower()
        if reason == "not_planned":
            continue
        labels = {(lb.get("name") or "").strip().lower() for lb in (it.get("labels") or [])}
        if labels & EXCLUDED_ISSUE_LABELS:
            continue
        user = (it.get("user") or {}).get("login") or ""
        if _is_ignored_user(user):
            continue
        key = user.lower()
        created = (it.get("created_at") or today_iso)[:10]

        # Shipped / accepted feature requests (labeled enhancement/feature AND closed as completed)
        is_shipped_feature = bool(labels & FEATURE_ISSUE_LABELS) and (state == "closed" and reason == "completed")
        if is_shipped_feature:
            feat_display[key] = user
            feat_counts[key] = feat_counts.get(key, 0) + 1
            if key not in feat_latest or created > feat_latest[key]:
                feat_latest[key] = created
            if not (labels & VERIFIED_ISSUE_LABELS):
                continue

        is_verified = bool(labels & VERIFIED_ISSUE_LABELS) or (state == "closed" and reason == "completed")
        if not is_verified:
            continue
        body = it.get("body") or ""
        issue_display[key] = user
        issue_counts[key] = issue_counts.get(key, 0) + 1
        if _VIDEO_RE.search(body):
            issue_has_vid[key] = True
        if _IMAGE_RE.search(body):
            issue_has_img[key] = True
        if key not in issue_latest or created > issue_latest[key]:
            issue_latest[key] = created

    community_ideas: List[Dict[str, Any]] = []
    for key, cnt in sorted(feat_counts.items(), key=lambda kv: (-kv[1], kv[0])):
        login = feat_display[key]
        if cnt >= 5:
            ftier, frole = (3, "Grand Visionary")
        elif cnt >= 3:
            ftier, frole = (2, "Feature Visionary")
        else:
            ftier, frole = (1, "Idea Architect")
        community_ideas.append({
            "name": login,
            "role": frole,
            "note": f"Proposed {cnt} accepted & shipped feature request{'s' if cnt != 1 else ''} on GitHub Issues.",
            "url": f"https://github.com/{login}",
            "added": feat_latest.get(key, today_iso),
            "count": cnt,
            "tier": ftier,
            "stargazer": key in stars_lower,
            "manual": False,
        })

    testers: List[Dict[str, Any]] = []
    for key, cnt in sorted(issue_counts.items(), key=lambda kv: (-kv[1], kv[0])):
        login = issue_display[key]
        tier, role = _tester_tier(cnt, issue_has_img.get(key, False), issue_has_vid.get(key, False))
        evidence_bits: List[str] = []
        if issue_has_vid.get(key):
            evidence_bits.append("video")
        if issue_has_img.get(key):
            evidence_bits.append("screenshot")
        ev_suffix = f" (with {' & '.join(evidence_bits)} proof)" if evidence_bits else ""
        testers.append({
            "name": login,
            "role": role,
            "note": f"Contributed {cnt} verified playtest / bug report{'s' if cnt != 1 else ''}{ev_suffix} on GitHub Issues.",
            "url": f"https://github.com/{login}",
            "added": issue_latest.get(key, today_iso),
            "count": cnt,
            "tier": tier,
            "stargazer": key in stars_lower,
            "manual": False,
        })

    # 2. Classify merged PRs per author per section
    pr_counts: Dict[Tuple[str, str], int] = {}
    pr_kinds: Dict[Tuple[str, str], str] = {}
    pr_dates: Dict[Tuple[str, str], str] = {}
    pr_display: Dict[str, str] = {}
    for pr in merged_prs:
        if not pr.get("merged_at"):
            continue
        user = (pr.get("user") or {}).get("login") or ""
        if _is_ignored_user(user):
            continue
        num = int(pr.get("number") or 0)
        section, kind = classify_pr_files(pr_files_by_number.get(num, []))
        ukey = user.lower()
        pr_display[ukey] = user
        sk = (section, ukey)
        pr_counts[sk] = pr_counts.get(sk, 0) + 1
        pr_kinds[sk] = kind
        mdate = (pr.get("merged_at") or today_iso)[:10]
        if sk not in pr_dates or mdate > pr_dates[sk]:
            pr_dates[sk] = mdate

    by_section: Dict[str, List[Dict[str, Any]]] = {
        "testers": testers,
        "modders": [],
        "translators": [],
        "community_helpers": community_ideas,
        "special_thanks": [],
    }
    for (section, ukey), cnt in sorted(pr_counts.items(), key=lambda kv: (-kv[1], kv[0][1])):
        login = pr_display[ukey]
        tier, role = _pr_tier(section, pr_kinds[(section, ukey)], cnt)
        by_section[section].append({
            "name": login,
            "role": role,
            "note": f"Contributed {cnt} merged {role.lower()} pull request{'s' if cnt != 1 else ''} on GitHub.",
            "url": f"https://github.com/{login}",
            "added": pr_dates[(section, ukey)],
            "count": cnt,
            "tier": tier,
            "stargazer": ukey in stars_lower,
            "manual": False,
        })
    return by_section


def merge_credits_roster(
    existing: Dict[str, Any],
    auto_sections: Dict[str, List[Dict[str, Any]]],
    today_iso: str,
    total_stars: Optional[int] = None,
) -> Dict[str, Any]:
    """Merge auto-generated entries into existing credits.json while preserving all manual entries."""
    out = json.loads(json.dumps(existing))
    out["version"] = int(out.get("version") or 1)
    for sec_key in ("supporters", "testers", "modders", "translators", "community_helpers", "special_thanks"):
        cur_list = list(out.get(sec_key) or [])
        manual_items = [e for e in cur_list if e.get("manual", True)]
        manual_names: Set[str] = {(e.get("name") or "").strip().lower() for e in manual_items}
        if sec_key == "special_thanks" and total_stars is not None and total_stars > 0:
            for m in manual_items:
                if (m.get("name") or "").strip().lower() == "github stargazers":
                    m["count"] = int(total_stars)
        merged = list(manual_items)
        for auto_entry in auto_sections.get(sec_key, []):
            if (auto_entry.get("name") or "").strip().lower() in manual_names:
                continue
            merged.append(auto_entry)
        out[sec_key] = merged
    if out != existing:
        out["updated"] = today_iso
    return out


def main() -> int:
    ap = argparse.ArgumentParser(description="Sync spam-safe community Credits & Notable Mentions from GitHub.")
    ap.add_argument("--repo", default=os.environ.get("GITHUB_REPOSITORY", "NfgOdin/Shadow-Hearts-Nocturne"))
    ap.add_argument("--credits-file", default="assets/credits.json")
    ap.add_argument("--dry-run", action="store_true")
    args = ap.parse_args()

    token = os.environ.get("GITHUB_TOKEN", "")
    credits_path = pathlib.Path(args.credits_file)
    existing = json.loads(credits_path.read_text(encoding="utf-8"))
    today_iso = datetime.date.today().isoformat()

    issues = _gh_paginate(f"https://api.github.com/repos/{args.repo}/issues?state=all", token)
    prs = _gh_paginate(f"https://api.github.com/repos/{args.repo}/pulls?state=closed", token)
    merged_prs = [p for p in prs if p.get("merged_at")]

    stargazer_logins: Set[str] = set()
    total_stars: Optional[int] = None
    try:
        repo_meta = _gh_get_json(f"https://api.github.com/repos/{args.repo}", token)
        if isinstance(repo_meta, dict) and "stargazers_count" in repo_meta:
            total_stars = int(repo_meta["stargazers_count"])
        stars = _gh_paginate(f"https://api.github.com/repos/{args.repo}/stargazers", token, max_pages=10)
        stargazer_logins = {(s.get("login") or "").strip().lower() for s in stars if isinstance(s, dict) and s.get("login")}
    except urllib.error.URLError:
        pass

    pr_files: Dict[int, List[str]] = {}
    for pr in merged_prs:
        num = int(pr.get("number") or 0)
        if num <= 0:
            continue
        try:
            files = _gh_paginate(f"https://api.github.com/repos/{args.repo}/pulls/{num}/files", token, max_pages=3)
            pr_files[num] = [f.get("filename", "") for f in files if isinstance(f, dict)]
        except urllib.error.URLError:
            pr_files[num] = []

    auto_sections = compute_auto_entries(issues, merged_prs, pr_files, today_iso, stargazers=stargazer_logins)
    updated = merge_credits_roster(existing, auto_sections, today_iso, total_stars=total_stars)

    if updated == existing:
        print("[sync_credits] No new community credits changes.")
        return 0

    if args.dry_run:
        print(json.dumps(updated, ensure_ascii=False, indent=2))
        return 0

    credits_path.write_text(json.dumps(updated, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    print(f"[sync_credits] Updated {credits_path} cleanly.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
