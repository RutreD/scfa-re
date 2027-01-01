-- Added in our engine implementation: inviting a Steam friend to the lobby or the room the player is in
-- (docs/network/LAUNCHER_NATIVE_NETWORK.md, "Steam invites"). The engine knows which one that is, and its password.

local Lang = import('/scfa/modules/lua/ui/launcher/lang.lua')
local Theme = import('/scfa/modules/lua/ui/launcher/theme.lua')
local Widgets = import('/scfa/modules/lua/ui/launcher/widgets.lua')
local T = Lang.T
local C = Theme.Colors

--- Whether the player's Steam friends can be invited now (the engine looks once a second).
function Can()
    return rawget(_G, 'FafOnline_CanSteamInvite') and FafOnline_CanSteamInvite() or false
end

--- The friends who are online, in a menu at `anchor`; a click invites one. `say(text, colour)` gets each line about it,
--- `nobody(text)` why there is no menu. `friendsOnly()`: whether only the host's FAF friends get into this game.
--- `opts`: where the list stands and how wide it is, for Widgets.Dropdown.
function Open(anchor, say, nobody, friendsOnly, opts)
    local friends = Can() and FafOnline_SteamFriends() or {}
    if table.getn(friends) == 0 then
        nobody(T('None of your Steam friends are online.'))
        return nil
    end
    local items = {}
    for _, person in friends do
        table.insert(items, { person.playing and T('%s  -  in the game', person.name) or person.name, person = person,
            color = person.playing and C.good or C.text })
    end
    return Widgets.Dropdown(anchor, items, function(item)
        local person = item.person
        local ok, why, withPassword, asksPassword = FafOnline_SteamInvite(person.id)
        if not ok then
            say(Lang.EngineSays(why), C.warn)
            return
        end
        say(withPassword and T('Invited %s over Steam. The invite brings the password along.', person.name) or
            asksPassword and T('Invited %s over Steam. The game will ask them for the password.', person.name) or
            T('Invited %s over Steam.', person.name))
        -- Steam says only that a friend plays Forged Alliance, and the original game is that too.
        say(T('%s needs scfa-re running to accept it: the original game ignores the invite.', person.name))
        if friendsOnly and friendsOnly() then
            say(T("This game is for the host's FAF friends: FAF lets %s in only as one of them.", person.name))
        end
    end, opts or { width = 280, maxRows = 16 })
end
