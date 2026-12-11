# rcheevos, as vendored by NFG

- What: the RetroAchievements client library (rc_client, rapi, rcheevos runtime, rhash).
- Version: v12.5.0, released 2026-09-14.
- Source: https://github.com/RetroAchievements/rcheevos/archive/refs/tags/v12.5.0.tar.gz
- SHA-256 of that tarball: e6df83de4e18f0a19206e711e1e589624dcfcf6bf529c14f6dd2bb2d1ced983f
- License: MIT, Copyright (c) 2018 RetroAchievements.org. See LICENSE in this folder, which must stay with the code.
- Kept: `include/`, `src/`, `LICENSE`, `README.md`, `CHANGELOG.md`, unchanged. Left out: `test/`, `validator/`, the
  Swift package file.
- Built by: the `nocturne_rcheevos` target in the top level `CMakeLists.txt` (C99, warnings off). Not compiled:
  `rc_client_external.c`, `rc_client_raintegration.c` (Windows RAIntegration DLL bridge, not used), `rc_libretro.c`,
  `rapi/rc_api_editor.c`.

To update: download the new release tarball, record its SHA-256 here, replace `include/` and `src/` wholesale, keep
this file and `LICENSE` current, and run `scripts/verify_all.ps1`.
