-- Engine hook (data/scfa, mounted by the engine at /scfa and registered as a hook directory): appended to FAF's
-- /lua/ui/lobby/lobbyOptions.lua, so this file's locals are FAF's.
--
-- The options' texts are "<LOC scfa_lobopt_...>English": every place that shows an option gives it to LOC, which looks the
-- English up in launcher/lang.lua (userInit.lua), so a language change shows at once.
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
local function Mark(text) return text end -- looked up later, by T
local function N(count, one, other, ...)
    local m = Lang()
    if m and type(m.N) == 'function' then return m.N(count, one, other, unpack(arg)) end
    return string.format(count == 1 and one or other, count, unpack(arg))
end

-- Instant assist (src/moho/sim/FafGameVersion.h, EScfaSimFix::InstantAssist): an engineer told to assist a factory or
-- other structure it already stands in build range of works from where it stands instead of walking up first. It
-- changes what the sim computes, so it is a game option: the launch carries it to every player's sim and into the
-- replay, and the engine starts such a game only when every player's game has the feature.
table.insert(globalOpts, {
    default = 1,
    label = "<LOC scfa_lobopt_0001>Instant Assist",
    help = "<LOC scfa_lobopt_0002>Engineers told to assist a factory or other structure they are already in build range of work from where they stand, without walking up to it first. Every player needs this engine.",
    key = 'FafInstantAssist',
    values = {
        {
            text = "<LOC scfa_lobopt_0003>Off",
            help = "<LOC scfa_lobopt_0004>Engineers walk up to a factory before assisting it, as in the original game.",
            key = 'Off',
        },
        {
            text = "<LOC scfa_lobopt_0005>On",
            help = "<LOC scfa_lobopt_0006>Engineers in build range of a factory or structure assist it from where they stand.",
            key = 'On',
        },
    },
})

-- Build from range (EScfaSimFix::BuildFromReach, src/moho/unit/tasks/BuildReach.h): an engineer stops at the edge of its
-- build range, where it reaches as many of its queued buildings as it can. A game option for the same reason.
table.insert(globalOpts, {
    default = 1,
    label = "<LOC scfa_lobopt_0007>Build From Range",
    help = "<LOC scfa_lobopt_0008>Engineers build from as far away as they can reach. For several buildings in a row they stop on the way where they reach the most of them, so they drive less often. Every player needs this engine.",
    key = 'ScfaBuildFromReach',
    values = {
        {
            text = "<LOC scfa_lobopt_0003>Off",
            help = "<LOC scfa_lobopt_0009>An engineer that doesn't reach the next building drives right up to it, as in the original game.",
            key = 'Off',
        },
        {
            text = "<LOC scfa_lobopt_0005>On",
            help = "<LOC scfa_lobopt_0010>Engineers stop at the edge of their build range, where they reach the most of what they have queued.",
            key = 'On',
        },
    },
})

-- Player handicap (src/moho/sim/FafGameVersion.h, EScfaSimFix::ResourceBonus): with it on, the host can give a player
-- more income from the player's menu (lobby.lua), to even out a game. It changes what the sim computes, so the launch
-- carries it as it does instant assist. Off in every new lobby, whatever the host's last one had.
table.insert(globalOpts, {
    default = 1,
    label = "<LOC scfa_lobopt_0011>Player Handicap",
    help = "<LOC scfa_lobopt_0012>Lets the host give a weaker player extra income: click the player's name in the lobby. Such a game isn't rated. Every player needs this engine.",
    key = 'ScfaPlayerHandicap',
    values = {
        {
            text = "<LOC scfa_lobopt_0003>Off",
            help = "<LOC scfa_lobopt_0013>Every player has the normal income.",
            key = 'Off',
        },
        {
            text = "<LOC scfa_lobopt_0005>On",
            help = "<LOC scfa_lobopt_0014>The host can give each player up to 100% more mass and energy from their units and buildings. The bonus shows after the player's name. The game isn't rated.",
            key = 'On',
        },
    },
})

-- Carried players (docs/network/CARRIED_PLAYERS_LOBBY.md, issue #722): the lobby host's choice of a game in which only
-- the fastest PCs simulate. The host's game tells the engine (lobby.lua, CLobby.SetCarriedPlayers), which chooses who
-- simulates from what every player's game announced; the option itself changes nothing in the sim. A game server
-- simulates for everyone, so its own list of settings (server --describe-settings) doesn't have the option.
if not rawget(_G, 'ServerProgramSettings') then table.insert(globalOpts, {
    default = 1,
    label = "<LOC scfa_lobopt_0015>Carried Players",
    help = "<LOC scfa_lobopt_0016>When a PC would slow the game down, only the fastest PCs simulate it and the others are carried: a carried PC gets what its player sees from a simulating PC and sends its orders through it. Every player needs this engine. It changes nothing in a game on a server or restored from a save.",
    key = 'ScfaCarriedPlayers',
    values = {
        {
            text = "<LOC scfa_lobopt_0003>Off",
            help = "<LOC scfa_lobopt_0017>Every PC simulates the game, as in the original game.",
            key = 'Off',
        },
        {
            text = "<LOC scfa_lobopt_0005>On",
            help = "<LOC scfa_lobopt_0018>The fastest PCs simulate and carry the slower ones. The chat and the sim speed column say who.",
            key = 'On',
        },
    },
}) end

-- Crash protection (docs/network/CARRIED_PLAYERS_LOBBY.md "A game that carries nobody"): the lobby host's choice of a
-- game that every PC simulates in a second program beside its window (lobby.lua, CLobby.SetOwnPrograms). Nothing in the
-- sim changes. A game server is such a program already, so its own list of settings doesn't have the option.
if not rawget(_G, 'ServerProgramSettings') then table.insert(globalOpts, {
    default = 1,
    label = "<LOC scfa_lobopt_0064>Crash Protection",
    help = "<LOC scfa_lobopt_0065>Every PC simulates the game in a second program beside the game's window. When a window crashes, the game goes on without a break for the others, and a new window opens by itself (on Windows). Every player needs this engine. It changes nothing in a game on a server or restored from a save. With it, a game against the computer can't be saved or restarted.",
    key = 'ScfaOwnPrograms',
    values = {
        {
            text = "<LOC scfa_lobopt_0003>Off",
            help = "<LOC scfa_lobopt_0066>One program for each player, as in the original game.",
            key = 'Off',
        },
        {
            text = "<LOC scfa_lobopt_0005>On",
            help = "<LOC scfa_lobopt_0067>Two programs for each player. That takes more memory and some more processor time on every PC.",
            key = 'On',
        },
    },
}) end

-- Weather and time of day (docs/playing/LOBBY_WEATHER.md, src/moho/render/environment/LobbyEnvironment.h): how the game
-- looks for everyone in it. Only drawn, never part of the sim, so a player whose game doesn't have it (the peer feature
-- LobbyWeather) plays along and sees the map as it always was. The keys are what the engine reads: they never change.
table.insert(globalOpts, {
    default = 1,
    label = "<LOC scfa_lobopt_0022>Weather",
    help = "<LOC scfa_lobopt_0023>The weather everyone sees in this game. It is only a look: it never changes sight, speed or damage. A player can turn it off for themselves in Options > Video.",
    key = 'ScfaWeather',
    values = {
        {
            text = "<LOC scfa_lobopt_0024>Each player's own",
            help = "<LOC scfa_lobopt_0025>Everyone sees the weather of their own video options.",
            key = 'own',
        },
        {
            text = "<LOC scfa_lobopt_0026>No weather",
            help = "<LOC scfa_lobopt_0027>A clear sky all game, for everyone.",
            key = 'clear',
        },
        {
            text = "<LOC scfa_lobopt_0028>Rain",
            help = "<LOC scfa_lobopt_0029>Rain all game: wet ground, puddles and rings on the water.",
            key = 'rain',
        },
        {
            text = "<LOC scfa_lobopt_0030>Snow",
            help = "<LOC scfa_lobopt_0031>Snow all game. It covers the ground in the first minute.",
            key = 'snow',
        },
        {
            text = "<LOC scfa_lobopt_0032>Thunderstorm",
            help = "<LOC scfa_lobopt_0033>Heavy rain with lightning all game. Lightning never hurts a unit.",
            key = 'storm',
        },
        {
            text = "<LOC scfa_lobopt_0034>Changing: clear and rain",
            help = "<LOC scfa_lobopt_0035>Clear sky and rain take turns. Weather Changes Every says how often.",
            key = 'changing_rain',
        },
        {
            text = "<LOC scfa_lobopt_0036>Changing: clear and storms",
            help = "<LOC scfa_lobopt_0037>Clear sky and thunderstorms take turns. Weather Changes Every says how often.",
            key = 'changing_storm',
        },
        {
            text = "<LOC scfa_lobopt_0038>Changing: clear, rain and storms",
            help = "<LOC scfa_lobopt_0039>Clear sky, rain and thunderstorms take turns. Weather Changes Every says how often.",
            key = 'changing',
        },
        {
            text = "<LOC scfa_lobopt_0040>Changing: clear and snow",
            help = "<LOC scfa_lobopt_0041>Clear sky and snow take turns. Weather Changes Every says how often.",
            key = 'changing_snow',
        },
        {
            text = "<LOC scfa_lobopt_0042>Changing: everything",
            help = "<LOC scfa_lobopt_0043>Clear sky, rain, snow and thunderstorms take turns. Weather Changes Every says how often.",
            key = 'changing_all',
        },
        {
            text = "<LOC scfa_lobopt_0044>The map's own",
            help = "<LOC scfa_lobopt_0045>The weather that the map's author made for it; a clear sky on a map without any.",
            key = 'map',
        },
    },
})
-- An option in minutes. Their number stands in the text, so NameMinutes writes it for each lobby, in the language in use.
local inMinutes = {}
local function MinuteValues(minutes, help)
    local values = {}
    for _, count in minutes do
        local value = { key = tostring(count) }
        table.insert(values, value)
        table.insert(inMinutes, { value = value, minutes = count, help = help })
    end
    return values
end
table.insert(globalOpts, {
    default = 2,
    label = "<LOC scfa_lobopt_0046>Weather Changes Every",
    help = "<LOC scfa_lobopt_0047>For a Weather that is changing: how long each spell lasts.",
    key = 'ScfaWeatherMinutes',
    values = MinuteValues({ 2, 5, 10, 15, 20 }, Mark("With changing weather, the next spell comes after %s.")),
})
table.insert(globalOpts, {
    default = 1,
    label = "<LOC scfa_lobopt_0048>Time of Day",
    help = "<LOC scfa_lobopt_0049>The light everyone sees in this game. It is only a look: it never changes sight. A player can turn it off for themselves in Options > Video.",
    key = 'ScfaTimeOfDay',
    values = {
        {
            text = "<LOC scfa_lobopt_0024>Each player's own",
            help = "<LOC scfa_lobopt_0050>Everyone sees the light of their own video options.",
            key = 'own',
        },
        {
            text = "<LOC scfa_lobopt_0051>Morning",
            help = "<LOC scfa_lobopt_0052>A low warm sun all game.",
            key = 'morning',
        },
        {
            text = "<LOC scfa_lobopt_0053>Noon",
            help = "<LOC scfa_lobopt_0054>The map's own sun all game.",
            key = 'noon',
        },
        {
            text = "<LOC scfa_lobopt_0055>Evening",
            help = "<LOC scfa_lobopt_0056>A setting sun all game.",
            key = 'evening',
        },
        {
            text = "<LOC scfa_lobopt_0057>Night",
            help = "<LOC scfa_lobopt_0058>Moonlight all game. Units stay easy to see.",
            key = 'night',
        },
        {
            text = "<LOC scfa_lobopt_0059>Day and night",
            help = "<LOC scfa_lobopt_0060>The sun rises and sets while you play, from the morning on. Day and Night Take says how fast.",
            key = 'cycle',
        },
        {
            text = "<LOC scfa_lobopt_0044>The map's own",
            help = "<LOC scfa_lobopt_0061>The hours that the map's author made for it; the map's own sun on a map without any.",
            key = 'map',
        },
    },
})
table.insert(globalOpts, {
    default = 3,
    label = "<LOC scfa_lobopt_0062>Day and Night Take",
    help = "<LOC scfa_lobopt_0063>For a Time of Day of Day and night: how long a whole day and night last.",
    key = 'ScfaDayMinutes',
    values = MinuteValues({ 10, 20, 30, 60 }, Mark("With day and night, both together last %s.")),
})

-- How long a match waits for a player who lost the connection or whose game crashed, all their absences together
-- (/scfa/modules/lua/ui/game/waiting.lua; a game server counts it itself). The keys are seconds, as text. It is about
-- the connections, never the sim, so a player whose game doesn't have it plays along.
local rejoinWait = {
    default = 5,
    label = "<LOC scfa_lobopt_0068>Wait for a Lost Player",
    help = "<LOC scfa_lobopt_0069>How long the match waits for a player who lost the connection or whose game crashed, so that they can come back. All absences of a player count together. It counts when every player's game can take a player back; otherwise the disconnection delay decides.",
    key = 'ScfaRejoinWait',
    mponly = true,
    values = {
        {
            text = "<LOC scfa_lobopt_0003>Off",
            help = "<LOC scfa_lobopt_0070>The disconnection delay decides, as in the original game.",
            key = '0',
        },
    },
}
local waitMinutes = { 1, 2, 3, 5, 10 }
for _, minutes in waitMinutes do
    table.insert(rejoinWait.values, { key = tostring(minutes * 60) })
end
table.insert(globalOpts, rejoinWait)

-- Spectator delay (src/server/HostedLaunch.h, SpectatorDelaySeconds): how far behind the game the people watching it
-- from outside are, so that nobody can tell a player what the enemy does now. The keys are seconds, as text. The game
-- server sends the game to its spectators itself, so only a game on a server has the option: lobby.lua puts it in the
-- list there (ScfaSpectatorDelayOption) and takes it out again elsewhere.
local spectatorDelay = {
    default = 5,
    label = "<LOC scfa_lobopt_0019>Spectator Delay",
    help = "<LOC scfa_lobopt_0020>How far behind the game spectators watch, so that nobody can tell a player what the enemy is doing now. Referees watch live, and so does a player whose whole team is out.",
    key = 'ScfaSpectatorDelay',
    values = {
        {
            text = "<LOC scfa_lobopt_0003>Off",
            help = "<LOC scfa_lobopt_0021>Spectators watch the game live.",
            key = '0',
        },
    },
}
local delayMinutes = { 1, 2, 5, 10, 15, 20, 30, 60 }
for _, minutes in delayMinutes do
    table.insert(spectatorDelay.values, { key = tostring(minutes * 60) })
end

-- The minutes in the language in use now: their number stands in the text, so they are written for each lobby.
local function NameMinutes()
    for _, entry in inMinutes do
        entry.value.text = N(entry.minutes, '%d minute', '%d minutes')
        entry.value.help = T(entry.help, entry.value.text)
    end
    for index, minutes in waitMinutes do
        local value = rejoinWait.values[index + 1]
        value.text = N(minutes, '%d minute', '%d minutes')
        value.help = T("The match waits %s in all for each player, then it goes on without them. The others can vote earlier.", value.text)
    end
    for index, minutes in delayMinutes do
        local value = spectatorDelay.values[index + 1]
        value.text = N(minutes, '%d minute', '%d minutes')
        value.help = T("Spectators see the game %s late. When it is over, they get the rest at once.", value.text)
    end
end

--- Puts the option in the list (`shown`), or takes it out, and names every option's minutes. Safe to repeat.
function ScfaSpectatorDelayOption(shown)
    NameMinutes()
    for index, option in globalOpts do
        if option.key == spectatorDelay.key then
            if not shown then
                table.remove(globalOpts, index)
            end
            return
        end
    end
    if shown then
        table.insert(globalOpts, spectatorDelay)
    end
end
ScfaSpectatorDelayOption(rawget(_G, 'ServerProgramSettings') or rawget(_G, 'ServerLobbySession'))
