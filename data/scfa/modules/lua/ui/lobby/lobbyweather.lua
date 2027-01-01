-- The lobby's weather and time of day (lobbyoptions.lua: ScfaWeather, ScfaWeatherMinutes, ScfaTimeOfDay,
-- ScfaDayMinutes; docs/playing/LOBBY_WEATHER.md): what the options mean in words, and the page where the host picks
-- them. The engine reads the same options from the launch (src/moho/render/environment/LobbyEnvironment.h).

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
local function Minutes(count)
    local m = Lang()
    if m and type(m.N) == 'function' then return m.N(tonumber(count), '%d minute', '%d minutes') end
    return count .. ' minutes'
end
local function Mark(text) return text end -- looked up where it shows, by T

-- What a chip says, by the option's key: short, as the page's own words say the rest. One without words is a number of
-- minutes.
Weathers = { { 'own', Mark("Each player's own") }, { 'clear', Mark('No weather') },
    { 'rain', Mark('Rain') }, { 'snow', Mark('Snow') }, { 'storm', Mark('Thunderstorm') },
    { 'changing', Mark('Changing') }, { 'map', Mark("The map's own") } }
Mixes = { { 'changing_rain', Mark('Clear + rain') }, { 'changing_storm', Mark('Clear + storms') },
    { 'changing_snow', Mark('Clear + snow') }, { 'changing', Mark('Clear, rain, storms') },
    { 'changing_all', Mark('Everything') } }
WeatherMinutes = { { '2' }, { '5' }, { '10' }, { '15' }, { '20' } }
Times = { { 'own', Mark("Each player's own") }, { 'morning', Mark('Morning') }, { 'noon', Mark('Noon') },
    { 'evening', Mark('Evening') }, { 'night', Mark('Night') }, { 'cycle', Mark('Day and night') },
    { 'map', Mark("The map's own") } }
DayMinutes = { { '10' }, { '20' }, { '30' }, { '60' } }

local function Has(list, key)
    for _, entry in list do
        if entry[1] == key then
            return true
        end
    end
    return false
end

--- The four options as they stand, with the defaults for what is missing or unknown.
function Choice(options)
    options = type(options) == 'table' and options or {}
    local weather, time = options.ScfaWeather, options.ScfaTimeOfDay
    local choice = {
        weather = (Has(Weathers, weather) or Has(Mixes, weather)) and weather or 'own',
        weatherMinutes = tostring(options.ScfaWeatherMinutes or ''),
        time = Has(Times, time) and time or 'own',
        dayMinutes = tostring(options.ScfaDayMinutes or ''),
    }
    if not Has(WeatherMinutes, choice.weatherMinutes) then
        choice.weatherMinutes = '5'
    end
    if not Has(DayMinutes, choice.dayMinutes) then
        choice.dayMinutes = '30'
    end
    choice.changing = Has(Mixes, choice.weather)
    choice.cycle = choice.time == 'cycle'
    choice.set = choice.weather ~= 'own' or choice.time ~= 'own'
    return choice
end

--- Whether an option has no effect as the others stand: how often the weather changes when it never does.
function Idle(key, options)
    return key == 'ScfaWeatherMinutes' and not Choice(options).changing or
        key == 'ScfaDayMinutes' and not Choice(options).cycle
end

-- Few letters: the room has a line of about 23 for both.
local weatherWords = { clear = Mark('Clear sky'), rain = Mark('Rain'), snow = Mark('Snow'),
    storm = Mark('Thunderstorm'), changing_rain = Mark('Rain spells'), changing_storm = Mark('Storm spells'),
    changing_snow = Mark('Snow spells'), changing = Mark('Rain + storms'), changing_all = Mark('All weather'),
    map = Mark('Map weather') }
local timeWords = { morning = Mark('morning'), noon = Mark('noon'), evening = Mark('evening'),
    night = Mark('night'), cycle = Mark('day/night'), map = Mark('map time') }

--- One line for the room: "Thunderstorm, night"; each part only when the host set it. With nothing set it says what a
--- click does to the host, whose choice it is.
function Short(options, host)
    local choice = Choice(options)
    local weather, time = weatherWords[choice.weather], timeWords[choice.time]
    weather, time = weather and T(weather), time and T(time)
    if weather and time then
        return weather .. ', ' .. time
    end
    return weather or time and T('Time: %s', time) or host and T('Set weather and time') or T("Players' own weather")
end

local weatherSentences = {
    own = Mark("Everyone sees the weather of their own video options."),
    clear = Mark('The sky stays clear all game.'),
    rain = Mark('It rains all game.'),
    snow = Mark('It snows all game, and the ground turns white in the first minute.'),
    storm = Mark('Heavy rain and lightning all game. Lightning never hurts a unit.'),
    map = Mark("The map's author chose the weather. A map without any has a clear sky."),
}
local mixSentences = {
    changing = Mark('The sky starts clear. Rain, thunderstorms and clear sky then take turns, a new one every %s.'),
    changing_rain = Mark('The sky starts clear. Rain and clear sky then take turns, every %s.'),
    changing_storm = Mark('The sky starts clear. Thunderstorms and clear sky then take turns, every %s.'),
    changing_snow = Mark('The sky starts clear. Snow and clear sky then take turns, every %s.'),
    changing_all =
        Mark('The sky starts clear. Rain, snow, thunderstorms and clear sky then take turns, a new one every %s.'),
}
local timeSentences = {
    own = Mark("The light is that of each player's own video options."),
    morning = Mark('The sun stands low in the morning all game.'),
    noon = Mark("The map's own sun shines all game."),
    evening = Mark('The sun is setting all game.'),
    night = Mark('It is night all game, with moonlight that keeps units easy to see.'),
    map = Mark("The map's author chose the hours. A map without any keeps its own sun."),
}

--- What the game will look like, in plain sentences.
function Describe(options)
    local choice = Choice(options)
    local weather = choice.changing and T(mixSentences[choice.weather], Minutes(choice.weatherMinutes)) or
        T(weatherSentences[choice.weather])
    local time = choice.cycle and T('The game starts in the morning, and a day and night last %s.',
        Minutes(choice.dayMinutes)) or T(timeSentences[choice.time])
    return weather .. ' ' .. time
end

--- The page over the lobby: a row of chips for the weather and one for the time of day, the rows that belong to a
--- choice only while it is made, and what the game will look like in words. Everyone can open it; the host picks.
function Open(view)
    local LayoutHelpers = import('/lua/maui/layouthelpers.lua')
    local Theme = import('/scfa/modules/lua/ui/launcher/theme.lua')
    local Widgets = import('/scfa/modules/lua/ui/launcher/widgets.lua')
    local C, Scale = Theme.Colors, Theme.Scale
    local api = view.api
    local host = api.IsHost()
    local low = Theme.Low()
    local cover = Widgets.Modal(view.root, 860, low and 400 or 460)
    local panel = cover.panel
    local head = Theme.Title(panel, T('Weather and time'), low and 16 or 20, C.text)
    LayoutHelpers.AtLeftTopIn(head, panel, 28, low and 14 or 24)
    cover.close = Theme.Button(panel, '', function() cover:Destroy() end, 'secondary', { icon = 'close', width = 40 })
    LayoutHelpers.AtRightTopIn(cover.close, panel, 24, low and 8 or 18)
    local note = Theme.Text(panel, host and T('Everyone in the game sees what you pick') or T('The host sets this'), 13,
        C.subtle)
    note.Left:Set(function() return head.Right() + Scale(20) end)
    note.Bottom:Set(function() return head.Bottom() - Scale(2) end)

    local gap = low and 12 or 18
    local above = head
    local rows = {}
    --- A caption and its chips under the row above that shows. `shown(choice)`: whether it belongs to the choice.
    local function Row(name, caption, entries, inner, shown, chosen, pick)
        local row = { shown = shown, chosen = chosen }
        local over = above
        local label = Theme.Text(panel, caption, 13, inner and C.muted or C.text, not inner)
        local named = {}
        for i, entry in entries do
            named[i] = { entry[1], entry[2] and T(entry[2]) or T('%d min', tonumber(entry[1])) }
        end
        local chips = Widgets.Chips(panel, named, function(key)
            if host then
                pick(key)
            end
            cover.state = nil -- the chips show what the game has, also after a click that changed nothing
            cover:Refresh()
        end, low and 26 or 30, function() return panel.Right() - Scale(28) end)
        label.Left:Set(function() return panel.Left() + Scale(inner and 44 or 28) end)
        chips.Left:Set(function() return panel.Left() + Scale(190) end)
        chips.Top:Set(function()
            return over.Bottom() + Scale(over == head and (gap + 8) or gap)
        end)
        -- A row that isn't shown takes no room. Set again when that changes: the rows below follow the bottom.
        row.Place = function(on)
            row.on = on
            chips.Bottom:Set(function() return chips.Top() + (on and chips.Height() or -Scale(gap)) end)
            Theme.SetVisible(label, on)
            Theme.SetVisible(chips, on)
        end
        row.Place(true)
        label.Top:Set(function()
            local first = chips.items[1]
            return first.Top() + math.floor((first.Height() - label.Height()) / 2)
        end)
        row.label, row.chips = label, chips
        above = chips
        rows[name] = row
    end

    local function Always() return true end
    Row('weather', T('Weather'), Weathers, false, Always,
        function(choice) return choice.changing and 'changing' or choice.weather end,
        function(key)
            -- Changing keeps the turns picked already, and starts with rain and storms.
            if key ~= 'changing' or not Choice(api.GameInfo().GameOptions).changing then
                api.SetOption('ScfaWeather', key)
            end
        end)
    Row('mix', T('Takes turns'), Mixes, true, function(choice) return choice.changing end,
        function(choice) return choice.weather end, function(key) api.SetOption('ScfaWeather', key) end)
    Row('weatherMinutes', T('Changes every'), WeatherMinutes, true, function(choice) return choice.changing end,
        function(choice) return choice.weatherMinutes end, function(key) api.SetOption('ScfaWeatherMinutes', key) end)
    Row('time', T('Time of day'), Times, false, Always, function(choice) return choice.time end,
        function(key) api.SetOption('ScfaTimeOfDay', key) end)
    Row('dayMinutes', T('Day and night take'), DayMinutes, true, function(choice) return choice.cycle end,
        function(choice) return choice.dayMinutes end, function(key) api.SetOption('ScfaDayMinutes', key) end)

    -- What it comes to, and who won't see it, at the bottom.
    local missing = Theme.Paragraph(panel, 12, C.warn)
    missing.Left:Set(function() return panel.Left() + Scale(28) end)
    missing.Right:Set(function() return panel.Right() - Scale(28) end)
    missing.Top:Set(function() return panel.Bottom() - Scale(low and 14 or 22) - missing.Height() end)
    local small = Theme.Paragraph(panel, 12, C.subtle)
    small.Left:Set(missing.Left)
    small.Right:Set(missing.Right)
    small.Top:Set(function() return missing.Top() - Scale(4) - small.Height() end)
    local words = Theme.Paragraph(panel, 14, C.accent)
    words.Left:Set(missing.Left)
    words.Right:Set(missing.Right)
    words.Top:Set(function() return small.Top() - Scale(6) - words.Height() end)

    cover.rows, cover.words, cover.missing = rows, words, missing
    function cover:Refresh()
        local options = api.GameInfo().GameOptions
        local choice = Choice(options)
        local names = choice.set and api.PlayersWithoutWeather and api.PlayersWithoutWeather() or {}
        local text = Describe(options)
        local without = table.getn(names) > 0 and
            T("These players' games can't show it, and they play on as always: %s", table.concat(names, ', ')) or ''
        local state = text .. without
        for _, row in rows do
            state = state .. '/' .. tostring(row.chosen(choice))
        end
        if state == self.state then
            return
        end
        self.state = state
        for _, row in rows do
            row.Place(row.shown(choice) and true or false)
            row.chips:Set(row.chosen(choice))
        end
        words:SetText(text)
        small:SetText(T('It is only a look: sight, speed and damage stay the same. A player can keep their own in ' ..
            'Options > Video.'))
        missing:SetText(without)
    end
    -- Another player's screen follows the host's picks.
    cover:SetNeedsFrameUpdate(true)
    cover.since = 0
    cover.OnFrame = function(self, delta)
        self.since = self.since + delta
        if self.since > 0.3 then
            self.since = 0
            self:Refresh()
        end
    end
    cover:Refresh()
    view.weatherPage = cover
    return cover
end
