-- ============================================================================
-- Nocturne Mastery Gauges: Koudelka (PS1) spell and weapon skill levels
-- Co-op Safe (client-side, read-only HUD)
--   - Main menu: each character's equipped weapon skill and up to five of the
--     spells they use most, with the level and progress to the next one.
--   - Elsewhere: a gauge fades in for a few seconds when a skill gains
--     experience, then fades out.
--   - Same parchment look as the durability gauges in this mod.
-- ============================================================================

local HERO_NAMES = { [0] = "Koudelka", [1] = "Edward", [2] = "James" }

-- Spell experience is a u16 array at actor +0x578, in this order (Status -> Magic pages).
local SPELLS = { "Heal", "Fortify STR", "Fortify VIT", "Fortify DEX", "Fortify AGL", "Fortify INT",
                 "Fortify PIE", "Fortify MND", "Fortify LUC", "Revive", "Flare", "Geyser", "Tornado",
                 "Megalith", "Reflect" }
local WEAPON_CLASSES = 10     -- u16 array at actor +0x560, the icons on Status -> Weapon
local EXP_PER_LEVEL = 1024    -- the game shows level exp / 1024 + 1 and exp % 1024 (checked up to level 64)

-- Experience one use adds, so a gauge can say how many more uses reach the next level (issue #20 asked for uses, not
-- points). Weapon attacks: 40, measured 2026-12-15 (four bare-handed hits in the first battle, 0 -> 160). Spells: the
-- values players quote from the strategy guide, not measured yet; a gain seen in play replaces them (seen_gain).
local WEAPON_GAIN = 40
local SPELL_GAIN = { 30, 80, 80, 80, 80, 80, 80, 80, 80, 90, 40, 40, 40, 40, 180 }   -- same order as SPELLS
local seen_gain = {}    -- "w:class" or "s:index" -> the last single gain seen

local FRAME = "#463C40"
local PARCHMENT = "#D49C68"
local INK = "#3A2414"
local INK_SOFT = "#5C3A20"
local BAR_BG = "#6A4428"
local BAR_SPELL = "#5878C0"
local BAR_WEAPON = "#B07838"

local FPS = 60
local FADE_IN = 0.25
local FADE_OUT = 0.5
local MAX_GAIN_ROWS = 3
local MAX_MENU_SPELLS = 5   -- per character, the most used ones, so the panel fits beside the menu

local visible = true
local last_poll = -100
local party = nil       -- [slot] = { name, weapon_name, weapon_class, weapons = {}, spells = {} }
local baseline = nil    -- "slot:kind:index" -> exp seen last poll
local actor_key = ""
local gains = {}        -- newest first: { slot, label, exp, weapon }
local gained_at = nil

local function phys(addr) return bit_and(floor(addr), 0x1FFFFF) end

local function in_ram(addr)
    local a = floor(addr)
    return a >= 0x80010000 and a < 0x801FF000
end

-- The party table: *(0x800AF470) + 0xB0 points at a table whose +4/+8/+0xC are the three actors.
local function actor(slot)
    local gm = read_u32(0x000AF470)
    if not in_ram(gm) then return nil end
    local tbl = read_u32(phys(gm) + 0xB0)
    if not in_ram(tbl) then return nil end
    local a = read_u32(phys(tbl) + 4 + slot * 4)
    if not in_ram(a) then return nil end
    local p = phys(a)
    local name = HERO_NAMES[slot]
    if string.sub(read_str(p + 0x146, 16), 1, #name) ~= name then return nil end
    -- 0xEEEE ends the weapon list and 0xFFFF the spell list.
    if read_u16(p + 0x576) ~= 0xEEEE or read_u16(p + 0x596) ~= 0xFFFF then return nil end
    return p
end

-- The equipped weapon is the bag record whose +0x06 names the character (1 Koudelka, 2 Edward, 3 James).
-- Its +0x08 byte is 0x60 plus its skill class.
local function equipped_weapon(slot)
    local inv = read_u32(0x000B4DD0)
    if not in_ram(inv) then return nil, -1 end
    local base = phys(inv) + 0x238
    for i = 0, 63 do
        local w = base + i * 0x94
        if read_u16(w) == 3 and read_u8(w + 4) == 1 and read_u8(w + 6) == slot + 1 then
            local cls = read_u8(w + 8) - 0x60
            if cls < 0 or cls >= WEAPON_CLASSES then cls = -1 end
            local name = string.gsub(read_str(w + 0x0A, 24), "_", " ")
            return name, cls
        end
    end
    return nil, 0   -- bare hands
end

local function poll()
    local out = {}
    local key = ""
    for slot = 0, 2 do
        local p = actor(slot)
        key = key .. (p or 0) .. ","
        if p then
            local h = { name = HERO_NAMES[slot], weapons = {}, spells = {} }
            for i = 0, WEAPON_CLASSES - 1 do h.weapons[i] = read_u16(p + 0x560 + i * 2) end
            for i = 1, #SPELLS do h.spells[i] = read_u16(p + 0x578 + (i - 1) * 2) end
            h.weapon_name, h.weapon_class = equipped_weapon(slot)
            out[slot] = h
        end
    end
    return out, key
end

local function level_of(exp) return floor(exp / EXP_PER_LEVEL) + 1, exp % EXP_PER_LEVEL end

local function weapon_label(h, cls)
    if cls == h.weapon_class and h.weapon_name then return h.weapon_name end
    if cls == 0 then return "Bare Hands" end
    return "Weapon Skill"
end

local function panel(x, y, w, h, a)
    draw_rect(x, y, w, h, FRAME, floor(240 * a))
    draw_rect(x + 3, y + 3, w - 6, h - 6, PARCHMENT, floor(250 * a))
end

-- `key` is "w:class" or "s:index". The gain one use of that skill adds.
local function gain_of(key)
    local g = seen_gain[key]
    if g and g > 0 then return g end
    local kind, idx = string.match(key, "^(%a):(%d+)$")
    if kind == "w" then return WEAPON_GAIN end
    return SPELL_GAIN[tonumber(idx)] or 0
end

local function row(x, y, label, exp, key, color, a)
    local lv, cur = level_of(exp)
    draw_text(x, y, label, 10, INK, floor(255 * a))
    local text
    local g = gain_of(key)
    if get_setting("mastery_points", 0) ~= 0 or g <= 0 then
        text = string.format("LV %d   %d", lv, cur)
    else
        text = string.format("LV %d   %d more", lv, math.ceil((EXP_PER_LEVEL - cur) / g))
    end
    draw_bar(x + 104, y, 170, 13, cur / EXP_PER_LEVEL, color, BAR_BG, text, floor(235 * a))
end

-- The fade clock in seconds. Real time where the engine has seconds(), so Fast Forward doesn't shorten the hold
-- (3x Turbo made 3 seconds last one, issue #20); game frames on an older engine.
local function clock()
    if seconds then return seconds() end
    return frame() / FPS
end

-- `t_now` is clock().
local function gain_alpha(t_now)
    if not gained_at then return 0 end
    if t_now < gained_at then gained_at = nil return 0 end   -- the clock went back (a state load, on frames)
    local t = t_now - gained_at
    local hold = clamp(get_setting("change_seconds", 3), 1, 10)
    if t < FADE_IN then return t / FADE_IN end
    if t < hold then return 1 end
    if t < hold + FADE_OUT then return 1 - (t - hold) / FADE_OUT end
    gained_at = nil
    gains = {}
    return 0
end

local function note_gain(t_now, g)
    for i = #gains, 1, -1 do
        if gains[i].slot == g.slot and gains[i].label == g.label then table.remove(gains, i) end
    end
    table.insert(gains, 1, g)
    while #gains > MAX_GAIN_ROWS do table.remove(gains) end
    local a = gain_alpha(t_now)
    if a > 0 then gained_at = t_now - FADE_IN else gained_at = t_now end
end

local function track(t_now, now, key)
    if key ~= actor_key or baseline == nil then
        -- A load or a new party: start over without calling that a gain.
        actor_key = key
        baseline = {}
        gains = {}
        gained_at = nil
    end
    for slot, h in pairs(now) do
        for i = 0, WEAPON_CLASSES - 1 do
            local k = slot .. ":w:" .. i
            local old = baseline[k]
            if old and h.weapons[i] > old then
                if h.weapons[i] - old <= 200 then seen_gain["w:" .. i] = h.weapons[i] - old end
                note_gain(t_now, { slot = slot, label = weapon_label(h, i), exp = h.weapons[i], weapon = true, key = "w:" .. i })
            end
            baseline[k] = h.weapons[i]
        end
        for i = 1, #SPELLS do
            local k = slot .. ":s:" .. i
            local old = baseline[k]
            if old and h.spells[i] > old then
                if h.spells[i] - old <= 200 then seen_gain["s:" .. i] = h.spells[i] - old end
                note_gain(t_now, { slot = slot, label = SPELLS[i], exp = h.spells[i], weapon = false, key = "s:" .. i })
            end
            baseline[k] = h.spells[i]
        end
    end
end

-- The main menu's top level: the field overlay, the menu state byte at 1 and the screen word at 0x800AC720 on 9
-- (it reads 2 while walking, 3 under the save point banner, 7 on the map and 9 or more on menu screens).
local function in_main_menu()
    return floor(read_u32(0x000B6DF0)) == 4 and read_u8(0x000AE630) == 1 and floor(read_u32(0x000AC720)) == 9
end

-- The spells a character has used, most experience first, cut to MAX_MENU_SPELLS and put back in the game's order.
local function menu_spells(h)
    local used = {}
    for i = 1, #SPELLS do if h.spells[i] > 0 then used[#used + 1] = i end end
    table.sort(used, function(x, y)
        if h.spells[x] ~= h.spells[y] then return h.spells[x] > h.spells[y] end
        return x < y
    end)
    while #used > MAX_MENU_SPELLS do table.remove(used) end
    table.sort(used)
    return used
end

local function draw_menu(a)
    if not party then return end
    local rows = 0
    local lists = {}
    for slot = 0, 2 do
        local h = party[slot]
        if h then
            lists[slot] = menu_spells(h)
            rows = rows + 2 + #lists[slot]
        end
    end
    if rows == 0 then return end
    local w = 300
    local px = 366   -- clear of the card art on the left and the command list on the right
    local ph = 30 + rows * 18
    local py = math.max(250, 720 - ph - 18)
    panel(px, py, w, ph, a)
    draw_text(px + 12, py + 8, "MASTERY", 10, INK_SOFT, floor(255 * a))
    local y = py + 26
    for slot = 0, 2 do
        local h = party[slot]
        if h then
            draw_text(px + 12, y, h.name, 11, INK_SOFT, floor(255 * a))
            y = y + 18
            local cls = h.weapon_class
            if cls >= 0 then
                row(px + 20, y, h.weapon_name or "Bare Hands", h.weapons[cls], "w:" .. cls, BAR_WEAPON, a)
            else
                draw_text(px + 20, y, h.weapon_name or "-", 10, INK, floor(255 * a))
            end
            y = y + 18
            for _, i in ipairs(lists[slot]) do
                row(px + 20, y, SPELLS[i], h.spells[i], "s:" .. i, BAR_SPELL, a)
                y = y + 18
            end
        end
    end
end

local function draw_gains(a)
    if #gains == 0 then return end
    local w = 300
    local px = 18
    local py = 18
    panel(px, py, w, 30 + #gains * 18, a)
    draw_text(px + 12, py + 8, "MASTERY", 10, INK_SOFT, floor(255 * a))
    local y = py + 26
    for _, g in ipairs(gains) do
        local who = HERO_NAMES[g.slot] or ""
        row(px + 12, y, string.sub(who, 1, 1) .. "  " .. g.label, g.exp, g.key, g.weapon and BAR_WEAPON or BAR_SPELL, a)
        y = y + 18
    end
end

function on_boot()
    visible = true
    last_poll = -100
    party = nil
    baseline = nil
    actor_key = ""
    gains = {}
    gained_at = nil
end

function on_hotkey(key)
    if key == get_setting_str("toggle_key", "8") then visible = not visible end
end

function on_frame()
    if not visible or not is_in_game() then return end
    local f = frame()
    local t_now = clock()
    if f < last_poll or (f - last_poll) >= 4 then
        last_poll = f
        local now, key = poll()
        party = now
        if get_setting("show_mastery_gain", 1) ~= 0 then track(t_now, now, key) end
    end

    if in_main_menu() then
        if get_setting("show_mastery_menu", 1) ~= 0 then draw_menu(1) end
        return
    end
    local a = gain_alpha(t_now)
    if a > 0 then draw_gains(a) end
end
