# Map environment: time of day, weather, fog and exposure

A map can have a day that passes, weather that changes, its own fog and its own exposure. The game client draws
all of it; the simulation never reads it, so it cannot desync a game, and it works in replays and for observers.
The hour and the kind of weather are worked out from game time, so every player sees the same sky at the same
moment, a paused game holds still, and a replay shows what the players saw. Only how fast the ground gets wet or
snowed over runs on the clock on the wall (`ramp` seconds): at ten times speed a short spell of snow leaves less of
it lying than it did in the game.

**Where it works:** in this engine. The original game and other builds ignore the environment file; they do not
have `SetEnvironment` and `ResetEnvironment`, so a script that may run there calls them behind a check
(`if SetEnvironment then ... end`). Without the check the call is an error on those machines, and a sim script that
stops on one machine and runs on another takes the game out of sync.

The check alone does not make a sim script safe in a game where some players run another program. There the
checked lines run on some machines and not on others, and sim scripts that do different work can drift apart. No
such game was played with these calls. For a map or mod meant for those games use the environment file, which no
simulation reads, and keep the sim's calls for games where everyone runs this engine.

In a multiplayer game the lobby's host can pick the weather and the time of day for everyone
([LOBBY_WEATHER.md](../playing/LOBBY_WEATHER.md)). That choice goes before the map's file, the sim's scripts and the
player's options; interface scripts are still laid over it, and the map's colours of dusk and night still count. Left
at "Each player's own", the default, everything below applies as it is written.

Three sources say what the environment is, each laid over the one before:

1. the map's environment file,
2. the map's or a mod's sim scripts (`SetEnvironment` in the sim),
3. interface scripts (`SetEnvironment` in the UI).

The player's options decide what of it is shown. The hour shows only with Day and night on, the weather only with
Weather on "From the map", the fog only with the fog and haze on and the exposure only with HDR on; a player
who has none of those on sees nothing of it. The limits in the tables below are narrow on purpose, so no map or
script can fog or darken a game past what a player can read, and `ren_MapEnvironment 0` ignores every map's and
script's fog and exposure.

| Player's option | Console variable | Values |
|---|---|---|
| Options > Video > Day and night | `ren_DayNight` | `0` Off (default): the map's own sun all game. `1` From the map: the hours the map or its scripts give; a map that gives none keeps its own sun. `2` Always: every map gets a day; the map's own when it gives one. |
| Options > Video > Weather | `ren_Weather` | `0` Off (default), `1` Rain, `2` Snow, `3` Storm, `4` From the map (none when the map gives none), `5` Changing (the map's when it gives one, otherwise clear spells, rain and storms that change by themselves, the same for every player of the map). |
| Options > Video > Host's weather and time | `ren_LobbyEnvironment` | `1` On (default): what the lobby's host picked for everyone is shown. `0` Off: this player's own options, whatever the host picked. |
| console only | `ren_Lightning` | `1` (default): a storm has lightning. `0`: heavy rain alone. |
| console only | `ren_MapEnvironment` | `1` (default) takes the map's fog and exposure where the player has the fog (`ren_Atmosphere`) and HDR (`ren_Hdr`) on; `0` ignores them. |
| The weather button beside the map's buttons in a game, or the console | `ren_DayNightHour` | Holds the hour at a value from 0 to 24; `-1` (default) lets it run. |
| The same button, or the console | `ren_WeatherHold` | Holds the weather whatever the options, the map and the host say: `0` none, `1` rain, `2` snow, `3` storm; `-1` (default) leaves it to them. |
| console only | `ren_DayNightMinutes` | Minutes of game time a whole day takes, overriding the map's; `0` (default) keeps the map's, or 30. |

## The environment file

Put a Lua file next to the map's `.scmap`, with the same name and `_environment.lua` in place of `.scmap`:

```
/maps/my_map/my_map.scmap
/maps/my_map/my_map_environment.lua
```

The file is data: it sets one table named `Environment` and can use nothing else (no `import`, no globals).
Every section and every field is optional; what is left out keeps the value in the "Default" column.

```lua
Environment = {
    time = {
        hour = 9,           -- the hour the game starts at
        dayMinutes = 30,    -- a whole day and night in minutes of game time
        dayShare = 0.65,    -- the part of it the sun is up
        nightLight = 0.5,   -- how bright the night is against the day
    },
    weather = {
        loopMinutes = 20,
        programme = {
            { minute = 0,  kind = 'clear' },
            { minute = 6,  kind = 'rain',  amount = 0.6 },
            { minute = 11, kind = 'storm', amount = 1.2 },
            { minute = 14, kind = 'rain',  amount = 0.4 },
            { minute = 16, kind = 'clear' },
        },
    },
    fog = { density = 1.5, dawn = 3 },
    exposure = { bias = -0.3 },
}
```

### `time`

| Field | Default | Meaning |
|---|---|---|
| `cycle` | `true` | `true`: the hour runs with game time, starting at `hour`. `false`: it stays at `hour` all game (a night map, a sunset map). |
| `hour` | `10` | 0 to 24. Noon (12) is the map's own light, exactly as the map file gives it. |
| `dayMinutes` | `30` | Minutes of game time one whole day and night take, 2 to 1440. |
| `dayShare` | `0.65` | The part of the day the sun is up, 0.3 to 0.9. At 0.5 the sun rises at 6 and sets at 18; at 0.65 at 4:12 and 19:48. |
| `nightLight` | `0.5` | How bright the night is against the day, 0.2 (dark) to 1: the moon's light against the sun's, and the share of the day's light that level ground keeps at midnight. |
| `nightColor` | `{ 0.62, 0.74, 1.0 }` | The colour of the night's light. |
| `duskColor` | `{ 1.0, 0.56, 0.32 }` | The colour a low sun turns to. |

How the light moves: the sun travels a circle through the place the map's own sun stands, and is highest there, at
noon. It gets warmer and weaker as it sinks, and is out as it reaches the horizon. The moon then rises on the
opposite side, and at midnight it stands where the map's sun stood at noon, so the night's shadows fall the way the
map's own shadows do. The sky light, the shadows' fill colour, the fog and the brightness automatic exposure aims
for all follow the hour.

The game stays readable at every hour. Against noon, level ground stays about 85% as bright in the picture under
an evening sun, 60% with the sun at the horizon and the `nightLight` share at night, whatever the map's own split
between sun and sky light and on dark maps as on bright ones: the sky's light makes up what the sun or the moon
leaves out, in a pale tone of the hour's colour, so dusk and night are soft and flat rather than black. The share
is worked out for the lighting the player uses (classic or modern) and for the film curve of HDR, which darkens a
dim picture more than a bright one: a dark map gets these shares, a very bright one (sand) up to a tenth of noon's
brightness more.

Everything else that has a light of its own takes the same share and tint: lying snow, the light from the map's
sky texture, the sky itself (the map's dome and the computed sky with its clouds), the water's colour, the sun's
glint on the water (which moves with the sun) and the sky the water mirrors, and the fog's glow. Automatic
exposure aims lower as the light falls, so it does not turn the night back into a day. Grass and small stones
stay where they grow: what the ground is, is read from its colour in the map's own light, not the hour's.

### `weather`

| Field | Default | Meaning |
|---|---|---|
| `kind` | `'clear'` | `'clear'`, `'rain'`, `'snow'` or `'storm'`: one kind all game. |
| `amount` | `1` | How much falls, 0.1 to 3. |
| `ramp` | `60` | Seconds of full rain or snow for the ground to become wet or snowed over, and twice that to dry or melt. |
| `programme` | none | A list of up to 16 steps `{ minute, kind, amount }`: from that minute of game time on, that weather. With a programme, `kind` and `amount` above are not used. |
| `loopMinutes` | `0` | With a programme: it starts again after this many minutes; `0` plays it once and keeps the last step. |

Snow covers the ground and melts again over the ramp; rain wets the ground and fills puddles, runs down units and
buildings, and hazes the far land; a storm adds lightning.

Weather comes and goes slowly, one part after the other, in real time. The air thickens and the light dims first,
then single drops fall, then more of them, then the ground gets wet; a storm grows out of that rain, and its lightning
starts when it is well on. When it goes, the storm dies down and the drops thin out first, then the light comes back,
then the air clears, and the ground dries last. While rain turns to snow both fall. A storm takes 25 seconds to come out
of a clear sky and to go, rain and snow about 17; a player sets that with `ren_WeatherChangeSeconds` (`0`: at once). A
step of a programme starts the change, so leave a minute or more between two steps. In a game that begins with weather,
or that a replay enters at another moment, it is there from the first picture.

### Lightning

In a storm a bolt comes down every few seconds somewhere in the view, or lights the clouds without one. It lights the
land round the place it hits, more on slopes that face it, shows in the water under it, and lights the whole picture
softly. Where and when it strikes comes from the map, the lobby's number for the game and game time, so a bolt that two
players or a replay show is the same one. Each picture shows a few of the strikes near its camera, one every five
seconds or so, and two cameras can leave out different ones. How a bolt flickers and fades runs on the clock on the
wall: however fast a replay runs, two strikes are at least 0.7 seconds apart. The light on the land and over the whole
picture rises and fades once per strike; only the bolt itself flickers. From far out it fades with the rain, and close to the camera a bolt fades out instead of covering
the picture. It makes no sound, because the game's sound files hold no thunder. On Direct3D 9 the bolts are the same,
and the land gets only the light over the whole picture.

### `fog`

Shown when the player has the fog on (Options > Video, `ren_Atmosphere`).

| Field | Default | Meaning |
|---|---|---|
| `density` | `1` | Times the player's fog density, 0 to 4. |
| `height` | `0` | World units the fog stands over the map's low ground or water; `0` keeps the player's (8). |
| `color` | `{ 1, 1, 1 }` | Tints the fog, which otherwise takes the colour of the sun and sky light of the hour. |
| `dawn` | `1` | How many times denser the fog is round sunrise (morning mist), 1 to 4. Needs a running day. With Day and night on Always and no value from the map it is 2.5. |
| `haze` | `1` | Times the distance haze, 0 to 4. |

### `exposure`

Shown when the player has HDR on (`ren_Hdr`).

| Field | Default | Meaning |
|---|---|---|
| `bias` | `0` | In stops, -1.5 to 1.5: `1` doubles the light of the picture, `-1` halves it. |
| `key` | `1` | Times the brightness automatic exposure aims for, 0.5 to 2, for a map that should read darker or brighter than others. |

## Lua functions

The same table goes to `SetEnvironment`. A call lays its fields over what earlier calls on the same side asked,
so a script can change one thing and leave the rest.

### In the sim (map scripts, mods)

```lua
-- Night falls when the mission's second part begins. The check keeps the script running in games that lack the call.
if SetEnvironment then
    SetEnvironment({ time = { cycle = false, hour = 23 }, weather = { kind = 'storm' } })
end

-- Later: back to what the map's file says.
if ResetEnvironment then
    ResetEnvironment()
end
```

| Function | Does |
|---|---|
| `SetEnvironment(table)` | Asks for the fields in the table. Returns nothing. |
| `ResetEnvironment()` | Takes back everything the sim's scripts asked. |

These are visual only and return nothing, so a script takes the same path on every player's machine whatever that
player's options are.

What they asked is not part of the saved game. It is gone after a saved game is loaded, after a replay jumps along
its timeline (the game then shows the map's own environment until a script asks again), and for a player who
rejoins. A single-player saved game calls `OnPostLoad`, where a script can ask
again; the others do not. In a game that is simulated somewhere else than in the player's own game (a dedicated
server) the sim's scripts run there and their calls do not reach the players. So what a map needs all game goes
into its environment file, which every client reads itself in all of these cases; the sim's calls are for moments
in a game a player watches from its start.

### In the interface (UI mods)

| Function | Does |
|---|---|
| `SetEnvironment(table)` | As in the sim, for this player only. Laid over the map's file and the sim's calls. |
| `ResetEnvironment()` | Takes back everything the interface's scripts asked. |
| `GetEnvironment()` | Returns a table describing what is drawn now (below). |

What the interface asked lasts for the game it was asked in, also when the call is made while that game's
interface is still being built.

```lua
local now = GetEnvironment()
-- now.hour           14.2      the hour of the day; 12 while no day runs
-- now.timeRuns       true      whether a day is running or held for this player
-- now.daylight       1         1 in full day, 0 in full night
-- now.night          false
-- now.weather        'rain'    what falls now, after the player's option
-- now.weatherAmount  0.6
-- now.fogDensity     1.5       factors on the player's fog, haze and exposure
-- now.haze           1
-- now.exposureGain   0.81
-- now.exposureKey    1
-- now.mapFile        true      the map has an environment file
-- now.asked          { ... }   what the map and the scripts ask together, as an environment table
```

A wrong value (a word where a number belongs, a field name the engine does not know) is named in the game's log
with its place in the table, and the rest of the table is used.

`now.weather` is the kind that was asked for last, also while it is still coming in.

## How changes come

A new `SetEnvironment` call never makes the picture jump. Fog, haze, their colour, exposure, and the night's light and
colour glide to what it asks over `ren_WeatherChangeSeconds` of real time (25 by default), and a call on the way there
bends the glide. An hour that is set, or a day that is switched on or off, moves the sun there in about 6 seconds, the
short way round the clock. What moves by itself isn't held back: the hour of a running day and the mist at dawn are
always the moment's own. In the first second of a game, and after a jump in a replay, everything counts at once.

## Trying a map

Start the map, open the console and set what the player would set in Options:

```
ren_DayNight 1
ren_Weather 4
ren_Atmosphere 1
ren_Hdr 1
```

`ren_DayNightHour 19.5` holds the hour to look at one moment; `ren_DayNightMinutes 4` runs a whole day in four
minutes. The log says at the start of the game whether the map's environment file was found and what it gives.

## What it costs

A day costs no frame time that could be measured. The sun's direction moves in steps of a quarter of a degree
(`ren_DayNightStep`), because the fog's shafts of light and the hills' baked shadows are worked out again for each
new direction; its colour changes every frame. On its way to an hour that was picked it moves at most 30 times a second,
in steps of at least half a degree.

Measured in one battle view at 1920x1080 (GPU time per frame, `tests/featab/steps_daycost.lua`):

| Card | Day off | Held at 10:00 | 30-minute day running | 2-minute day running |
|---|---|---|---|---|
| TITAN RTX | 7.8 to 8.1 ms | 8.1 ms | 7.6 ms | 7.7 ms |
| GTX 1060 | 22.1 ms | 21.6 ms | 22.3 ms | 22.0 ms |

A storm costs about 1.6 ms of the card's time a frame on a GTX 1060 at 1920x1080 with the Ultra preset, in a battle
whose frames take 14 to 16 ms: 1.2 ms for the wet ground, 0.3 ms for the rain on the water and 0.1 ms for the drops.
From far out it is 1.3 ms. A TITAN RTX takes 0.45 ms, and 0.36 ms from far out. While a bolt is alight, about one second in five, its light on the land adds 0.2 ms;
drawing the bolt itself is too short to measure. The processor spends 0.08 ms a frame on all of it. A bolt's path is
worked out once, when it strikes, and frames with neither a bolt nor snow run shaders without the code for them. A view
with no water in it skips the rain on the water.
