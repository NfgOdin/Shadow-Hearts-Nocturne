<div align="center">

# 🌙 Shadow Hearts: Nocturne

## Feature Branch — RetroAchievements (`retro-achievements`)

[![Branch](https://img.shields.io/badge/Branch-retro--achievements-58A6FF?style=for-the-badge)](https://github.com/NfgOdin/Shadow-Hearts-Nocturne/tree/retro-achievements)
[![Target](https://img.shields.io/badge/Target-nightly-9B1B30?style=for-the-badge)](https://github.com/NfgOdin/Shadow-Hearts-Nocturne/tree/nightly)
[![License: MIT](https://img.shields.io/badge/License-MIT-C8A45D?style=for-the-badge)](LICENSE)

*Experimental development branch implementing native **RetroAchievements** (`rcheevos`) integration across the entire Quadrilogy before merging into [`nightly`](https://github.com/NfgOdin/Shadow-Hearts-Nocturne/tree/nightly).*

[**📖 Full Project README (`nightly`)**](https://github.com/NfgOdin/Shadow-Hearts-Nocturne/tree/nightly) · [**🏁 Stable Release (`main`)**](https://github.com/NfgOdin/Shadow-Hearts-Nocturne/tree/main) · [**🐛 Report Feedback**](https://github.com/NfgOdin/Shadow-Hearts-Nocturne/issues)

</div>

---

> [!NOTE]
> **What This Branch Is For**
> `retro-achievements` is a focused feature branch branched off [`nightly`](https://github.com/NfgOdin/Shadow-Hearts-Nocturne/tree/nightly). Its goal is to add full **Softcore RetroAchievements** support (`rcheevos` / `rc_client`) to the Gothic Launcher and both native runtimes (**PS1 *Koudelka*** and **PS2 *Shadow Hearts I / II / III***), test it live against real discs, and then merge it cleanly into `nightly`.
>
> For full installation instructions, tutorials, and project documentation, see the [`nightly`](https://github.com/NfgOdin/Shadow-Hearts-Nocturne/tree/nightly) or [`main`](https://github.com/NfgOdin/Shadow-Hearts-Nocturne/tree/main) README.

---

## What This Branch Adds (Targeting `nightly`)

### Implemented in This Branch
- **Vendored `rcheevos` (MIT C99) + Native WinHTTP/DPAPI** — Zero new external DLLs; uses Windows built-in WinHTTP for async API/badge calls and Windows DPAPI (`CryptProtectData`) so login tokens in `launcher.ini` are encrypted and raw passwords are never stored.
- **Virtual-Disc MD5 Hashing (Zero Raw ISO Required)** — Computes exact `rcheevos` PS1 (`rc_hash_psx`) and PS2 (`rc_hash_ps2`) MD5 hashes directly from unpacked `disc1_files/SYSTEM.CNF` + boot ELF / `exe/SLUS_010.51`, with strict hash validation (never spoofs hashes on patched ELFs).
- **Live In-Game Evaluation (All 4 Games)** — Direct main RAM + Scratchpad reads every frame on both `nocturne_ps2.exe` (32 MB RAM + 16 KB Scratchpad) and `nocturne_psx.exe` (2 MB RAM + 1 KB Scratchpad), with multi-disc swap support, **Rich Presence**, and distinct Royal Blue & Gold unlock toasts with cached PNG badges.
- **User-Selectable Achievement Mode (`Both` by default)** — Switch between `Both (Nocturne + RA)`, `Nocturne Only`, or `RetroAchievements Only` right in the Launcher Trophies header.
- **Launcher RA Login & Trophy Gallery** — Sign in once globally in **Launcher → Achievements → RetroAchievements**, view per-game RA sets with cached 48×48 PNG badges (`cache/ra_badges/`), filter All/Unlocked/Locked, and monitor status or disconnect from the in-game **F1** Trophy Gallery.
- **Backward-Compatible Save-State Sidecars (`.state.ra`)** — Saves `rcheevos` multi-frame progress beside each `.state` file without altering `PSXSTAT1`/`PSXSTAT2` or PS2 `.state` binary formats.

### Deferred / Planned for Later
- **Hardcore Mode & Leaderboards** — RetroAchievements blocks Hardcore unlocks and leaderboard submissions server-side until an emulator is formally reviewed and allowlisted by RA staff. Hardcore lockouts (disabling save-state loads, Lua memory mods, and Co-op injection) and official RA submission are intentionally deferred to a follow-up phase.

---

## How to Test This Branch
1. Build `sh2launcher`, `nocturne_ps2`, `nocturne_psx`, and `ps2ratest` (or run `ps2ratest.exe` & `ps2launchertest.exe` for automated checks).
2. Open `Shadow Hearts Nocturne.exe` → pick any installed game → **Achievements** → click the **RetroAchievements** pill.
3. Sign in with your RetroAchievements account, verify your game's achievement list and badges load, and launch the game to confirm the RA Softcore banner, **F1** status/Rich Presence, and live unlocks.

---

> [!IMPORTANT]
> **Legal Notice (BYOD):** Like `main` and `nightly`, this branch contains **ZERO** copyrighted game assets, BIOS files, disc images, or saves. See the [`main` README](https://github.com/NfgOdin/Shadow-Hearts-Nocturne/tree/main) for full details.
