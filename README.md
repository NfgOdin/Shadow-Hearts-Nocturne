<div align="center">

# 🌙 Shadow Hearts: Nocturne

## Feature Branch — Co-op Tuning (`coop-tuning`)

[![Branch](https://img.shields.io/badge/Branch-coop--tuning-D4A843?style=for-the-badge)](https://github.com/NfgOdin/Shadow-Hearts-Nocturne/tree/coop-tuning)
[![Target](https://img.shields.io/badge/Target-nightly-9B1B30?style=for-the-badge)](https://github.com/NfgOdin/Shadow-Hearts-Nocturne/tree/nightly)
[![License: MIT](https://img.shields.io/badge/License-MIT-C8A45D?style=for-the-badge)](LICENSE)

*Active multiplayer tuning and playtesting branch for **Online & LAN Co-op**, adding lobby/social features and live lockstep diagnostics before merging into [`nightly`](https://github.com/NfgOdin/Shadow-Hearts-Nocturne/tree/nightly).*

[**📖 Full Project README (`nightly`)**](https://github.com/NfgOdin/Shadow-Hearts-Nocturne/tree/nightly) · [**🏁 Stable Release (`main`)**](https://github.com/NfgOdin/Shadow-Hearts-Nocturne/tree/main) · [**🐛 Report Feedback**](https://github.com/NfgOdin/Shadow-Hearts-Nocturne/issues)

</div>

---

> [!NOTE]
> **What This Branch Is For**
> `coop-tuning` is a dedicated multiplayer testing branch branched off [`nightly`](https://github.com/NfgOdin/Shadow-Hearts-Nocturne/tree/nightly). Its goal is to iterate rapidly on online Co-op netcode, turn handoffs, desync recovery, and lobby/in-game social features—then merge verified improvements into `nightly`.
>
> For full installation instructions, tutorials, and project documentation, see the [`nightly`](https://github.com/NfgOdin/Shadow-Hearts-Nocturne/tree/nightly) or [`main`](https://github.com/NfgOdin/Shadow-Hearts-Nocturne/tree/main) README.

---

## What This Branch Adds (Targeting `nightly`)

### Core Co-op Features Tracked Here (Synced with `nightly`)
- **Public Waiting-Room Browser** — Browse and join open Co-op lobbies directly through the Nocturne Co-op Relay without needing to paste a room code out-of-band.
- **Lobby & In-Game Chat (`F8`)** — Real-time text chat in both the Co-op Lobby and during live gameplay across PS1 (*Koudelka*) and PS2 (*Shadow Hearts*) sessions.
- **In-Game Emote Picker (`F7`)** — Quick radial/list emote wheel for communicating with party members mid-battle or while exploring.
- **Host Kick Controls** — Room hosts can cleanly remove disconnected or disruptive players from the lobby or active session.
- **Live Guest `PeerTelemetry` Diagnostics** — Streams Guest frame/jitter/resync telemetry directly into the Host's `%TEMP%\nocturne_coop_live.txt` log for fast 2-PC desync debugging, alongside dedicated `engine-coop-tuning` test builds.

### Ongoing Tuning Focus
- Eliminating any remaining lockstep hitches, battle-turn handoff edge cases, and rubberbanding across high-jitter internet connections before promoting the full social/lobby suite into `nightly`.

---

## How to Test This Branch
1. Build `sh2launcher`, `nocturne_ps2`, `nocturne_psx`, and `ps2cooptest` (or switch to the `engine-coop-tuning` test build).
2. Host or join a room via **Launcher → Co-op Lobby** using the public waiting-room browser or a room code.
3. Test `F8` in-game chat, `F7` emotes, Host kick, and turn handoffs across battles; attach `%TEMP%\nocturne_coop_live.txt` if reporting a desync or hitch.

---

> [!IMPORTANT]
> **Legal Notice (BYOD):** Like `main` and `nightly`, this branch contains **ZERO** copyrighted game assets, BIOS files, disc images, or saves. See the [`main` README](https://github.com/NfgOdin/Shadow-Hearts-Nocturne/tree/main) for full details.
