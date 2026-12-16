-- ============================================================================
-- Nocturne Durability Mod v1.2.2: Koudelka (PS1) weapon durability
-- Co-op Safe (client-side, read-only HUD and callouts)
--   - Live durability for whichever weapon is highlighted in Equip,
--     Items -> Weapon and Battle -> Action -> Weapon.
--   - Equipped weapon gauges for Koudelka, Edward and James: always shown
--     while the main menu is open; outside it they fade in for a few seconds
--     when a value changes (or stay up, as set), with low durability toasts.
--   - Panels use the game's own menu look: parchment with a dark frame.
-- ============================================================================

local HERO_NAMES = { [0] = "Koudelka", [1] = "Edward", [2] = "James" }

-- The game's menu colours, sampled from its item menu at 960x720.
local FRAME = "#463C40"
local PARCHMENT = "#D49C68"
local INK = "#3A2414"
local INK_SOFT = "#5C3A20"
local BAR_BG = "#6A4428"

-- 0x800B6DF0 is 4 for the field and its menus, 5 for battle. The main menu's top level also has the menu state
-- byte at 0x800AE630 on 1 and the screen word at 0x800AC720 on 9 (2 walking, 3 under the save point banner).
local OVL_FIELD = 4

local FPS = 60
local FADE_IN = 0.25
local FADE_OUT = 0.5

local hud_visible = true
local warned_slot = { [0] = false, [1] = false, [2] = false }
local cached_menu_frame = -100
local cached_menu_cur = -1
local cached_menu_max = 0
local cached_menu_name = ""
local last_seen = {}        -- slot -> "cur/max" seen last frame
local changed_at = nil      -- clock() of the last durability change

local function durability_color(ratio)
    if ratio <= 0.20 then return "#E03C48" end
    if ratio <= 0.45 then return "#E8A030" end
    return "#58C080"
end

local function reset()
    hud_visible = true
    warned_slot = { [0] = false, [1] = false, [2] = false }
    cached_menu_frame = -100
    cached_menu_cur = -1
    cached_menu_max = 0
    cached_menu_name = ""
    last_seen = {}
    changed_at = nil
end

-- A panel in the menu style: a dark frame with parchment inside.
local function panel(x, y, w, h, a)
    draw_rect(x, y, w, h, FRAME, floor(240 * a))
    draw_rect(x + 3, y + 3, w - 6, h - 6, PARCHMENT, floor(250 * a))
end

-- The fade clock in seconds. Real time where the engine has seconds(), so Fast Forward doesn't shorten the hold
-- (3x Turbo made 3 seconds last one, issue #20); game frames on an older engine.
local function clock()
    if seconds then return seconds() end
    return frame() / FPS
end

-- Opacity of the equipped gauges outside the menu: fade in, hold, fade out after a change. `now` is clock().
local function change_alpha(now)
    if not changed_at then return 0 end
    if now < changed_at then changed_at = nil return 0 end   -- the clock went back (a state load, on frames)
    local t = now - changed_at
    local hold = clamp(get_setting("change_seconds", 3), 1, 10)
    if t < FADE_IN then return t / FADE_IN end
    if t < hold then return 1 end
    if t < hold + FADE_OUT then return 1 - (t - hold) / FADE_OUT end
    changed_at = nil
    return 0
end

function on_boot()
    reset()
end

function on_game_ready()
    log("Nocturne Durability Mod v1.2.2 ready (Co-op Safe)")
end

function on_battle_start()
    warned_slot = { [0] = false, [1] = false, [2] = false }
end

function on_hotkey(key)
    local tk = get_setting_str("toggle_key", "8")
    if key == tk then
        hud_visible = not hud_visible
        toast("Nocturne Durability Mod: " .. (hud_visible and "ON" or "OFF"))
    end
end

function on_frame()
    if not hud_visible or not is_in_game() then return end
    local f = frame()
    local ovl = floor(read_u32(0x000B6DF0))
    local in_menu = (ovl == OVL_FIELD) and read_u8(0x000AE630) == 1 and floor(read_u32(0x000AC720)) == 9

    local drew_menu_card = false
    if get_setting("show_menu_durability", 1) ~= 0 then
        if f < cached_menu_frame or (f - cached_menu_frame) >= 4 then
            cached_menu_frame = f
            cached_menu_cur = floor(get_selected_weapon_durability())
            cached_menu_max = floor(get_selected_weapon_max_durability())
            if cached_menu_cur >= 0 and cached_menu_max > 0 then
                cached_menu_name = get_selected_weapon_name() or ""
            else
                cached_menu_name = ""
            end
        end
        local cur = cached_menu_cur
        local maxd = cached_menu_max
        if cur >= 0 and maxd > 0 then
            local wname = cached_menu_name
            if not wname or wname == "" then wname = "Selected Weapon" end
            local ratio = clamp(cur / max(1, maxd), 0.0, 1.0)
            local pct = floor(ratio * 100.0 + 0.5)
            local panel_w = 248
            local panel_h = 66
            local px = 960 - panel_w - 18
            local py = (ovl == 5) and 88 or (720 - panel_h - 18)

            panel(px, py, panel_w, panel_h, 1)
            draw_text(px + 12, py + 8, "WEAPON DURABILITY", 10, INK_SOFT)
            draw_text(px + 12, py + 23, wname, 12, INK)
            draw_text(px + panel_w - 46, py + 23, string.format("%d%%", pct), 11, INK)
            draw_bar(px + 12, py + 42, panel_w - 24, 15, ratio, durability_color(ratio), BAR_BG,
                     string.format("%d / %d", cur, maxd))
            drew_menu_card = true
        end
    end

    if get_setting("show_equipped_hud", 1) == 0 then return end

    local warn_pct = floor(get_setting("low_durability_warn", 25))
    local items = {}
    local changed = false
    for slot = 0, 2 do
        -- -1 when the character has no weapon on. get_hero_joined misses Edward and James here.
        local cur = floor(get_hero_weapon_durability(slot))
        local maxd = floor(get_hero_weapon_max_durability(slot))
        local key = (cur >= 0 and maxd > 0) and (cur .. "/" .. maxd) or "-"
        if last_seen[slot] ~= nil and last_seen[slot] ~= key then changed = true end
        last_seen[slot] = key
        if cur >= 0 and maxd > 0 then
            local ratio = clamp(cur / max(1, maxd), 0.0, 1.0)
            local name = HERO_NAMES[slot] or get_hero_name(slot)
            items[#items + 1] = { name = name, cur = cur, maxd = maxd, ratio = ratio }
            if (ratio * 100.0) <= warn_pct then
                if not warned_slot[slot] then
                    warned_slot[slot] = true
                    toast(string.format("LOW WEAPON DURABILITY: %s (%d/%d)!", name, cur, maxd))
                end
            else
                warned_slot[slot] = false
            end
        end
    end
    local now = clock()
    if changed then
        -- Already up: keep it up from here without fading in again.
        local a = change_alpha(now)
        if a > 0 then changed_at = now - FADE_IN else changed_at = now end
    end

    if #items == 0 then return end
    -- The Battle Weapon card sits where this panel would go.
    if drew_menu_card and ovl == 5 then return end

    local a = 1
    if not in_menu and get_setting("equipped_on_change", 1) ~= 0 then a = change_alpha(now) end
    if a <= 0 then return end

    local panel_w = 220
    local panel_h = 30 + (#items * 22)
    local px = 960 - panel_w - 18
    -- In the main menu it sits under the command list; elsewhere at the top right.
    local py = in_menu and 440 or 88
    panel(px, py, panel_w, panel_h, a)
    draw_text(px + 12, py + 8, "EQUIPPED DURABILITY", 10, INK_SOFT, floor(255 * a))
    local y = py + 26
    for _, it in ipairs(items) do
        draw_text(px + 12, y, it.name, 11, INK, floor(255 * a))
        draw_bar(px + 86, y, 122, 14, it.ratio, durability_color(it.ratio), BAR_BG,
                 string.format("%d/%d", it.cur, it.maxd), floor(235 * a))
        y = y + 22
    end
end
