-- Engine hook (data/scfa, appended to FAF's /lua/ui/game/multifunction.lua): the multifunction panel's dropouts, the
-- overlay filters' list right of the panel, the map's options and the team colours in the middle, are what the player
-- opened, which no piece of the touch scheme Griff's may cover (issue #480, /scfa/modules/lua/ui/griff/opened.lua).
-- Each comes from one background, whose box holds its rows.
do
    local fafCreateDropoutBG = CreateDropoutBG
    function CreateDropoutBG(createConnector)
        local background = fafCreateDropoutBG(createConnector)
        if background and ((rawget(_G, 'Touch_Screen') and Touch_Screen()) or (rawget(_G, 'Griff_Wanted') and Griff_Wanted())) then
            import('/scfa/modules/lua/ui/griff/opened.lua').Add(background)
        end
        return background
    end
end

-- The weather and the time of day: a button behind the pings with the updated visuals on
-- (/scfa/modules/lua/ui/game/skyglass.lua).
do
    local function Sky(what, ...)
        local ok, why = pcall(function()
            return import('/scfa/modules/lua/ui/game/skyglass.lua')[what](unpack(arg))
        end)
        if not ok then
            WARN('MAP BUTTONS: the weather button failed: ' .. tostring(why))
        end
    end

    local fafCreate = Create
    function Create(parent)
        Sky('Reset')
        return fafCreate(parent)
    end

    local fafSetLayout = SetLayout
    function SetLayout(layout)
        fafSetLayout(layout)
        Sky('Attach', controls)
    end
end
