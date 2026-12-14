# NFG TurnSync relay

The small UDP server behind co-op room codes. It hands out the 6-character codes, tells each player their public address, helps both sides punch through NAT at the same time, and relays traffic when a direct connection doesn't work. It only needs Python's standard library.

Co-op status: Koudelka supports up to 3 players and has been played live with 2. The 3-player mode and the PS2 games (up to 4 players) haven't been tested live. If you try them, press `F10` in game to record telemetry.

## Running it yourself

```bash
python3 tools/nfg_coop_relay/coop_relay.py --host 0.0.0.0 --port 47191
```

There's a `Dockerfile` and a `fly.toml` here if you'd rather host it on Fly.io (`fly launch --copy-config`, then `fly deploy`).

Then put `yourhost:47191` in the **Relay Server** field of the launcher's Co-op Lobby. On a LAN or a VPN (Tailscale, ZeroTier, Radmin) you don't need a relay at all; connect by IP.
