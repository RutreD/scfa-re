-- Reviews of a map or a mod from FAF's vault, over the launcher: every version's reviews (FAF's API,
-- /data/<map|mod>/<id>/versions with the reviews and their players), newest first, with the average; and the signed-in
-- player's own review (a score of 1 to 5 and a text) written, changed or taken off (FafLibrary_SaveReview and
-- FafLibrary_DeleteReview, on the latest version, as the FAF client writes them).

local UI = import('/scfa/modules/lua/ui/core/ui.lua')
local Theme = import('/scfa/modules/lua/ui/launcher/theme.lua')
local Lang = import('/scfa/modules/lua/ui/launcher/lang.lua')
local T = Lang.T
EngineSays = Lang.EngineSays
local N = Lang.N
local Widgets = import('/scfa/modules/lua/ui/launcher/widgets.lua')
local C = Theme.Colors
local Scale = Theme.Scale

local current = false

local function Store(doc)
    local store = {}
    for _, list in { doc and doc.data or {}, doc and doc.included or {} } do
        for _, resource in list do
            if type(resource) == 'table' and resource.type and resource.id then
                store[resource.type .. ':' .. resource.id] = resource
            end
        end
    end
    return store
end

local function Rel(store, resource, name)
    local link = resource and resource.relationships and resource.relationships[name]
    local data = link and link.data
    if type(data) ~= 'table' then
        return nil
    end
    if data.type then
        return store[data.type .. ':' .. data.id] or { id = data.id, type = data.type }
    end
    local list = {}
    for _, item in data do
        table.insert(list, store[item.type .. ':' .. item.id] or { id = item.id, type = item.type })
    end
    return list
end

local function Attr(resource, name)
    return resource and resource.attributes and resource.attributes[name]
end

local function MyId(launcher)
    local login = (launcher.lastStatus or {}).login
    local me = login and login ~= '' and rawget(_G, 'FafOnline_Player') and FafOnline_Player(login)
    return me and me.id or nil
end

--- Opens the reviews of `subject` = {kind = 'map' or 'mod', id = FAF's id, name}.
function Open(launcher, subject)
    if current then
        current.cover:Destroy()
        current = false
    end
    local view = { launcher = launcher, subject = subject, jobs = {}, score = 0 }
    current = view

    -- The dialog as a table (ui.lua): the title and summary at the top, your review along the bottom (the score, the
    -- text, Save and Delete, the status under them), the reviews in between.
    local x = 26
    local children = {
        { 'title', id = 'title', text = T('Reviews: %s', tostring(subject.name or subject.id)), size = 18, color = C.text,
            at = { left = x + (subject.icon and 36 or 0), top = 22 } },
        { 'custom', make = function(panel)
            if subject.icon then
                local icon = Widgets.Thumbnail(panel, 28, function() return panel.Left() + Scale(x) end,
                    function() return panel.Top() + Scale(19) end)
                icon:ShowPath(subject.icon)
            end
        end },
        { 'label', id = 'summary', text = '', style = 'muted', at = { alignLeft = 'title', below = { 'title', 8 } } },
        { 'button', label = '', kind = 'ghost', icon = 'close', width = 40, at = { right = 16, top = 16 },
            onClick = function() view:Close() end },
        { 'text', id = 'status', size = 12, color = C.subtle, at = { alignLeft = 'title', right = x, bottom = 16 } },
        -- placed by its top: the field keeps its own height (Theme.TextField)
        { 'field', id = 'text', width = 560, hint = T('What you think of it (optional)'), icon = 'edit', maxChars = 2000,
            at = { alignLeft = 'title', topAbove = { 'status', 10 + 34 } } },
        { 'button', id = 'save', label = T('Save review'), kind = 'primary', icon = 'check', width = 150,
            at = { rightOf = { 'text', 10 }, alignTop = 'text' }, onClick = function() view:Save() end },
        { 'button', id = 'delete', label = T('Delete'), kind = 'secondary', icon = 'trash', width = 120,
            at = { rightOf = { 'save', 10 }, alignTop = 'text' }, onClick = function() view:Delete() end },
        { 'label', id = 'yours', text = Theme.Upper(T('Your review')), size = 10, color = C.accent, bold = true,
            at = { alignLeft = 'title', centerYOn = 's1' } },
    }
    for score = 1, 5 do
        local value = score
        table.insert(children, { 'custom', id = 's' .. score, make = function(panel)
            local choice = Theme.Choice(panel, N(value, '%d star', '%d stars'), 96, function()
                view.score = value
                view:Paint()
            end)
            choice.score = value
            return choice
        end, at = { rightOf = score == 1 and { 'yours', 16 } or { 's' .. (score - 1), 6 }, bottomAbove = { 'text', 10 } } })
    end
    table.insert(children, { 'rule', id = 'line', at = { left = x, right = x, bottomAbove = { 's1', 14 } } })
    table.insert(children, { 'document', id = 'document',
        at = { alignLeft = 'title', right = 16, below = { 'summary', 16 }, bottomAbove = { 'line', 10 } } })

    local cover, dialog = UI.Dialog(launcher.root, { width = 900, height = Widgets.DialogHeight(680), children = children })
    local nodes = dialog.nodes
    view.cover = cover
    cover.Close = function() view:Close() end
    view.summary = nodes.summary
    view.status = nodes.status
    view.text = nodes.text
    view.save = nodes.save
    view.delete = nodes.delete
    view.document = nodes.document
    view.scores = { nodes.s1, nodes.s2, nodes.s3, nodes.s4, nodes.s5 }

    ----------------------------------------------------------------------------------------------------------------

    function view:Load()
        if not rawget(_G, 'FafLibrary_Api') then
            self.failure = T('This build has no FAF API access.')
            return
        end
        local id, why = FafLibrary_Api('/data/' .. subject.kind .. '/' .. subject.id .. '/versions', {
            include = 'reviews,reviews.player', ['page[size]'] = '100' })
        if not id then
            self.failure = EngineSays(why)
            return
        end
        self.reviews = nil
        self.jobs.load = { id = id, done = function(doc)
            local store = Store(doc)
            local reviews = {}
            local latest, latestNumber = nil, -1
            for _, version in (doc.data or {}) do
                local number = tonumber(Attr(version, 'version')) or 0
                if number > latestNumber then
                    latest, latestNumber = version.id, number
                end
                for _, review in (Rel(store, version, 'reviews') or {}) do
                    if review.attributes then
                        local player = Rel(store, review, 'player')
                        table.insert(reviews, { id = review.id, score = tonumber(Attr(review, 'score')) or 0,
                            text = Attr(review, 'text') or '', player = player and player.id,
                            login = player and Attr(player, 'login') or '?', version = number,
                            time = Attr(review, 'updateTime') or Attr(review, 'createTime') or '' })
                    end
                end
            end
            table.sort(reviews, function(a, b) return tostring(a.time) > tostring(b.time) end)
            view.reviews = reviews
            view.latest = latest
            view.latestNumber = latestNumber
            -- The player's own review fills the editor once.
            local me = MyId(launcher)
            view.mine = nil
            for _, review in reviews do
                if me and review.player == me then
                    view.mine = review
                end
            end
            if view.mine and not view.edited then
                view.score = view.mine.score
                view.text.edit:SetText(view.mine.text)
            end
            view:Show()
        end }
    end

    function view:Show()
        local blocks = {}
        for _, review in (self.reviews or {}) do
            local when = rawget(_G, 'FafLibrary_LocalTime') and FafLibrary_LocalTime(review.time) or review.time
            table.insert(blocks, { style = 'h3', text = review.login .. '   ' .. review.score .. ' / 5   -   ' ..
                T('version %s', review.version) .. '   -   ' .. string.sub(tostring(when), 1, 16) })
            if review.text ~= '' then
                table.insert(blocks, { style = 'text', text = review.text })
            end
            table.insert(blocks, { style = 'gap', text = '' })
        end
        if self.reviews and table.getn(self.reviews) == 0 then
            blocks = { { style = 'text', text = T('No reviews yet: yours can be the first.') } }
        end
        self.document:SetBlocks(blocks)
        self:Paint()
    end

    function view:Save()
        local me = MyId(launcher)
        if self.score < 1 then
            self.statusText = T('Choose a score of 1 to 5 stars first.')
        elseif not rawget(_G, 'FafLibrary_SaveReview') then
            self.statusText = T("This build can't write reviews.")
        else
            local id, why = FafLibrary_SaveReview({ kind = subject.kind, subject = self.mine and '' or self.latest,
                review = self.mine and self.mine.id or '', player = me or '', score = self.score,
                text = self.text.edit:GetText() or '' })
            if id then
                self.statusText = T('Saving your review...')
                self.jobs.save = { id = id, done = function()
                    view.statusText = T('Your review is saved.')
                    view.edited = false
                    view:Load()
                end }
            else
                self.statusText = T('Not saved: %s', EngineSays(why))
            end
        end
        self:Paint()
    end

    function view:Delete()
        if not self.mine or not rawget(_G, 'FafLibrary_DeleteReview') then
            return
        end
        local id, why = FafLibrary_DeleteReview({ kind = subject.kind, review = self.mine.id })
        if id then
            self.statusText = T('Taking your review off...')
            self.jobs.delete = { id = id, done = function()
                view.statusText = T('Your review is taken off.')
                view.score = 0
                view.text.edit:SetText('')
                view.edited = false
                view:Load()
            end }
        else
            self.statusText = T('Not deleted: %s', EngineSays(why))
        end
        self:Paint()
    end

    function view:Poll()
        for key, job in self.jobs do
            local state = FafLibrary_Job(job.id)
            if not state or state.state ~= 'working' then
                self.jobs[key] = nil
                if state and state.state == 'done' then
                    local ok, err = pcall(job.done, state.data or {})
                    if not ok then
                        WARN('LAUNCHER: reviews: ' .. tostring(err))
                    end
                elseif key == 'load' then
                    self.failure = (state and state.message ~= '' and EngineSays(state.message)) or T("FAF's API didn't answer.")
                else
                    self.statusText = (state and state.message ~= '' and EngineSays(state.message)) or T("FAF's API didn't answer.")
                end
                self:Paint()
                break
            end
        end
    end

    function view:Paint()
        local reviews = self.reviews
        local count = reviews and table.getn(reviews) or 0
        local sum = 0
        for _, review in (reviews or {}) do
            sum = sum + review.score
        end
        Theme.SetText(self.summary, self.failure and T("The reviews didn't load: %s", self.failure) or
            (not reviews and T('Asking FAF for the reviews...')) or
            (count == 0 and T('No reviews yet.')) or
            (T('%.1f of 5', sum / count) .. ' ' .. N(count, 'from %d review', 'from %d reviews') ..
                (self.latestNumber and self.latestNumber >= 0 and ('   -   ' .. T('latest version %s', self.latestNumber))
                or '')))
        Theme.SetColor(self.summary, self.failure and C.bad or C.muted)
        for _, choice in self.scores do
            choice.selected = choice.score == self.score
            choice:Paint(false)
        end
        local signedIn = (launcher.lastStatus or {}).lobby == 'signedin' and MyId(launcher) ~= nil
        local busy = self.jobs.save ~= nil or self.jobs.delete ~= nil
        self.save:SetLabel(self.mine and T('Update review') or T('Save review'))
        self.save:SetEnabled(signedIn and not busy and reviews ~= nil and (self.mine ~= nil or self.latest ~= nil))
        self.delete:SetEnabled(signedIn and not busy and self.mine ~= nil)
        Theme.SetVisible(self.delete, self.mine ~= nil)
        Theme.SetText(self.status, self.statusText or (signedIn and (self.mine and T('You reviewed it: change it here.')
            or '') or T('Connect to FAF to write a review.')))
    end

    function view:Close()
        if current == view then
            current = false
        end
        cover:Destroy()
    end

    cover:SetNeedsFrameUpdate(true)
    cover.OnFrame = function(self, delta)
        view:Poll()
    end
    view.text:OnChange(function() view.edited = true end)
    view:Load()
    view:Paint()
    return view
end

--- The reviews on screen (tests), or false.
function Current()
    return current
end
