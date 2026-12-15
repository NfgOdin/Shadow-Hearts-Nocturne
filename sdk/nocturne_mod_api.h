// Written by NFG.
#pragma once

/*
 * Shadow Hearts: Nocturne — Layer 4 Native C-API v1 SDK Header
 *
 * Build a 64-bit Windows DLL exporting `NocturneModInitV1` and drop it in:
 *   games/<slug>/mods/<YourMod>/plugins/<YourPlugin>.dll
 *
 * For player safety, Layer 4 native plugins are opt-in and require
 * `allow_native_plugins = 1` in `games/<slug>/keys.ini`.
 *
 * Example build with clang++ (llvm-mingw):
 *   clang++ -shared -O2 -std=c++20 -I sdk my_plugin.cpp -o my_plugin.dll
 */

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#if defined(_WIN32)
#define NOCTURNE_MOD_EXPORT __declspec(dllexport)
#else
#define NOCTURNE_MOD_EXPORT __attribute__((visibility("default")))
#endif

#define NOCTURNE_MOD_API_VERSION 1u

typedef struct NocturneModApiV1 {
    uint32_t api_version;       /* 1 */
    const char *game_slug;      /* "koudelka", "sh1", "sh2-covenant", "sh3-ftnw" */
    uint8_t *guest_ram;         /* Base pointer to guest RAM (2 MB PS1 or 32 MB PS2 EE) */
    uint32_t guest_ram_size;

    uint8_t  (*read_u8)(uint8_t *ram, uint32_t ram_size, uint32_t addr);
    uint16_t (*read_u16)(uint8_t *ram, uint32_t ram_size, uint32_t addr);
    uint32_t (*read_u32)(uint8_t *ram, uint32_t ram_size, uint32_t addr);
    void     (*write_u8)(uint8_t *ram, uint32_t ram_size, uint32_t addr, uint8_t val);
    void     (*write_u16)(uint8_t *ram, uint32_t ram_size, uint32_t addr, uint16_t val);
    void     (*write_u32)(uint8_t *ram, uint32_t ram_size, uint32_t addr, uint32_t val);
} NocturneModApiV1;

typedef struct NocturneModCallbacksV1 {
    void (*on_boot)(const NocturneModApiV1 *api);
    void (*on_frame)(const NocturneModApiV1 *api, uint64_t frame_index);
    void (*on_battle_start)(const NocturneModApiV1 *api, uint32_t battle_id);
    void (*on_turn_begin)(const NocturneModApiV1 *api, uint32_t actor_slot);
    void (*on_ring_result)(const NocturneModApiV1 *api, uint32_t actor_slot, uint32_t hits, uint32_t perfects);
    void (*on_area_load)(const NocturneModApiV1 *api, const char *area_code);
} NocturneModCallbacksV1;

/* Required DLL entry point exported by Layer 4 native plugins. */
NOCTURNE_MOD_EXPORT bool NocturneModInitV1(const NocturneModApiV1 *api, NocturneModCallbacksV1 *out_callbacks);

/*
 * API v2: everything in v1, plus taking over controller port 1 and asking for a small copy of the picture.
 *
 * Export `NocturneModInitV2` to get it. The engine looks for v2 first and falls back to v1, so v1 plugins keep working
 * unchanged. Call these functions only from inside a callback (the game thread). The override and the picture are off
 * in online co-op: set_pad_override then returns false.
 */
#define NOCTURNE_MOD_API_VERSION_2 2u

/* Button bits. A set bit means pressed, in every game. */
#define NOCTURNE_PAD_CROSS    (1u << 0)
#define NOCTURNE_PAD_CIRCLE   (1u << 1)
#define NOCTURNE_PAD_SQUARE   (1u << 2)
#define NOCTURNE_PAD_TRIANGLE (1u << 3)
#define NOCTURNE_PAD_L1       (1u << 4)
#define NOCTURNE_PAD_R1       (1u << 5)
#define NOCTURNE_PAD_L2       (1u << 6)
#define NOCTURNE_PAD_R2       (1u << 7)
#define NOCTURNE_PAD_SELECT   (1u << 8)
#define NOCTURNE_PAD_START    (1u << 9)
#define NOCTURNE_PAD_UP       (1u << 10)
#define NOCTURNE_PAD_DOWN     (1u << 11)
#define NOCTURNE_PAD_LEFT     (1u << 12)
#define NOCTURNE_PAD_RIGHT    (1u << 13)

typedef struct NocturnePadState {
    uint32_t buttons;          /* NOCTURNE_PAD_* */
    uint8_t lx, ly, rx, ry;    /* 0 to 255, 128 is the middle */
} NocturnePadState;

typedef struct NocturneModApiV2 {
    NocturneModApiV1 v1;       /* v1.api_version is 2 here */
    uint32_t struct_size;      /* sizeof(NocturneModApiV2) in the engine that loaded you */
    void *host;                /* pass this as the first argument below */

    /* Replace the player's controller for ttl_frames game frames (1 to 600), starting with this one. Call it again to
     * change or extend it. When it runs out the player has the controller back, so a plugin that stops can't leave a
     * button held. */
    bool (*set_pad_override)(void *host, const NocturnePadState *pad, uint32_t ttl_frames);
    void (*clear_pad_override)(void *host);
    /* What the player is really pressing, never the override. */
    bool (*get_player_pad)(void *host, NocturnePadState *out);

    /* Ask for one picture of the game (no menus, overlays or picture filters), scaled to fit inside max_width x
     * max_height at 4:3. The engine makes at most two a second; a request waits for its turn. The picture usually
     * arrives one to three frames after the frame it shows: take_frame's frame_index says which frame that was.
     * Returns false where the engine can't make pictures (the PS2 games, for now). */
    bool (*request_frame)(void *host, uint32_t max_width, uint32_t max_height);
    /* The finished picture as RGBA8888 rows, top first. Returns the bytes needed, or 0 while there is none. The copy
     * happens, and the picture is handed over for good, only when `capacity` is big enough. */
    uint32_t (*take_frame)(void *host, uint8_t *rgba, uint32_t capacity, uint32_t *width, uint32_t *height, uint64_t *frame_index);
} NocturneModApiV2;

typedef struct NocturneModCallbacksV2 {
    void (*on_boot)(const NocturneModApiV2 *api);
    void (*on_frame)(const NocturneModApiV2 *api, uint64_t frame_index);
    void (*on_battle_start)(const NocturneModApiV2 *api, uint32_t battle_id);
    void (*on_turn_begin)(const NocturneModApiV2 *api, uint32_t actor_slot);
    void (*on_ring_result)(const NocturneModApiV2 *api, uint32_t actor_slot, uint32_t hits, uint32_t perfects);
    void (*on_area_load)(const NocturneModApiV2 *api, const char *area_code);
    /* The plugin is about to be unloaded (mod turned off, mods reloaded, game closing). Stop your threads here. */
    void (*on_shutdown)(void);
} NocturneModCallbacksV2;

NOCTURNE_MOD_EXPORT bool NocturneModInitV2(const NocturneModApiV2 *api, NocturneModCallbacksV2 *out_callbacks);

#ifdef __cplusplus
}
#endif
