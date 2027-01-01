-- Added in our engine implementation (issue #1412): the lobby's presets as the room draws them, in place of FAF's window
-- (/lua/ui/lobby/presets.lua): the presets on the left, what the chosen one holds beside them, and below them what can
-- be done with it. FAF's own functions read, make and apply a preset; the hook of its file hands them over.

local Lang = import('/scfa/modules/lua/ui/launcher/lang.lua')
local MenuWindow = import('/scfa/modules/lua/ui/launcher/menuwindow.lua')
local PresetList = import('/scfa/modules/lua/ui/launcher/presetlist.lua')
local Theme = import('/scfa/modules/lua/ui/launcher/theme.lua')
local Widgets = import('/scfa/modules/lua/ui/launcher/widgets.lua')

local T, Mark = Lang.T, Lang.Mark
local C = Theme.Colors
local Edge = MenuWindow.Edge

local kLastGame = 'lastGame' -- FAF's own name for the preset it saves before each launch

local current = false

-- What a preset is called on screen.
local function Title(preset)
    return preset.Name == kLastGame and T('Last game') or preset.Name or '?'
end

--- The window on screen, or false.
function Current()
    return current
end

--- Opens it over `over`. `faf` { List() the presets, Keep(list) writes them, Make(name) one of the lobby as it is, Apply(index)
--- puts one into the lobby }.
function Open(over, faf)
    local presets = faf.List()
    local lobbyOptions = import('/lua/ui/lobby/lobbyoptions.lua')
    local mods = import('/lua/mods.lua').AllMods()
    local chosen = false -- the preset's place in the list
    local mapOptions = {} -- by a map's file: the options of its own
    local win, nodes

    local function HasFile(path)
        return path and DiskGetFileInfo(path) and true or false
    end
    local function MapOptions(path)
        if mapOptions[path] == nil then
            local ok, scenario = pcall(import('/lua/ui/maputil.lua').LoadScenario, path)
            mapOptions[path] = ok and scenario and scenario.options or {}
        end
        return mapOptions[path]
    end
    local function Refresh()
        local rows = {}
        for i, preset in presets do
            table.insert(rows, { key = i, name = Title(preset) })
        end
        nodes.list.selectedKey = chosen
        nodes.list:SetItems(rows)
        nodes.list:Paint()
        local preset = chosen and presets[chosen]
        local lines = {}
        if preset then
            for i, line in PresetList.Lines(preset, { lobbyOptions.globalOpts, lobbyOptions.teamOptions, lobbyOptions.AIOpts,
                HasFile(preset.MapPath) and MapOptions(preset.MapPath) or {} }, mods, HasFile) do
                table.insert(lines, { key = i, title = line[1], value = line[2] })
            end
        end
        nodes.lines:SetItems(lines)
        nodes.lines:ResetScroll()
        nodes.about:SetText(preset and '' or
            LOC('<LOC tooltipui0706>This dialog allows you to save a snapshot of the current game configuration and reload it later.'))
        for _, id in { 'load', 'keep', 'rename', 'delete' } do
            nodes[id]:SetEnabled(preset ~= nil and preset ~= false)
        end
    end
    local function Choose(index)
        chosen = index
        Refresh()
    end
    local function Load()
        if chosen then
            local index = chosen
            win.Close(function() faf.Apply(index) end)
        end
    end
    -- A preset's name to type; take(name) is what happens with it.
    local function AskName(title, text, take)
        win.AskText(title, { text = text, most = 40, take = function(name)
            if not string.find(name, '%S') then
                return T('Type a name for the preset.')
            end
            take(name)
        end })
    end
    local function Create()
        AskName(LOC('<LOC tooltipui0704>Select name for new preset'), '', function(name)
            table.insert(presets, faf.Make(name))
            faf.Keep(presets)
            Choose(table.getn(presets))
        end)
    end
    local function Keep()
        if chosen then
            presets[chosen] = faf.Make(presets[chosen].Name)
            faf.Keep(presets)
            Refresh()
        end
    end
    local function Rename()
        if chosen then
            AskName(T('Rename the preset'), Title(presets[chosen]), function(name)
                if name ~= Title(presets[chosen]) then -- the last game's title is not its name
                    presets[chosen].Name = name
                    faf.Keep(presets)
                    Refresh()
                end
            end)
        end
    end
    local function Delete()
        if chosen then
            win.Ask(T('Delete the preset "%s"?', Title(presets[chosen])), function()
                table.remove(presets, chosen)
                faf.Keep(presets)
                Choose(false)
            end)
        end
    end

    local function Fill(opened)
        win, current = opened, opened
        nodes = win.nodes
        local OnDestroy = win.root.OnDestroy
        win.root.OnDestroy = function(self)
            if current == win then
                current = false
            end
            OnDestroy(self)
        end
        win.Buttons({ { 'delete', LOC('<LOC _Delete>Delete'), 'danger', Delete }, { 'rename', T('Rename'), 'secondary', Rename } }, {
            { 'create', LOC('<LOC _Create>Create'), 'secondary', Create }, { 'keep', LOC('<LOC _Save>Save'), 'secondary', Keep },
            { 'load', LOC('<LOC uisaveload_0001>Load'), 'primary', Load, 140 } })
        Refresh()
        LOG('PRESETS: open (menus), ' .. table.getn(presets) .. ' presets')
    end

    MenuWindow.Open(over, {
        fill = Fill,
        name = 'lobby presets', title = LOC('<LOC tooltipui0694>Lobby Presets'), width = 860, height = Widgets.DialogHeight(600),
        onEnter = Load,
        onKey = function(code)
            if code == MenuWindow.Delete then
                Delete()
                return true
            end
            return MenuWindow.ArrowKey(nodes.list, code, function(row) Choose(row.key) end)
        end,
        children = {
            { 'list', id = 'list', at = { left = Edge, top = 62, width = 270, bottom = 74 },
                columns = { { Mark('Name'), 1, function(row) return row.name end } },
                onPick = function(row, _, double)
                    Choose(row.key)
                    if double then
                        Load()
                    end
                end,
                opts = { sort = false } },
            { 'list', id = 'lines', at = { rightOf = { 'list', 18 }, right = Edge, top = 62, bottom = 74 },
                columns = {
                    { Mark('Setting'), 0.55, function(line) return line.title end, C.muted },
                    { Mark('Value'), 0.45, function(line) return line.value end },
                },
                opts = { sort = false, rowHeight = 26 } },
            { 'paragraph', id = 'about', size = 14, color = C.muted, maxLines = 16,
                at = { rightOf = { 'list', 30 }, right = Edge + 12, top = 96 } },
        },
    })
    return win.root
end
