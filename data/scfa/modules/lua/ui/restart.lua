-- Added in our engine implementation (issue #729): options that take effect only at a start (Graphics API, the
-- graphics card, the second monitor) restart the game for the player instead of only quitting it: the engine starts
-- it again with the same command line, on the files it runs on (FafOnline_RestartGame). Not in a match, whose game it
-- would end, nor in a game FAF's client started (/gpgnet), whose link to the client a new start wouldn't have.

local langMod
local function Lang()
    if langMod == nil then
        local ok, m = pcall(import, '/scfa/modules/lua/ui/launcher/lang.lua')
        langMod = ok and type(m) == 'table' and type(m.T) == 'function' and m or false
    end
    return langMod or nil
end
local function T(text, ...)
    local m = Lang()
    if m then return m.T(text, unpack(arg)) end
    return arg.n > 0 and string.format(text, unpack(arg)) or text
end

--- Whether the game can start again by itself here.
function Offered()
    local restart = rawget(_G, 'FafOnline_RestartGame')
    if not restart or HasCommandLineArg('/gpgnet') then
        return false
    end
    if import('/scfa/modules/lua/ui/language.lua').InMatch() then
        return false
    end
    local ok = restart(true)
    return ok and true or false
end

--- The tabs (`options` of options.lua) as an options screen lists them. A match can neither take up an option marked
--- `restart` nor restart, so there they are left out, in a copy: FAF's logic keeps reading and saving all of them.
function Listed(data)
    if not import('/scfa/modules/lua/ui/language.lua').InMatch() then
        return data
    end
    local listed = {}
    for key, tab in data do
        local copy = {}
        for name, value in tab do
            copy[name] = value
        end
        copy.items = {}
        -- A header waits for the first option under it that stays.
        local header = nil
        for _, item in ipairs(tab.items) do
            if item.type == 'header' then
                header = item
            elseif not item.restart then
                if header then
                    table.insert(copy.items, header)
                    header = nil
                end
                table.insert(copy.items, item)
            end
        end
        listed[key] = copy
    end
    return listed
end

--- The restart button: proceed (the options screen's) saves the options and asks the game to quit; the new start comes
--- after, so it reads them. If it can't start, the game only quits, as the button used to.
function Restart(proceed)
    proceed()
    local ok, why = FafOnline_RestartGame()
    if not ok then
        WARN('Options: the game could not start again by itself: ' .. tostring(why))
    end
end

--- What an options screen's restart dialog offers: the first button's label and its callback. The label has to fit FAF's
--- dialog button, which doesn't grow with it.
function Button(proceed)
    if Offered() then
        return T('Restart now'), function()
            Restart(proceed)
        end
    end
    return T('Quit now'), proceed
end
