
-- The single-player campaign (issue #573) on FAF's game data. GetCampaignMods adds the 2007 "Campaign Branch" mod
-- (mods/CampaignBranch in the retail mods.scd) to every campaign game. Its all_units.bp holds 410 whole unit blueprints
-- of the 2007 game, which replace FAF's units there, while FAF's unit scripts expect FAF's own blueprints: a commander's
-- AutoOverCharge weapon is missing, and every build it finishes stops with "attempt to call method
-- 'SetAutoOvercharge'". FAF plays its campaign (co-op) on its own units, so on FAF's game data (/lua/version.lua is
-- FAF's) a campaign game gets the game mods without that branch. Retail game data keeps it.
do
    local scfaGetCampaignMods = GetCampaignMods

    function GetCampaignMods(scenario)
        if scenario and scenario.type == 'campaign' and DiskGetFileInfo('/lua/version.lua') then
            return GetGameMods()
        end
        return scfaGetCampaignMods(scenario)
    end
end

-- FAF's SetSelectedMods writes a line about each mod and stops with an error at one that isn't on this computer. A player
-- in a LAN lobby can lack a sim mod of the game until the host's computer has given it (docs/playing/LAN_FILES.md); FAF's
-- lobby selects the game's mods at once, and again when they are here.
do
    local setSelectedMods = SetSelectedMods

    function SetSelectedMods(selectedMods)
        if selectedMods then
            local all, here = AllMods(), {}
            for uid, on in selectedMods do
                if all[uid] then
                    here[uid] = on
                end
            end
            selectedMods = here
        end
        return setSelectedMods(selectedMods)
    end
end
