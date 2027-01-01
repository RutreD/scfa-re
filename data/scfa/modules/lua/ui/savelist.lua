-- Added in our engine implementation (issue #1412): the saved games, missions or replays a window lists, without a
-- drawing: which there are, their order, and what a choice hands on. The battle's window (game/saveglass.lua) and the
-- menus' (launcher/savewindow.lua) both show this list. The engine's listing of the folder brings each file's date with
-- it: no file is asked for its own.

--- The saved games in `data` (what GetSpecialFiles returns): a list of { key, owner, name, stamp, date }. A file without
--- a record has no date and is the oldest.
function Collect(data)
    local list = {}
    for owner, names in data.files do
        for i, name in names do
            local record = data.info[owner] and data.info[owner][i]
            local t = record and record.WriteTime
            table.insert(list, { key = owner .. '/' .. name, owner = owner, name = name,
                stamp = record and record.TimeStamp or '', -- text of one length: its order is the time's
                date = t and string.format('%04d-%02d-%02d %02d:%02d', t.year, t.month, t.mday, t.hour, t.minute) or '' })
        end
    end
    return list
end

--- Sorts `list` by `field` ('name', 'owner' or 'stamp'); equal ones by their name, then owner.
function Sort(list, field, ascending)
    table.sort(list, function(a, b)
        local x, y = a[field], b[field]
        if field ~= 'stamp' then
            x, y = string.lower(x), string.lower(y)
        end
        if x == y then
            if a.name == b.name then
                return a.owner < b.owner
            end
            return a.name < b.name
        end
        if ascending then
            return x < y
        end
        return x > y
    end)
    return list
end

--- The list of one opening. `fileType` is the engine's ('SaveGame', 'CampaignSave' or 'Replay'), `me` the player's profile,
--- `io` { files(fileType), remove(owner, name, fileType) }: the engine's functions.
---   list              what is listed, in its order: Mine(true) lists the player's own, Mine(false) everybody's
---   SortBy(field, ascending)
---   picked            the chosen file, or false
---   Pick(entry, show) chooses it (false: none); show(name) puts its name into the field, which may cut a long one
---   Typed(text)       the field holds `text` now: a typed name chooses the player's own file of that name. Returns
---                     whether it was typed, and not put there by Pick
---   Chosen(text)      the record FAF's callback takes: of the chosen file, else of the name in the field
---   Remove(entry)     deletes the file and lists the folder again, as the system may have refused
function Model(fileType, me, io)
    local data, all
    local model = { mine = true, field = 'stamp', ascending = false, list = {}, picked = false }
    local function Mine(entry)
        return string.lower(entry.owner) == string.lower(me)
    end

    local function Fill()
        model.list = {}
        for _, entry in all do
            if not model.mine or Mine(entry) then
                table.insert(model.list, entry)
            end
        end
        Sort(model.list, model.field, model.ascending)
    end
    local function Read()
        data = io.files(fileType)
        all = Collect(data)
        Fill()
    end

    function model.Mine(on)
        on = on and true or false
        if on ~= model.mine then
            model.mine = on
            Fill()
        end
    end
    function model.SortBy(field, ascending)
        ascending = ascending and true or false
        if field ~= model.field or ascending ~= model.ascending then
            model.field, model.ascending = field, ascending
            Sort(model.list, field, ascending)
        end
    end
    local showing = false
    function model.Pick(entry, show)
        model.picked, showing = entry, true
        show(entry and entry.name or '')
        showing = false
    end
    function model.Typed(text)
        if showing then
            return false
        end
        model.picked = false
        for _, entry in all do
            if entry.name == text and Mine(entry) then
                model.picked = entry
                break
            end
        end
        return true
    end
    function model.Chosen(text)
        local picked = model.picked
        local owner, name = picked and picked.owner or me, picked and picked.name or text
        return { fspec = data.directory .. owner .. '/' .. name .. '.' .. data.extension, fname = name, profile = owner,
            type = fileType }
    end
    function model.Remove(entry)
        io.remove(entry.owner, entry.name, fileType)
        model.picked = false
        Read()
    end

    Read()
    return model
end

--- The engine's functions for Model.
function Engine()
    return { files = GetSpecialFiles, remove = RemoveSpecialFile }
end
