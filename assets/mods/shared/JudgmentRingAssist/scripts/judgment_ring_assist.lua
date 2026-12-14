-- Judgment Ring Assist (Shadow Hearts Trilogy — All Rings)
-- Supports:
--   * Ring needle speed scaling (100% / 75% / 50% / 25%) at native 60 FPS + normal audio
--   * Auto-Ring: Off / Always Hit / Always Strike (works on 1-hit, multi-hit, shop & lottery rings)
--   * Achievements are automatically paused while this mod is enabled (pauses_achievements: true)
--   * Automatically suspended in online Co-op (coop_safe: false)

local SPEED_FACTORS = { [0] = 1.0, [1] = 0.75, [2] = 0.50, [3] = 0.25 }
local SPEED_LABELS  = { [0] = "100%", [1] = "75%", [2] = "50%", [3] = "25%" }
local AUTO_LABELS   = { [0] = "Off", [1] = "Auto-Hit", [2] = "Auto-Strike" }

-- Verified live CRing layouts in EE RAM:
--   SH1           (SLUS-20347)            — signature "Ch" @ 0x004CAE40, CRing vtable 0x004D4A60 (fast-path 0x00AEBD60, size 0x4560)
--   SH2: Covenant (SLUS-21041/21044 + DC) — signature "BTL0" @ 0x00100120, CRing* pair @ 0x0043FD38/0x0043FD3C
--   SH3: FTNW     (SLUS-21326)            — signature "BTL " @ 0x00100D40, CRing* pair @ 0x003C868C/0x003C8690
local SH1_VTABLE        = 0x004D4A60
local SH1_PARENT_PTR    = 0x00AEA474
local SH1_FAST_OBJ      = 0x00AEBD60
local sh1_cached_obj    = 0
local sh1_scan_cd       = 0
local SH1_SCAN_LO       = 0x00500000
local SH1_SCAN_HI       = 0x01E00000
local SH1_SCAN_CHUNK    = 0x00400000
local sh1_scan_next     = SH1_SCAN_LO
local sh1_speed_patched = false
local sh1_fired         = {}
local sh1_prev_raw      = nil
local sh1_static_frames = 0

local PROFILES = {
    sh1 = {
        is_sh1         = true,
        sig_addr       = 0x004CAE40, -- "Changchun"
        rev_base_off   = 0x06C,      -- f32: seconds per 360 deg revolution (1.6f)
        rev_cur_off    = 0x070,      -- f32: active seconds per revolution (1.6f)
        needle_off     = 0x074,      -- f32: current needle angle in degrees (0..360)
        sec_base       = 0x42F0,     -- sector array (up to 6 slots, stride 0x18; unused slots have start == -1.0f)
        sec_stride     = 0x18,       -- +0x04 f32 start_deg, +0x08 f32 end_deg, +0x0C f32 strike_width_deg
        sec_max        = 6,
    },
    sh2 = {
        sig_addr       = 0x00100120,
        sig_val        = 0x304C5442, -- "BTL0"
        ptr0           = 0x0043FD38,
        ptr1           = 0x0043FD3C,
        state_off      = 0x046,      -- u8: 3=intro, 4=spinning, 6=ended
        rev_base_off   = 0x0B4,      -- f32: seconds per 360 deg revolution
        rev_cur_off    = 0x0BC,      -- f32: active seconds per revolution
        count_off      = 0x0FC,      -- u32: active sector count (1..12)
        sec_primary    = 0x100,      -- primary sector array (stride 0x24)
        sec_working    = 0x2B0,      -- working/render sector array (stride 0x24)
        sec_stride     = 0x24,
        needle_off     = 0x4AC,      -- f32: current needle angle in degrees (-180..180 or 0..360)
    },
    sh3 = {
        sig_addr       = 0x00100D40,
        sig_val        = 0x204C5442, -- "BTL "
        ptr0           = 0x003C868C,
        ptr1           = 0x003C8690,
        state_off      = 0x045,      -- u8: 3=intro, 4=spinning, 6=ended
        rev_base_off   = 0x114,      -- f32: seconds per 360 deg revolution
        rev_cur_off    = 0x11C,      -- f32: active seconds per revolution
        count_off      = 0x158,      -- u32: active sector count (1..12)
        sec_primary    = 0x15C,      -- primary sector array (stride 0x24)
        sec_working    = 0x30C,      -- working/render sector array (stride 0x24)
        sec_stride     = 0x24,
        needle_off     = 0x508,      -- f32: current needle angle in degrees (-180..180 or 0..360)
    },
}

local active_profile = nil
local ring_was_active = false
local ring_patched = false
local ring_last_state = -1
local ring_fired = {}
local press_hold = 0
local press_cooldown = 0
local prev_needle_deg = nil

local function read_s16(addr)
    local v = read_u16(addr)
    if v >= 32768 then return v - 65536 end
    return v
end

local function write_s16(addr, v)
    local iv = floor(v + 0.5)
    if iv < 0 then iv = iv + 65536 end
    write_u16(addr, iv % 65536)
end

local function norm_deg(a)
    a = a % 360.0
    if a < 0.0 then a = a + 360.0 end
    return a
end

local function detect_profile()
    if read_u8(0x004CAE40) == 0x43 and read_u8(0x004CAE41) == 0x68 then
        return PROFILES.sh1
    end
    for k, p in pairs(PROFILES) do
        if not p.is_sh1 and read_u32(p.sig_addr) == p.sig_val then
            return p
        end
    end
    return nil
end

-- A ring counts once its base revolution time is set (+0x6C). That happens while the ring is still opening,
-- before the needle moves (+0x70 is 0 until then), so the search below finds it before the first zone comes round.
local function is_valid_sh1_ring(obj)
    if obj < SH1_SCAN_LO or obj >= SH1_SCAN_HI or (obj % 4) ~= 0 then return false end
    if read_u32(obj) ~= SH1_VTABLE then return false end
    local rev = read_f32(obj + 0x06C)
    return rev > 0.15 and rev < 20.0
end

-- SH1 allocates the ring on the heap and nothing in the game's fixed data points at it (seen at 0x00E23160 in a
-- field battle, outside the old 0x00AEBD60 guess). One scan_bytes call looks at 4 MB at most, so the heap is
-- searched one 4 MB piece every few frames, round robin, starting from where the last ring was found.
local function scan_sh1_chunk()
    local lo = sh1_scan_next
    local hi = min(lo + SH1_SCAN_CHUNK, SH1_SCAN_HI)
    sh1_scan_next = (hi >= SH1_SCAN_HI) and SH1_SCAN_LO or hi
    local pos = lo
    for _ = 1, 8 do
        local f = scan_bytes("60 4A 4D 00", pos, hi)
        if not f or f < 0 then return 0 end
        if is_valid_sh1_ring(f) then return f end
        pos = f + 4
        if pos >= hi then return 0 end
    end
    return 0
end

local function get_active_sh1_obj()
    if sh1_cached_obj ~= 0 and is_valid_sh1_ring(sh1_cached_obj) then
        return sh1_cached_obj
    end
    local parent_ptr = read_u32(SH1_PARENT_PTR)
    if is_valid_sh1_ring(parent_ptr) then
        sh1_cached_obj = parent_ptr
        return sh1_cached_obj
    end
    if is_valid_sh1_ring(SH1_FAST_OBJ) then
        sh1_cached_obj = SH1_FAST_OBJ
        return sh1_cached_obj
    end
    if sh1_scan_cd > 0 then
        sh1_scan_cd = sh1_scan_cd - 1
        return 0
    end
    sh1_scan_cd = 3
    local found = scan_sh1_chunk()
    if found ~= 0 then
        sh1_cached_obj = found
        sh1_scan_next = found - (found - SH1_SCAN_LO) % SH1_SCAN_CHUNK  -- next time, look where this one was first
        return found
    end
    return 0
end

local function reset_sh1_ring_state()
    sh1_speed_patched = false
    sh1_fired = {}
    press_hold = 0
    press_cooldown = 0
    prev_needle_deg = nil
end

local function tick_sh1(p)
    local obj = get_active_sh1_obj()
    if obj == 0 then
        reset_sh1_ring_state()
        sh1_prev_raw = nil
        sh1_static_frames = 0
        return
    end

    local raw_angle = read_f32(obj + p.needle_off)
    if raw_angle ~= raw_angle then return end -- NaN guard

    -- Detect idle/ended rings: out-of-range needle OR needle frozen for >= 10 frames.
    if raw_angle <= 0.01 or raw_angle >= 360.0 then
        reset_sh1_ring_state()
        sh1_prev_raw = raw_angle
        sh1_static_frames = 0
        return
    end

    if sh1_prev_raw ~= nil then
        local delta = raw_angle - sh1_prev_raw
        if delta < -10.0 then
            -- New ring started immediately (needle wrapped back near 0)
            reset_sh1_ring_state()
            sh1_static_frames = 0
        elseif math.abs(delta) < 0.001 then
            sh1_static_frames = sh1_static_frames + 1
            if sh1_static_frames >= 10 then
                reset_sh1_ring_state()
                sh1_prev_raw = raw_angle
                return
            end
        else
            sh1_static_frames = 0
        end
    end
    sh1_prev_raw = raw_angle

    -- 1) Needle speed: SH1 re-derives rev_cur (+0x70) from rev_base (+0x6C), so patch BOTH.
    if not sh1_speed_patched then
        local spd_idx = clamp(floor(get_setting("ring_speed", 0) + 0.5), 0, 3)
        local speed_factor = SPEED_FACTORS[spd_idx] or 1.0
        if speed_factor < 0.999 then
            local rev = read_f32(obj + p.rev_cur_off)
            if rev > 0.15 and rev < 12.0 then
                local new_rev = rev / speed_factor
                write_f32(obj + p.rev_base_off, new_rev)
                write_f32(obj + p.rev_cur_off, new_rev)
            end
        end
        sh1_speed_patched = true
    end

    -- 2) Auto-Ring: read verified multi-hit sector array at CRing + 0x42F0 (stride 0x18).
    --    Each slot: +0x04 f32 start_deg (-1.0 if unused), +0x08 f32 end_deg, +0x0C f32 strike_width_deg.
    local auto_mode = clamp(floor(get_setting("auto_ring", 0) + 0.5), 0, 2)
    if auto_mode == 0 then return end

    if press_hold > 0 then
        pad_press("CROSS")
        press_hold = press_hold - 1
        return
    end
    if press_cooldown > 0 then
        press_cooldown = press_cooldown - 1
        return
    end

    local deg = norm_deg(raw_angle)
    local step = 3.8
    if prev_needle_deg ~= nil then
        local d = deg - prev_needle_deg
        if d > 0.1 and d < 30.0 then step = d end
    end
    prev_needle_deg = deg

    for i = 0, p.sec_max - 1 do
        if not sh1_fired[i] then
            local s  = obj + p.sec_base + i * p.sec_stride
            local st = read_f32(s + 0x04)
            local ed = read_f32(s + 0x08)
            local sw = read_f32(s + 0x0C)
            -- Unused slots have start == -1.0f; skip NaN or invalid arcs.
            if st == st and ed == ed and sw == sw and st >= 0.0 and st < 360.0 and ed > st + 1.0 and ed <= 360.5 then
                local fire = false
                if auto_mode == 2 and sw > 0.5 and sw <= (ed - st) then
                    -- Always Strike: trailing edge [ed - sw, ed].
                    -- Compensate for 1-frame pad-poll latency by evaluating the predicted next-frame angle (deg + step),
                    -- so narrow 10-12 deg Strike zones are hit dead-center instead of overshooting past ed.
                    local pred = deg + step
                    local zone_lo = ed - sw
                    local zone_hi = ed
                    local margin = min(1.0, sw * 0.15)
                    local fire_lo = zone_lo + margin
                    local fire_hi = zone_hi - 0.5
                    if fire_lo > fire_hi then fire_lo = zone_lo end
                    fire = (pred >= fire_lo and pred <= fire_hi)
                else
                    -- Always Hit: safe interior of [st, ed - sw] (or full arc if no strike zone)
                    local safe_hi = (sw > 0.5 and (ed - st) > sw + 8.0) and (ed - sw - 2.0) or (ed - 1.0)
                    local fire_lo = st + min(4.0, (safe_hi - st) * 0.25)
                    fire = (deg >= fire_lo and deg <= safe_hi)
                end

                if fire then
                    pad_press("CROSS")
                    press_hold = 1
                    press_cooldown = 3
                    sh1_fired[i] = true
                    break
                end
            end
        end
    end
end

local function get_active_ring_ptr(p)
    local p0 = read_u32(p.ptr0)
    local p1 = read_u32(p.ptr1)
    if p0 >= 0x00100000 and p0 < 0x01F00000 and (p0 % 4) == 0 and p0 == p1 then
        return p0
    end
    return 0
end

local function update_hud()
    if get_setting("show_hud", 1) == 0 then
        hud_clear("ring_assist")
        return
    end
    local spd_idx = clamp(floor(get_setting("ring_speed", 0) + 0.5), 0, 3)
    local auto_idx = clamp(floor(get_setting("auto_ring", 0) + 0.5), 0, 2)

    local parts = {}
    if spd_idx > 0 then parts[#parts + 1] = "Spd " .. SPEED_LABELS[spd_idx] end
    if auto_idx > 0 then parts[#parts + 1] = AUTO_LABELS[auto_idx] end

    local summary = (#parts > 0) and table.concat(parts, " | ") or "Default (100%)"
    hud_set("ring_assist", "RING ASSIST (ACH PAUSED)", summary, "#E8B858")
end

-- Patch needle speed once per newly spawned Judgment Ring.
-- Note: CRing pre-allocates its arc vertex buffer for the original sector width on creation,
-- so post-allocation hit_width enlargement is intentionally NOT performed here (would overflow
-- the heap vertex buffer).
local function patch_new_ring(p, base)
    local spd_idx = clamp(floor(get_setting("ring_speed", 0) + 0.5), 0, 3)
    local speed_factor = SPEED_FACTORS[spd_idx] or 1.0

    -- Needle speed scaling: CRing stores seconds-per-360-deg revolution (e.g. 1.6s = 225 deg/s).
    -- Dividing by speed_factor slows the needle smoothly while keeping 60 FPS & audio untouched.
    if speed_factor < 0.999 then
        local rev = read_f32(base + p.rev_cur_off)
        if rev > 0.15 and rev < 12.0 then
            local new_rev = rev / speed_factor
            write_f32(base + p.rev_base_off, new_rev)
            write_f32(base + p.rev_cur_off, new_rev)
        end
    end
end

-- Auto-Ring: fire a clean 2-frame Confirm press when the spinning needle enters each target window.
local function tick_auto_ring(p, base, state)
    local auto_mode = clamp(floor(get_setting("auto_ring", 0) + 0.5), 0, 2)
    if auto_mode == 0 then return end
    if state ~= 4 then
        press_hold = 0
        prev_needle_deg = nil
        return
    end

    if press_hold > 0 then
        pad_press("CROSS")
        press_hold = press_hold - 1
        return
    end
    if press_cooldown > 0 then
        press_cooldown = press_cooldown - 1
        return
    end

    local raw_angle = read_f32(base + p.needle_off)
    if raw_angle ~= raw_angle then return end -- NaN guard
    local deg = norm_deg(raw_angle)

    -- Compute angular step for lookahead so fast needles never skip narrow Strike zones.
    local step = 3.8
    if prev_needle_deg ~= nil then
        local d = deg - prev_needle_deg
        if d > 0.1 and d < 30.0 then step = d end
    end
    prev_needle_deg = deg

    local count = read_u32(base + p.count_off)
    if count < 1 or count > 12 then return end

    for i = 0, count - 1 do
        if not ring_fired[i] then
            local s = base + p.sec_working + i * p.sec_stride
            local sflag = read_u16(s + 0x00)
            local st = read_s16(s + 0x04)
            local hw = read_s16(s + 0x06)
            local sw = read_s16(s + 0x08)
            -- Skip only already-missed (10) or invalid sectors
            if sflag ~= 10 and st >= 0 and st < 360 and hw > 0 then
                if auto_mode == 2 and sw > 0 then
                    -- Always Strike: trailing edge of the Hit arc [st + hw - sw, st + hw]
                    local zone_lo = st + hw - sw
                    local zone_hi = st + hw
                    local margin = min(1.5, sw * 0.2)
                    local fire_lo = zone_lo + margin
                    local fire_hi = zone_hi - 0.5
                    if fire_lo > fire_hi then fire_lo = zone_lo end
                    if deg >= fire_lo and deg <= fire_hi + step * 0.35 then
                        pad_press("CROSS")
                        press_hold = 1
                        ring_fired[i] = true
                        press_cooldown = 3
                        return
                    end
                else
                    -- Always Hit: aim cleanly in the Hit area (before Strike zone if wide enough)
                    local zone_lo = st
                    local zone_hi = st + hw
                    local safe_hi = (sw > 0 and hw > sw + 8) and (zone_hi - sw - 2) or (zone_hi - 1)
                    local fire_lo = zone_lo + min(4.0, (safe_hi - zone_lo) * 0.25)
                    if deg >= fire_lo and deg <= safe_hi then
                        pad_press("CROSS")
                        press_hold = 1
                        ring_fired[i] = true
                        press_cooldown = 3
                        return
                    end
                end
                break -- Only evaluate the next unresolved sector in order
            end
        end
    end
end

function on_boot()
    active_profile = detect_profile()
    update_hud()
end

function on_setting_changed(key, val)
    update_hud()
end

function on_frame()
    if active_profile == nil then
        active_profile = detect_profile()
        if active_profile == nil then return end
    end

    if active_profile.is_sh1 then
        tick_sh1(active_profile)
        return
    end

    local base = get_active_ring_ptr(active_profile)
    if base == 0 then
        if ring_was_active then
            ring_was_active = false
            ring_patched = false
            ring_last_state = -1
            ring_fired = {}
            press_cooldown = 0
            prev_needle_deg = nil
        end
        return
    end

    local state = read_u8(base + active_profile.state_off)

    -- Detect a fresh ring (either idle->active transition, or state cycling back to intro=3)
    if (not ring_was_active) or (state == 3 and ring_last_state ~= 3 and ring_last_state ~= -1) then
        ring_was_active = true
        ring_patched = false
        ring_fired = {}
        press_cooldown = 0
        prev_needle_deg = nil
    end

    if not ring_patched and (state == 3 or state == 4) then
        patch_new_ring(active_profile, base)
        ring_patched = true
    end

    tick_auto_ring(active_profile, base, state)
    ring_last_state = state
end
