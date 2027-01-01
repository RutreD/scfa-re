-- scfa-re: whatever has a default key works on a small keyboard, too.
--
-- The measure is the keyboard of 60 % (61 keys), the smallest that is common: it ends with the digits, the letters and the
-- punctuation, without function row, arrows, Home block and number pad. Every larger keyboard and every laptop has its keys
-- as well, so one place there is good for all of them.
--
-- Each key of the other blocks has such a place, the table Places below. An action whose keys are all on those blocks gets
-- the place as a second key. That is worked out each time the keys are read (/scfa/lua/keymap/keymapper.lua) and stored
-- nowhere: so it holds for a player's own keys as for FAF's presets, and goes when the player changes the action's key.
--
-- LAW, held by tests/lua/LuaSmallKeyboardTests.cpp, which goes through every key with every modifier: each key of FAF's
-- keyNames.lua is in exactly one of the three tables here; a place is always a key of Present; no two keys share a place;
-- and no place takes a key that one of FAF's maps uses.
-- Why, and how to change it: https://github.com/Draiget/scfa-re/blob/master/docs/playing/KEYBOARD.md

--- The keys that every keyboard has, by FAF's names (/lua/keymap/keyNames.lua). A default here needs nothing more.
Present = {
    Backspace = true, Tab = true, Enter = true, Esc = true, Space = true,
    Minus = true, Equals = true, LeftBracket = true, RightBracket = true, Backslash = true,
    Semicolon = true, Quote = true, Comma = true, Period = true, Slash = true,
}
for _, name in { '0', '1', '2', '3', '4', '5', '6', '7', '8', '9', 'A', 'B', 'C', 'D', 'E', 'F', 'G', 'H', 'I', 'J', 'K',
    'L', 'M', 'N', 'O', 'P', 'Q', 'R', 'S', 'T', 'U', 'V', 'W', 'X', 'Y', 'Z' } do
    Present[name] = true
end

--- The keys of the other blocks: key to its place. Modifiers of a default come on top: Shift-F9 goes to Shift-Alt-9.
Places = {
    -- The function row, by the rule that small keyboards teach with Fn: Alt and the key below it.
    F1 = 'Alt-1', F2 = 'Alt-2', F3 = 'Alt-3', F4 = 'Alt-4', F5 = 'Alt-5', F6 = 'Alt-6', F7 = 'Alt-7', F8 = 'Alt-8',
    F9 = 'Alt-9', F10 = 'Alt-0', F11 = 'Alt-Minus', F12 = 'Alt-Equals',

    -- The number pad. Game speed: three keys side by side for slower, faster and normal.
    NumMinus = 'Minus', NumPlus = 'Equals', NumStar = 'Backspace', NumSlash = 'Slash', NumPeriod = 'Semicolon',
    Num0 = 'Ctrl-Shift-Alt-0', Num1 = 'Ctrl-Shift-Alt-1', Num2 = 'Ctrl-Shift-Alt-2', Num3 = 'Ctrl-Shift-Alt-3',
    Num4 = 'Ctrl-Shift-Alt-4', Num5 = 'Ctrl-Shift-Alt-5', Num6 = 'Ctrl-Shift-Alt-6', Num7 = 'Ctrl-Shift-Alt-7',
    Num8 = 'Ctrl-Shift-Alt-8', Num9 = 'Ctrl-Shift-Alt-9',

    -- The block above the arrows, the arrows, and what stands alone.
    PageUp = 'Ctrl-LeftBracket', PageDown = 'Ctrl-RightBracket', Home = 'Alt-RightBracket', End = 'Alt-LeftBracket',
    Insert = 'Alt-Backslash', Delete = 'Ctrl-Backspace',
    LeftArrow = 'Ctrl-Minus', RightArrow = 'Ctrl-Equals', UpArrow = 'Ctrl-Quote', DownArrow = 'Ctrl-Semicolon',
    Pause = 'Alt-P',
    Tilde = 'Backslash', -- a keyboard of 60 % has Esc there
}

--- Names that are no key for a default: modifiers, locks, the mouse, media keys, and what common keyboards do not have.
Never = {}
for _, name in { 'LeftMouse', 'RightMouse', 'MiddleMouse', 'XButton1', 'XButton2', 'MWheelUp', 'MWheelDown',
    'Shift', 'Ctrl', 'Alt', 'LeftShift', 'RightShift', 'LeftCtrl', 'RightCtrl', 'LeftAlt', 'RightAlt', 'LeftWindows',
    'RightWindows', 'Applications', 'CapsLock', 'NumLock', 'ScrollLock', 'PrintScreen', 'Print', 'Separator', 'Backtick',
    'Chevron', 'F13', 'F14', 'F15', 'F16', 'F17', 'F18', 'F19', 'F20', 'F21', 'F22', 'F23', 'F24',
    'ImeHangulMode', 'ImeJunjaMode', 'ImeFinalMode', 'ImeKanjiMode', 'ImeConvert', 'ImeNonConvert', 'ImeAccept',
    'ImeModeChange', 'ImeProcess', 'BrowserBack', 'BrowserForward', 'BrowserRefresh', 'BrowserStop', 'BrowserSearch',
    'BrowserFavorites', 'BrowserHome', 'VolumeMute', 'VolumeDown', 'VolumeUp', 'MediaNextTrack', 'MediaPrevTrack',
    'MediaStop', 'MediaPlayPause', 'LaunchMail', 'LaunchMediaSelect', 'Cancel', 'Clear', 'Select', 'Execute', 'Help',
    'Sleep', 'UnicodePacket', 'Attn', 'CrSel', 'ExSel', 'EraseEOF', 'Play', 'Zoom', 'PA1', 'OemClear' } do
    Never[name] = true
end

local kModifiers = { 'Ctrl', 'Shift', 'Alt' }

-- The engine reads a key's name in any case (IN_ParseKeyModifiers), so "alt-f5" and "Alt-F5" are one key.
local kNames = {}
for _, one in { Present, Places, Never } do
    for name in one do
        kNames[string.lower(name)] = name
    end
end

--- `key` in two parts: the modifiers it is given with, as a set, and its name. "Ctrl-Alt-F1": { Ctrl, Alt }, "F1".
local function Split(key)
    local lower, with = string.lower(key), {}
    for _, modifier in ipairs(kModifiers) do
        with[modifier] = string.find(lower, string.lower(modifier) .. '-', 1, true) ~= nil
    end
    local name = string.gsub(key, '^.*%-', '')
    return with, kNames[string.lower(name)] or name
end

--- `key` in one spelling, so that "Alt-Shift-A" and "shift-alt-a" are the same text.
function Normal(key)
    local with, name = Split(key)
    local text = ''
    for _, modifier in ipairs(kModifiers) do
        if with[modifier] then
            text = text .. modifier .. '-'
        end
    end
    return text .. name
end

--- Whether every keyboard has `key`, given with its modifiers.
function IsPresent(key)
    local _, name = Split(key)
    return Present[name] == true
end

--- Where `key` goes on a small keyboard: itself when it is there, `nil` when it has no place.
function PlaceOf(key)
    local with, name = Split(key)
    if Present[name] then
        return Normal(key)
    end
    local place = Places[name]
    if not place then
        return nil
    end
    for _, modifier in ipairs(kModifiers) do
        if with[modifier] then
            place = modifier .. '-' .. place
        end
    end
    return Normal(place)
end

--- The second keys for `map` (key to action): each place with the key of `map` that it stands for. An action gets one when
--- none of its keys is on a small keyboard. What `map` or `taken` has (a set of keys) stays as it is. The second table has
--- the actions that got none, with their keys.
function SecondKeys(map, taken)
    local used, keys, reachable = {}, {}, {}
    for key in taken or {} do
        used[Normal(key)] = true
    end
    for key, action in map do
        used[Normal(key)] = true
        if IsPresent(key) then
            reachable[action] = true
        else
            keys[action] = keys[action] or {}
            table.insert(keys[action], key)
        end
    end
    local order = {}
    for action in keys do
        if not reachable[action] then
            table.insert(order, action)
        end
    end
    table.sort(order) -- the same each time, whatever order the tables have
    local second, without = {}, {}
    for _, action in ipairs(order) do
        table.sort(keys[action])
        for _, key in ipairs(keys[action]) do
            local place = PlaceOf(key)
            if place and not used[place] then
                used[place] = true
                second[place] = key
                keys[action] = nil
                break
            end
        end
        if keys[action] then
            without[action] = table.concat(keys[action], ', ')
        end
    end
    return second, without
end

--- Whether of two keys set for one action a player is shown `key` first: what every keyboard has goes first, then the
--- shorter name, then the alphabet, so that it is the same each time.
function IsBetter(key, other)
    local here, there = IsPresent(key), IsPresent(other)
    if here ~= there then
        return here
    end
    if string.len(key) ~= string.len(other) then
        return string.len(key) < string.len(other)
    end
    return key < other
end
