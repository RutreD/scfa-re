-- Replay parity runner (tools/replay-parity, tools/replays/HomeGame.cpp): appended to the stock gamemain.lua through the
-- /parityhook hook folder. User side only, so it cannot change what the sim computes.
--   * runs the sim flat out: wld_RunWithTheWind 1 makes the session frame take every queued beat
--     without waiting for the tick clock, and WLD_GameSpeed 50 (10^5 times normal speed) lets the
--     sim driver issue beats without waiting for the rate schedule. Both commands exist in retail too
--   * parks the camera at the map centre, zoomed fully in, so little is drawn
--   * logs a heartbeat the runner reads to see the replay advancing:
--       PARITY heartbeat tick=<beat> time=<game seconds> over=<game over>
--   * with /parityfocuscycle <seconds>, moves the focus army to the next army (then observer) that often, as a
--     viewer switching armies does; the sim must not notice (issue #727), so every checksum still has to match
local ParityOnFirstUpdate = OnFirstUpdate
function OnFirstUpdate()
    ParityOnFirstUpdate()

    local GameTickFn = rawget(_G, 'GameTick')
    local GameOverFn = rawget(_G, 'SessionIsGameOver')

    ForkThread(function()
        WaitSeconds(0.5)
        local cam = GetCamera('WorldCamera')
        if cam then
            -- Reset frames the whole map around its centre; zooming in keeps that focus.
            cam:Reset()
            cam:SetZoom(cam:GetMinZoom(), 0)
        end
        LOG('PARITY camera parked')
        ConExecute('wld_RunWithTheWind 1')
        local cycle = tonumber((GetCommandLineArg('/parityfocuscycle', 1) or {})[1] or '')
        if cycle and cycle > 0 then
            ForkThread(function()
                local n = 0
                while true do
                    WaitSeconds(cycle)
                    local count = table.getn(GetArmiesTable().armiesTable)
                    n = n + 1
                    local army = math.mod(n, count + 1)
                    SetFocusArmy(army == 0 and -1 or army)
                    LOG(string.format('PARITY focus %d tick=%d', army == 0 and -1 or army,
                        GameTickFn and GameTickFn() or -1))
                end
            end)
        end
        while true do
            ConExecute('WLD_GameSpeed 50')
            LOG(string.format('PARITY heartbeat tick=%d time=%.1f over=%s',
                GameTickFn and GameTickFn() or -1, GameTime(), tostring(GameOverFn and GameOverFn() or false)))
            WaitSeconds(2)
        end
    end)
end
