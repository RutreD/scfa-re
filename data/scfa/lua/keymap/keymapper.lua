-- Engine hook (data/scfa, mounted at /scfa): appended to FAF's /lua/keymap/keymapper.lua.
--
-- An action whose keys are all missing on a small keyboard has a second key that every keyboard has
-- (/scfa/modules/lua/ui/game/smallkeyboard.lua). Second keys are worked out here whenever the keys are read, and are
-- never stored: GetCurrentKeyMap gives what is stored, for a preset as for a player's own keys, and everything that
-- writes the profile goes on using that.

do
    local Small = import('/scfa/modules/lua/ui/game/smallkeyboard.lua')
    local FafKeyMappings, FafCurrentKeyBinding = GetKeyMappings, GetCurrentKeyBinding
    local FafSetUserKeyMapping, FafClearUserKeyMapping = SetUserKeyMapping, ClearUserKeyMapping
    local isSetting = false

    --- Each second key with the stored key that it stands for, and the actions that a small keyboard cannot reach.
    function GetSecondKeys()
        local map, debug, actions = GetCurrentKeyMap(), GetUserDebugKeyMap(), GetKeyActions()
        local keys, taken = {}, {}
        for key, action in map do
            -- A hotbuild key takes Shift and Alt for itself (GenerateHotbuildModifiers).
            local info = actions[action]
            local category = type(info) == 'table' and info.category
            if type(category) == 'string' and string.find(category, '^hotbuilding') then
                taken['Shift-' .. key] = true
                taken['Alt-' .. key] = true
            end
            if debug[key] then
                taken[key] = true -- for developers and cheats: they need no place, and lose none
            else
                keys[key] = action
            end
        end
        return Small.SecondKeys(keys, taken)
    end

    --- FAF's: key to what it does, for the game's input. With the second keys, which give way to what a mod has put here.
    function GetKeyMappings(...)
        local mappings = FafKeyMappings(unpack(arg))
        local used = {}
        for key in mappings do
            used[Small.Normal(key)] = true
        end
        local second, without = GetSecondKeys()
        for place, key in second do
            if not used[place] then
                mappings[place] = mappings[key]
            end
        end
        for action, keys in without do
            LOG('Keys: "' .. action .. '" is only on ' .. keys .. ', which small keyboards do not have')
        end
        return mappings
    end

    --- Action to all keys that it answers to: the stored ones, the best first, then its second key.
    function GetKeysByAction()
        local map, keys = GetCurrentKeyMap(), {}
        for key, action in map do
            keys[action] = keys[action] or {}
            table.insert(keys[action], key)
        end
        for _, list in keys do
            table.sort(list, Small.IsBetter)
        end
        local second = GetSecondKeys()
        for place, key in second do
            table.insert(keys[map[key]], place)
        end
        return keys
    end

    --- FAF's: action to key, for what is shown to the player. Always a stored key: a second key in the place of the one
    --- that the player has just set looks as if the game had changed it.
    function GetKeyLookup()
        local lookup = {}
        for action, keys in GetKeysByAction() do
            lookup[action] = keys[1]
        end
        return lookup
    end

    --- FAF's: the key of `action`, or `false`. The same one that GetKeyLookup gives.
    function GetCurrentKeyBinding(action)
        local key = FafCurrentKeyBinding(action)
        return key and (GetKeyLookup()[action] or key)
    end

    --- `key` as it is stored, whatever the order and case of its modifiers; `nil` when it is not.
    local function Spelled(key)
        for stored in GetCurrentKeyMap() do
            if Small.Normal(stored) == Small.Normal(key) then
                return stored
            end
        end
    end

    --- The stored key behind `key`, which the player may know only as a second key.
    local function Stored(key)
        return GetSecondKeys()[Small.Normal(key)] or Spelled(key) or key
    end

    --- After `key` was taken away from `action`: another key stored for the same action would bring it back.
    local function KeepFree(key, action)
        local source = GetSecondKeys()[Small.Normal(key)]
        if source and GetCurrentKeyMap()[source] == action then
            FafClearUserKeyMapping(source)
        end
    end

    --- FAF's: takes `key` away from its action. A second key goes with the key that it stands for.
    function ClearUserKeyMapping(key)
        if not key then
            return
        end
        if isSetting then
            FafClearUserKeyMapping(Spelled(key) or key)
            return
        end
        local stored = Stored(key)
        local action = GetCurrentKeyMap()[stored]
        FafClearUserKeyMapping(stored)
        KeepFree(key, action)
    end

    --- FAF's: `key` in place of `oldKey` for `action`. It clears `key` first: as a second key of another action that one
    --- is free, and the other action keeps its own.
    function SetUserKeyMapping(key, oldKey, action)
        local old = oldKey and Stored(oldKey)
        isSetting = true
        local ok, problem = pcall(FafSetUserKeyMapping, key, old, action)
        isSetting = false
        if not ok then
            error(problem, 0)
        end
        if oldKey and key and action then
            KeepFree(oldKey, action)
        end
    end
end
