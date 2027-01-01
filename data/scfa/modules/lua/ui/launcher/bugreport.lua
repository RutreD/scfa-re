-- Report a bug, over the launcher: what went wrong in the player's words, and by itself the logs, the last crash
-- reports with their dumps and the system (FafLibrary_SendBugReport, src/moho/app/BugReport.h), to this engine's
-- developers. No account is needed. A report that can't be sent stays as a file the player can pass on by hand.
-- After a crash the next start offers one (OfferCrash), or sends it with the way back into a match that still runs
-- (returnmatch.lua). What was typed stays when the dialog closes unsent.

local LayoutHelpers = import('/lua/maui/layouthelpers.lua')
local Group = import('/lua/maui/group.lua').Group
local Prefs = import('/lua/user/prefs.lua')
local Theme = import('/scfa/modules/lua/ui/launcher/theme.lua')
local Lang = import('/scfa/modules/lua/ui/launcher/lang.lua')
local T = Lang.T
EngineSays = Lang.EngineSays
local N = Lang.N
local Widgets = import('/scfa/modules/lua/ui/launcher/widgets.lua')
local C = Theme.Colors
local Scale = Theme.Scale

local kMaxText = 2000
local kMaxContact = 100
local current = false
local draft = { what = '', contact = '' }
local sending = false -- the report on its way, {id=, crash=}: it goes on when the dialog closes

-- Notes that this crash was asked about, on the disk at once: the next run may crash too.
function MarkOffered(crash)
    Prefs.SetToCurrentProfile('scfa_bug_crash_offered', crash)
    if rawget(_G, 'SavePreferences') then
        SavePreferences()
    end
end

local function Trim(text)
    return (string.gsub(string.gsub(text or '', '^%s+', ''), '%s+$', ''))
end

--- Whether this engine can take a bug report at all.
function Available()
    return rawget(_G, 'FafLibrary_SendBugReport') ~= nil and rawget(_G, 'FafLibrary_BugReportInfo') ~= nil
end

--- '20261221_101908' as '2026-12-21 10:19'.
function CrashTime(stamp)
    return (string.gsub(stamp or '', '^(%d%d%d%d)(%d%d)(%d%d)_(%d%d)(%d%d)%d%d$', '%1-%2-%3 %4:%5'))
end

--- What is attached, in a line: '2 crash files, 3 logs, 1.4 MB' (before it is packed).
function FilesLine(files)
    local crashes, logs, bytes = 0, 1, 0 -- this run's log always goes along
    for _, file in files do
        if string.sub(file.name, 1, 6) == 'crash/' then
            crashes = crashes + 1
        else
            logs = logs + 1
        end
        bytes = bytes + file.size
    end
    local parts = {}
    if crashes > 0 then
        table.insert(parts, N(crashes, '%d crash file', '%d crash files'))
    end
    table.insert(parts, N(logs, '%d log', '%d logs'))
    table.insert(parts, import('/scfa/modules/lua/ui/launcher/downloads.lua').Bytes(bytes))
    return table.concat(parts, ', ')
end

--- Whether there is enough to send: some words, or a crash whose files go along.
function Ready(what, attach, crash)
    return Trim(what) ~= '' or (attach and crash ~= '') and true or false
end

-- The end of `job`: 'sent' and its number, 'saved', or 'failed', why and whether the file is here; nil until then.
local function Result(job)
    local state = FafLibrary_Job(job.id)
    if state and state.state == 'working' then
        return nil
    end
    sending = false
    if state and state.state == 'done' then
        local data = state.data or {}
        draft.what = ''
        if job.crash ~= '' then
            MarkOffered(job.crash)
        end
        LOG('LAUNCHER: bug report: ' .. (data.sent and 'sent, number ' .. tostring(data.number) or 'saved, not sent'))
        return data.sent and 'sent' or 'saved', tostring(data.number)
    end
    local why = state and state.message or ''
    if why == '' or why == 'no answer' then
        why = T('no answer')
    end
    LOG('LAUNCHER: bug report: not sent: ' .. why)
    return 'failed', EngineSays(why), state and state.path ~= '' and state.path ~= nil or false
end

-- A dialog closed before its report was through: a notice says how it went, unless the dialog is open again by then.
local function Follow(job)
    ForkThread(function()
        while sending == job do
            local result, detail
            if not current then
                result, detail = Result(job)
            end
            local launcher = result and import('/scfa/modules/lua/ui/launcher/launcher.lua').Current()
            -- A match that loads meanwhile takes the launcher off the screen: the log alone says how it went then.
            if launcher and launcher.notify and not IsDestroyed(launcher.root) then
                if result == 'failed' then
                    launcher.notify:Add('crash', T('The bug report wasn\'t sent'), T('Click to try again.'), function()
                        Open(launcher)
                    end)
                elseif result == 'sent' then
                    launcher.notify:Add('crash', T('The bug report is sent'), T('Its number is %s.', detail))
                end
            end
            WaitSeconds(0.5)
        end
    end)
end

--- Opens the dialog.
function Open(launcher)
    if current then
        current:Close()
    end
    local info = FafLibrary_BugReportInfo()
    local cover = Widgets.Modal(launcher.root, 760, Widgets.DialogHeight(info.crash ~= '' and 500 or 470))
    local panel = cover.panel
    local view = { cover = cover, info = info, job = sending }
    current = view
    cover.Close = function() view:Close() end

    local x = 26
    local title = Theme.Title(panel, T('Report a bug'), 18, C.text)
    LayoutHelpers.AtLeftTopIn(title, panel, x, 22)
    local close = Theme.Button(panel, '', function() view:Close() end, 'ghost', { icon = 'close', width = 40 })
    LayoutHelpers.AtRightTopIn(close, panel, 16, 16)

    local form = Group(panel)
    form.Left:Set(title.Left)
    form.Right:Set(function() return panel.Right() - Scale(x) end)
    form.Top:Set(function() return title.Bottom() + Scale(16) end)
    form.Bottom:Set(function() return panel.Bottom() - Scale(20) end)
    Theme.SizeFromEdges(form)
    form:DisableHitTest()

    local function Under(control, above, gap)
        control.Left:Set(form.Left)
        control.Top:Set(function() return above.Bottom() + Scale(gap) end)
    end

    local intro = Theme.Paragraph(form, 13, C.muted)
    intro.Left:Set(form.Left)
    intro.Right:Set(form.Right)
    intro.Top:Set(form.Top)
    intro:SetText(T("Goes to this engine's developers, not to FAF's moderators. A few words are enough, in any language."),
        C.muted)
    local last = intro
    if info.crash ~= '' then
        local crash = Theme.Paragraph(form, 13, C.gold)
        crash.Right:Set(form.Right)
        Under(crash, last, 8)
        crash:SetText(T('The game crashed on %s. The crash report goes along, so you can send this as it is.',
            CrashTime(info.crash)), C.gold)
        last = crash
    end

    local what = Theme.Text(form, Theme.Upper(T('What went wrong')), 10, C.accent, true)
    Under(what, last, 16)
    view.what = Theme.TextField(form, 708, T('What you did, and what happened'), 'edit', kMaxText)
    Under(view.what, what, 8)
    -- The whole text, wrapped, under the one-line field.
    view.preview = Theme.Paragraph(form, 12, C.text)
    view.preview.maxLines = Theme.Low() and 2 or 4
    view.preview.Right:Set(form.Right)
    Under(view.preview, view.what, 8)

    -- From the bottom up: the buttons, what is attached, the contact.
    view.send = Theme.Button(form, info.sends and T('Send bug report') or T('Save report'), function() view:Send() end,
        'primary', { icon = 'bug', width = 220 })
    view.send.Right:Set(form.Right)
    view.send.Bottom:Set(form.Bottom)
    view.other = Theme.Button(form, T('Cancel'), function() view:Other() end, 'secondary', { width = 170 })
    view.other.Right:Set(function() return view.send.Left() - Scale(10) end)
    view.other.Bottom:Set(form.Bottom)
    view.status = Theme.Paragraph(form, 12, C.subtle)
    view.status.maxLines = 3
    view.status.Left:Set(form.Left)
    view.status.Right:Set(function() return view.other.Left() - Scale(14) end)
    view.status.Bottom:Set(form.Bottom)
    view.status.Top:Set(function() return view.status.Bottom() - view.status.Height() end)

    local privacy = Theme.Paragraph(form, 12, C.subtle)
    privacy.Left:Set(form.Left)
    privacy.Right:Set(form.Right)
    privacy.Top:Set(function() return privacy.Bottom() - privacy.Height() end)
    privacy.Bottom:Set(function() return view.send.Top() - Scale(18) end)
    privacy:SetText(T('The logs name the players, maps and mods of your last games; a crash file holds a piece of the ' ..
        "game's memory. Your computer's user name is taken out."), C.subtle)
    view.attach = Theme.Checkbox(form, T('Attach the logs and the last crashes'), function() view:Paint() end)
    view.attach.Left:Set(form.Left)
    view.attach.Top:Set(function() return privacy.Top() - Scale(4) - view.attach.Height() end)
    view.attach:SetOn(true)
    view.files = Theme.Text(form, FilesLine(info.files or {}), 12, C.subtle)
    view.files.Left:Set(function() return view.attach.Right() + Scale(14) end)
    LayoutHelpers.AtVerticalCenterIn(view.files, view.attach)
    -- A phone has no folder to take a file from: its logs go through the system's share sheet.
    if rawget(_G, 'ScfaLogs_Share') then
        local share = Theme.Button(form, T('Share log'), function()
            local ok, why = ScfaLogs_Share()
            if not ok then
                WARN('LAUNCHER: the logs weren\'t shared: ' .. tostring(why))
            end
        end, 'ghost', { icon = 'upload' })
        share.Right:Set(form.Right)
        LayoutHelpers.AtVerticalCenterIn(share, view.attach)
    end
    view.contact = Theme.TextField(form, 340, T('Discord or e-mail, if you want an answer'), 'chat', kMaxContact)
    view.contact.Left:Set(form.Left)
    view.contact.Top:Set(function() return view.attach.Top() - Scale(10) - view.contact.Height() end)

    view.what.edit:SetText(draft.what)
    view.contact.edit:SetText(draft.contact)

    ----------------------------------------------------------------------------------------------------------------

    function view:Say(text, color)
        self.said, self.saidColor = text, color
        self:Paint()
    end

    function view:Send()
        if self.number then -- sent: the button copies the report's number
            if CopyToClipboard(self.number) then
                self:Say(T('Number %s copied.', self.number), C.good)
            end
            return
        end
        if self.job or not Ready(draft.what, self.attach.on, info.crash) then
            return
        end
        local status = launcher.lastStatus or {}
        local id, why = FafLibrary_SendBugReport({ what = Trim(draft.what), contact = Trim(draft.contact),
            player = status.signIn == 'signedin' and status.login or '', attach = self.attach.on })
        if not id then
            self:Say(T('Not sent: %s', EngineSays(why)), C.bad)
            return
        end
        LOG('LAUNCHER: bug report: sending')
        self.job = { id = id, crash = info.crash }
        sending = self.job
        self.saved = false
        self:Say(info.sends and T('Sending...') or T('Saving...'), C.muted)
    end

    --- The second button: the folder of a report that stayed here, else close.
    function view:Other()
        if self.saved and FafLibrary_ShowBugReports() then
            return
        end
        self:Close()
    end

    function view:Poll()
        if not self.job then
            return
        end
        local result, detail, kept = Result(self.job)
        if not result then
            return
        end
        self.job = false
        if result ~= 'failed' then
            self.done = true
            if result == 'sent' then
                self.number = detail
                self:Say(T('Thank you! The report is sent. Its number is %s, should you want to ask about it.',
                    self.number), C.good)
            else
                self.saved = true
                self:Say(T('Saved, not sent: the game was started with sending turned off.'), C.gold)
            end
            return
        end
        self.saved = kept
        -- A phone's player can't reach the file; Share log is beside the checkbox.
        self:Say(self.saved and not rawget(_G, 'ScfaLogs_Share') and T("Not sent (%s). The report is saved: try again, or give the file to the developers.",
            detail) or T('Not sent: %s', detail), C.bad)
    end

    function view:Paint()
        local long = self.what.edit:GetStringAdvance(draft.what) > self.what.edit.Width() - Scale(8)
        if self.shownText ~= draft.what or self.shownLong ~= long then
            self.shownText, self.shownLong = draft.what, long
            self.preview:SetText(long and draft.what or '', C.text)
        end
        Theme.SetColor(self.files, self.attach.on and C.muted or C.subtle)
        if self.number then
            self.send:SetLabel(T('Copy number'))
        elseif self.failedOnce or (self.saved and not self.done) then
            self.failedOnce = true
            self.send:SetLabel(T('Send again'))
        end
        local ready = Ready(draft.what, self.attach.on, info.crash)
        self.send:SetEnabled(self.number ~= nil or (not self.job and not self.done and ready))
        self.other:SetLabel(self.saved and not rawget(_G, 'ScfaLogs_Share') and T('Show the file') or
            (self.done and T('Close') or T('Cancel')))
        local text = self.said or (not ready and T('Write a few words about what went wrong.')) or ''
        if self.shownStatus ~= text then
            self.shownStatus = text
            self.status:SetText(text, self.said and self.saidColor or C.subtle)
        end
    end

    function view:Close()
        if current == view then
            current = false
        end
        if self.job then
            Follow(self.job)
        end
        cover:Destroy()
    end

    cover:SetNeedsFrameUpdate(true)
    cover.OnFrame = function(self, delta)
        view:Poll()
    end
    view.what:OnChange(function(text)
        draft.what = text or ''
        if not view.done and not view.job then
            view.said = nil
        end
        view:Paint()
    end)
    view.contact:OnChange(function(text)
        draft.contact = text or ''
    end)
    if view.job then
        view:Say(T('Sending...'), C.muted)
    end
    view:Paint()
    view.what.edit:AcquireFocus()
    return view
end

--- The crash of the last run that nobody was asked about yet (FafLibrary_BugReportInfo), or nil. The call also starts
--- keeping this run's log.
function CrashToOffer()
    if not Available() then
        return nil
    end
    local info = FafLibrary_BugReportInfo()
    if not info.offer or Prefs.GetFromCurrentProfile('scfa_bug_crash_offered') == info.crash then
        return nil
    end
    return info
end

--- Sends the report of that crash as it is, without the dialog; a notice says how it went.
function SendCrash(launcher, info)
    if sending then
        return false
    end
    local status = launcher.lastStatus or {}
    local id, why = FafLibrary_SendBugReport({ what = '', contact = '',
        player = status.signIn == 'signedin' and status.login or '', attach = true })
    if not id then
        LOG('LAUNCHER: bug report: not sent: ' .. tostring(why))
        return false
    end
    LOG('LAUNCHER: bug report: sending the crash of the match')
    sending = { id = id, crash = info.crash }
    Follow(sending)
    return true
end

--- After a crash, once for each: a notice that opens the report.
function OfferCrash(launcher)
    local info = CrashToOffer()
    if not info then
        return false
    end
    MarkOffered(info.crash)
    launcher.notify:Add('crash', T('The game crashed last time'), T('Send a report, so that it can be fixed.'), function()
        Open(launcher)
    end)
    return true
end

--- The dialog on screen (tests), or false.
function Current()
    return current
end
