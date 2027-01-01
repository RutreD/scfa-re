-- Uploading a map or mod of the vault to FAF's vault (FafLibrary_Upload), over the launcher: what goes up and under
-- whose name, a map's ranked flag, then the upload with its outcome (FAF's own words when it refuses).

local LayoutHelpers = import('/lua/maui/layouthelpers.lua')
local Theme = import('/scfa/modules/lua/ui/launcher/theme.lua')
local T = import('/scfa/modules/lua/ui/launcher/lang.lua').T
EngineSays = import('/scfa/modules/lua/ui/launcher/lang.lua').EngineSays
local Widgets = import('/scfa/modules/lua/ui/launcher/widgets.lua')
local UI = import('/scfa/modules/lua/ui/core/ui.lua')
local C = Theme.Colors
local Scale = Theme.Scale

local current = false

--- Opens the upload of `subject` = {kind = 'map' or 'mod', folder = its folder in the vault, name}.
function Open(launcher, subject)
    if current then
        current.cover:Destroy()
        current = false
    end
    local status = launcher.lastStatus or {}
    local view = { subject = subject }
    current = view
    local x = 26
    local children = {
        { 'title', id = 'title', text = T("Upload to FAF's vault"), size = 18,
            at = { left = x + (subject.icon and 36 or 0), top = 22 } },
    }
    if subject.icon then
        table.insert(children, { 'custom', make = function(panel)
            local icon = Widgets.Thumbnail(panel, 28, function() return panel.Left() + Scale(x) end,
                function() return panel.Top() + Scale(19) end)
            icon:ShowPath(subject.icon)
        end })
    end
    local name, folder = tostring(subject.name or subject.folder), tostring(subject.folder)
    local login = status.login and status.login ~= '' and (', ' .. status.login) or ''
    table.insert(children, { 'paragraph', id = 'text', style = 'muted',
        text = subject.kind == 'map' and T('The map %s (folder %s) goes up under your FAF name%s, for every FAF ' ..
            'player to download. FAF checks it first and may refuse it, saying why.', name, folder, login) or
            T('The mod %s (folder %s) goes up under your FAF name%s, for every FAF player to download. FAF checks it ' ..
            'first and may refuse it, saying why.', name, folder, login),
        at = { alignLeft = 'title', right = x, below = 'title', gap = 14 } })
    if subject.kind == 'map' then
        table.insert(children, { 'custom', id = 'ranked', make = function(panel)
            return Theme.Checkbox(panel, T('Ranked: games on it count for the ratings'), function() end)
        end, at = { alignLeft = 'title', below = 'text', gap = 14 } })
    end
    table.insert(children, { 'text', id = 'status', size = 12, color = C.subtle,
        at = { alignLeft = 'title', right = x, bottom = 70 } })
    table.insert(children, { 'button', id = 'upload', label = T('Upload'), kind = 'primary', icon = 'upload', width = 160,
        at = { right = x, bottom = 18 }, onClick = function() view:Upload() end })
    table.insert(children, { 'button', id = 'close', label = T('Cancel'), kind = 'secondary', width = 130,
        at = { leftOf = 'upload', gap = 10, alignTop = 'upload' }, onClick = function() view:Close() end })
    local cover, dialog = UI.Dialog(launcher.root, { width = 620, height = 300, children = children })
    view.cover = cover
    cover.Close = function() view:Close() end
    local n = dialog.nodes
    view.ranked, view.status, view.upload, view.close = n.ranked, n.status, n.upload, n.close
    if view.ranked then
        view.ranked:SetOn(true)
    end

    function view:Upload()
        if not rawget(_G, 'FafLibrary_Upload') then
            self.statusText = T("This build can't upload.")
            self.failed = true
        else
            local id, why = FafLibrary_Upload({ kind = subject.kind, folder = subject.folder,
                ranked = self.ranked and self.ranked.on or false })
            if id then
                self.job = id
                self.statusText = T('Uploading...')
                LOG('LAUNCHER: uploading the ' .. subject.kind .. ' ' .. subject.folder)
            else
                self.statusText = T('Not uploaded: %s', EngineSays(why))
                self.failed = true
            end
        end
        self:Paint()
    end

    function view:Poll()
        if not self.job then
            return
        end
        local state = FafLibrary_Job(self.job)
        if state and state.state == 'working' then
            if state.total and state.total > 0 then
                self.statusText = T('Uploading %.1f MB...', state.total / 1048576)
            end
        else
            self.job = nil
            self.done = state and state.state == 'done'
            self.statusText = self.done and T("Uploaded: FAF's vault has %s now.", tostring(subject.name or subject.folder))
                or T('Not uploaded: %s', EngineSays(state and state.message or T('no answer')))
            self.failed = not self.done
            LOG('LAUNCHER: upload of ' .. subject.folder .. ': ' .. self.statusText)
        end
        self:Paint()
    end

    function view:Paint()
        local signedIn = (launcher.lastStatus or {}).lobby == 'signedin'
        Theme.SetText(self.status, self.statusText or (signedIn and '' or T('Connect to FAF to upload.')))
        Theme.SetColor(self.status, (self.statusText and self.failed) and C.bad or
            (self.done and C.good or C.subtle))
        self.upload:SetEnabled(signedIn and not self.job and not self.done)
        self.close:SetLabel(self.done and T('Close') or T('Cancel'))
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
    view:Paint()
    return view
end

function Current()
    return current
end
