-- Koudelka QoL HUD (Opt-In [BETA], coop_safe = true, achievement-safe)
-- Shows a small room indicator. The save room hint moved into the engine as the Save Point Hint setting
-- (host/kdl_save_hint.hpp), which reads the game's real save point flag instead of a room list.

function on_boot()
    nocturne.log("Koudelka QoL HUD v1.1.0 loaded (coop_safe, achievement-safe)")
end

function on_frame()
    local room = nocturne.read_u16(0x0007C1DC)
    local in_battle = (nocturne.read_u8(0x000B4D5C) ~= 0)
    if in_battle or room == 0 or not nocturne.get_setting("show_room_id", false) then
        nocturne.clear_hud("kdl_qol_room")
        return
    end
    nocturne.set_hud("kdl_qol_room", 16, 68, string.format("Room 0x%04X", room), 0xC8D0E0CC)
end
