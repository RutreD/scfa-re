-- faf_re_gameend: ends the match by itself, so a run can see that every player's game reports the end
-- (tools/scenarios/3p-gpgnet-native-mixed.yaml). After two minutes the commanders of all armies but the first die, and
-- with Victory demoralization the first army wins.

local ScenarioUtils = import('/lua/sim/ScenarioUtilities.lua')

local EndTick = 1200

function OnPopulate(scenario)
    ScenarioUtils.InitializeArmies()
end

function OnStart(self)
    ForkThread(function()
        WaitTicks(EndTick)
        for index, brain in ArmyBrains do
            if index > 1 and not ArmyIsCivilian(index) then
                for _, unit in brain:GetListOfUnits(categories.COMMAND, false) do
                    LOG('GAMEEND commander of army ' .. tostring(index) .. ' dies at tick ' .. tostring(GetGameTick()))
                    unit:Kill()
                end
            end
        end
    end)
end
