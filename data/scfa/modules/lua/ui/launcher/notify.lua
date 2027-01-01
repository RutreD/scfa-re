-- The launcher's notifications: what happened while the player looked elsewhere, as a toast in the bottom right
-- corner for a few seconds and in the bell's list in the top bar (its count the ones not seen yet). From: friends
-- coming online and going offline (FAF's lobby), private messages and lines that name the player in FAF's chat, and
-- a match found in the matchmaker. A toast or a list entry does what it is about: the conversation, the channel, the
-- matchmaking page, the friend in Contacts. Each source starts from what is there when the launcher comes up, so
-- nothing old shows.

local LayoutHelpers = import('/lua/maui/layouthelpers.lua')
local Group = import('/lua/maui/group.lua').Group
local Prefs = import('/lua/user/prefs.lua')
local Theme = import('/scfa/modules/lua/ui/launcher/theme.lua')
local T = import('/scfa/modules/lua/ui/launcher/lang.lua').T
local Bytes = import('/scfa/modules/lua/ui/launcher/downloads.lua').Bytes
local Servers = import('/scfa/modules/lua/ui/launcher/servers.lua')
local Widgets = import('/scfa/modules/lua/ui/launcher/widgets.lua')
local C = Theme.Colors
local Scale = Theme.Scale

local kToastSeconds = 6
local kMaxToasts = 3
local kKeep = 30
-- A match found: how often its chime plays, and the seconds from one to the next. The match starts by itself, and a
-- player who waited a while for it looks elsewhere.
local kMatchChimes = 3
local kChimeSeconds = 1.5
-- The notices worth a Windows notification while another app is in front: the ones the player answers. Update and
-- game-file notices stay in the launcher; their text can hold file names and error details.
local kDesktopKinds = { match = true, party = true, message = true, mention = true, friend = true, room = true,
    phone = true }

local Notifier = {}
Notifier.__index = Notifier

local noticeSettings = {
    friend = 'scfa_menu_friend_notices',
    message = 'scfa_menu_message_notices',
    mention = 'scfa_menu_message_notices',
    party = 'scfa_menu_party_notices',
}

local function Enabled(key)
    return not Prefs.GetOption or Prefs.GetOption(key) ~= false
end

--- One notice: kind ('friend', 'message', 'mention', 'match', 'party', 'discord', and 'room' for who joined or left the
--- lobby under the main menu, roomalerts.lua), title, text, and what a click does.
--- Filtered after polling, so turning a category back on does not replay old events; match and Discord notices
--- follow only the shared pop-up setting.
function Notifier:Add(kind, title, text, action)
    local setting = noticeSettings[kind]
    if setting and not Enabled(setting) then
        return
    end
    local notice = { kind = kind, title = title, text = text or '', action = action, at = GetSystemTimeSeconds() }
    table.insert(self.notices, 1, notice)
    while table.getn(self.notices) > kKeep do
        table.remove(self.notices)
    end
    self.unseen = self.unseen + 1
    if kDesktopKinds[kind] and rawget(_G, 'FafOnline_DesktopNotice')
        and (not Prefs.GetOption or Prefs.GetOption('scfa_menu_desktop') ~= false) then
        -- The Windows notification history can be visible on the lock screen.
        local body = notice.text
        if kind == 'message' or kind == 'mention' then
            body = T('Open the game to read the message.')
        end
        FafOnline_DesktopNotice('scfa-re - ' .. title, body)
    end
    LOG('LAUNCHER: notice: ' .. kind .. ': ' .. title .. (text and text ~= '' and (' - ' .. text) or ''))
    if Enabled('scfa_menu_toasts') then
        self:Toast(notice)
    end
    self:PaintBell()
end

function Notifier:Act(notice)
    if notice and notice.action then
        local ok, why = pcall(notice.action)
        if not ok then
            WARN('LAUNCHER: notice: ' .. tostring(why))
        end
    end
end

------------------------------------------------------------------------------------------------------------------------
-- Toasts.

function Notifier:Toast(notice)
    local root = self.launcher.root
    if not root then
        return
    end
    local toast = Theme.Panel(root, Theme.Solid(), C.lineStrong, 'pop')
    Theme.Brackets(toast, C.accent)
    toast.Depth:Set(function() return root.Depth() + 300 end)
    local width = math.min(Scale(440), root.Width() - Scale(48))
    toast.Width:Set(width)
    toast.Right:Set(function() return root.Right() - Scale(24) end)
    toast.Left:Set(function() return toast.Right() - width end)
    toast.Top:Set(0)
    toast.Bottom:Set(Scale(74))
    local icons = { friend = 'users', room = 'users', message = 'chat', mention = 'chat', match = 'play',
        discord = 'chat', crash = 'bug' }
    local icon = Theme.Icon(toast, icons[notice.kind] or 'bell', 20, C.accent)
    LayoutHelpers.AtLeftTopIn(icon, toast, 14, 14)
    local closeHit = Group(toast)
    LayoutHelpers.SetDimensions(closeHit, 26, 26)
    LayoutHelpers.AtRightTopIn(closeHit, toast, 6, 6)
    closeHit.Depth:Set(function() return toast.Depth() + 35 end)
    local closeIcon = Theme.Icon(closeHit, 'close', 14, C.subtle, 2.2)
    LayoutHelpers.AtCenterIn(closeIcon, closeHit)
    local title = Theme.Cell(toast, 14, C.text, true)
    title.Left:Set(function() return icon.Right() + Scale(12) end)
    title.Right:Set(function() return closeHit.Left() - Scale(6) end)
    title.Top:Set(function() return toast.Top() + Scale(12) end)
    Theme.SetText(title, notice.title)
    local text = Theme.Paragraph(toast, 12, C.muted)
    text.maxLines = 3
    text.Left:Set(title.Left)
    text.Right:Set(function() return toast.Right() - Scale(14) end)
    text.Top:Set(function() return title.Bottom() + Scale(6) end)
    text:SetText(notice.text or '', C.muted)
    local hasBody = (notice.text or '') ~= ''
    toast.boxHeight = hasBody and math.max(Scale(72), Scale(12 + 18 + 6 + 14) + text.Height()) or Scale(52)
    local notifier = self
    closeHit.HandleEvent = function(control, event)
        if event.Type == 'MouseEnter' then
            closeIcon:SetIcon('close', C.text)
            return true
        elseif event.Type == 'MouseExit' then
            closeIcon:SetIcon('close', C.subtle)
            return true
        elseif event.Type == 'ButtonPress' and event.Modifiers.Left then
            Theme.ClickSound()
            toast.ends = 0
            notifier:ExpireToasts()
            return true
        end
        return false
    end
    Theme.HitArea(toast, function(control, event)
        if event.Type == 'ButtonPress' and event.Modifiers.Left then
            Theme.ClickSound()
            notifier:Act(notice)
            toast.ends = 0
            notifier:ExpireToasts()
            return true
        end
        return false
    end)
    toast.ends = GetSystemTimeSeconds() + kToastSeconds
    toast.kind = notice.kind
    table.insert(self.toasts, 1, toast)
    import('/scfa/modules/lua/ui/launcher/anim.lua').FadeIn(toast, 0.2)
    while table.getn(self.toasts) > kMaxToasts do
        table.remove(self.toasts):Destroy()
    end
    self:PlaceToasts()
end

function Notifier:PlaceToasts()
    local root = self.launcher.root
    local offset = Scale(46)
    for _, toast in self.toasts do
        local bottomOffset = offset
        local boxH = toast.boxHeight or Scale(74)
        toast.Top:Set(function() return root.Bottom() - bottomOffset - boxH end)
        toast.Height:Set(boxH)
        toast.Bottom:Set(function() return root.Bottom() - bottomOffset end)
        offset = offset + boxH + Scale(10)
    end
end

--- Whether a notice of this kind is on screen.
function Notifier:Shows(kind)
    for _, toast in self.toasts do
        if toast.kind == kind then
            return true
        end
    end
    return false
end

function Notifier:ExpireToasts()
    local now = GetSystemTimeSeconds()
    local kept = {}
    for _, toast in self.toasts do
        if toast.ends <= now then
            -- Fades out, then goes (anim.lua; at once with Reduce motion).
            local gone = toast
            import('/scfa/modules/lua/ui/launcher/anim.lua').Run(gone, 0.25, function(t)
                gone:SetAlpha(1 - t, true)
            end, function()
                gone:Destroy()
            end)
        else
            table.insert(kept, toast)
        end
    end
    if table.getn(kept) ~= table.getn(self.toasts) then
        self.toasts = kept
        self:PlaceToasts()
    end
end

------------------------------------------------------------------------------------------------------------------------
-- The bell.

function Notifier:PaintBell()
    local bell = self.bell
    if not bell then
        return
    end
    Theme.SetText(self.badge, self.unseen > 9 and '9+' or tostring(self.unseen))
    Theme.SetVisible(self.badgeBack, self.unseen > 0)
    Theme.SetVisible(self.badge, self.unseen > 0)
end

--- The bell's list under it: the latest notices (a click acts), and Clear.
function Notifier:OpenList()
    self.unseen = 0
    self:PaintBell()
    local items = {}
    for _, notice in self.notices do
        table.insert(items, { notice.title .. (notice.text ~= '' and ('  -  ' .. notice.text) or ''), notice = notice })
    end
    if table.getn(items) == 0 then
        table.insert(items, { T('Nothing new.'), color = C.subtle })
    else
        table.insert(items, { T('Clear the list'), clear = true, color = C.subtle })
    end
    local notifier = self
    self.list = Widgets.Dropdown(self.bell, items, function(item)
        if item.clear then
            notifier.notices = {}
        elseif item.notice then
            notifier:Act(item.notice)
        end
    end, { width = 460, maxRows = 12 })
end

--- The bell goes into the top bar's utilities (launcher.lua makes it as a tab without a page).
function Notifier:AttachBell(item)
    self.bell = item
    self.badgeBack = Theme.Rect(item, C.bad)
    LayoutHelpers.SetDimensions(self.badgeBack, 18, 14)
    self.badgeBack.Right:Set(function() return item.Right() - Scale(6) end)
    self.badgeBack.Top:Set(function() return item.Top() + Scale(14) end)
    self.badgeBack:DisableHitTest()
    self.badge = Theme.Text(item, '', 10, C.text, true)
    LayoutHelpers.AtCenterIn(self.badge, self.badgeBack)
    self.badge:DisableHitTest()
    self:PaintBell()
end

------------------------------------------------------------------------------------------------------------------------
-- The sources.

function Notifier:PollFriends()
    if not rawget(_G, 'FafOnline_Contacts') then
        return
    end
    -- The social IDs can arrive before player_info. Until the roster arrives,
    -- an absent player has unknown presence. FAF includes our own login in
    -- player_info even when nobody else is online.
    if not self.friends and rawget(_G, 'FafOnline_Players') then
        local _, total = FafOnline_Players('', 1)
        if total == 0 then return end
    end
    local contacts = FafOnline_Contacts()
    local online = {}
    for _, item in (contacts.friends or {}) do
        online[item.id] = item.online and (item.login or true) or false
    end
    if self.friends then
        for id, now in online do
            local before = self.friends[id]
            if now and not before and before ~= nil then
                local login = type(now) == 'string' and now or T('player %s', id)
                self:Add('friend', T('%s is online', login), T('Your friend came online.'), function()
                    self.launcher:ShowPage('contacts')
                end)
            elseif not now and before then
                local login = type(before) == 'string' and before or T('player %s', id)
                self:Add('friend', T('%s went offline', login), '', function()
                    self.launcher:ShowPage('contacts')
                end)
            end
        end
    end
    self.friends = online
end

function Notifier:PollChat()
    if not rawget(_G, 'FafChat_Status') then
        return
    end
    local status = FafChat_Status()
    if status.state ~= 'joined' then
        if self.chatStarted then
            self.chatStarted = false
            self.chatSeen = {}
        end
        return
    end
    local nick = string.lower(status.nick or '')
    local launcher = self.launcher
    -- The channels there at the first look start from their end; one that comes later (a private message opens its
    -- conversation) from its first line.
    local starting = not self.chatStarted
    self.chatStarted = true
    for _, channel in (status.channels or {}) do
        local got = FafChat_Lines(channel, self.chatSeen[channel] or 0)
        local first = starting and self.chatSeen[channel] == nil
        self.chatSeen[channel] = got.total or 0
        if not first then
            local private = string.sub(channel, 1, 1) ~= '#' and string.sub(channel, 1, 1) ~= '&'
            local chatView = launcher.chatView
            local looking = launcher.page == 'chat' and chatView and chatView.channel == channel
            for _, line in (got.lines or {}) do
                if not line.self and not line.history and not line.event and not looking then
                    local text = line.text or ''
                    local named = nick ~= '' and string.find(' ' .. string.lower(text) .. ' ', '[^%w_]' ..
                        string.gsub(nick, '([%^%$%(%)%%%.%[%]%*%+%-%?])', '%%%1') .. '[^%w_]')
                    if private or named then
                        local target = channel
                        self:Add(private and 'message' or 'mention', private and T('Message from %s', line.from) or
                            T('%s named you in %s', line.from, channel), text, function()
                            launcher:ShowPage('chat')
                            if launcher.chatView then
                                launcher.chatView:Choose(target)
                            end
                        end)
                    end
                end
            end
        end
    end
end

--- The alert a match found plays, as FAF's client plays its own: the game's announcement chime. The engine lifts the
--- minimized window's mute for it (SND_LiftMute).
function MatchFoundSound()
    PlaySound(Sound({ Cue = 'UI_Announcement_Open', Bank = 'Interface' }))
end

--- A match found: by the engine's count of them, as the 'found' state can end before the next poll when the game
--- starts at once (older builds without the count: by the state).
function Notifier:PollMatch()
    if not rawget(_G, 'FafOnline_Queues') then
        return
    end
    local info = FafOnline_Queues() or {}
    local found
    if info.foundCount then
        found = self.matchCount ~= nil and info.foundCount > self.matchCount
        self.matchCount = info.foundCount
    else
        found = info.state == 'found' and self.matchState ~= 'found' and self.matchState ~= nil
    end
    local now = GetSystemTimeSeconds()
    if found then
        self.chimes = Enabled('scfa_menu_match_sound') and kMatchChimes or 0
        self.chimeAt = now
        if rawget(_G, 'FafOnline_BringToFront') then
            FafOnline_BringToFront()
        end
        self:Add('match', T('Match found'), T('In %s: the game is starting.', tostring(info.matched or T('the matchmaker'))),
            function() self.launcher:ShowPage('matchmaking') end)
    end
    if (self.chimes or 0) > 0 and now >= self.chimeAt then
        self.chimes = self.chimes - 1
        self.chimeAt = now + kChimeSeconds
        MatchFoundSound()
    end
    self.matchState = info.state or 'idle'
end

--- A matchmaker party invite: a notice that opens Matchmaking, where it is accepted or declined.
function Notifier:PollParty()
    if not rawget(_G, 'FafOnline_Party') then
        return
    end
    local party = FafOnline_Party() or {}
    local now = {}
    for _, invite in party.invites or {} do
        now[invite.id] = true
        if self.partyInvites and not self.partyInvites[invite.id] then
            local who = invite.login ~= '' and invite.login or T('player %s', invite.id)
            self:Add('party', T('Party invite'), T('%s invites you to queue together.', who),
                function() self.launcher:ShowPage('matchmaking') end)
        end
    end
    self.partyInvites = now
end

-- What an account's own notices are; updates, maps and join failures belong to no account and stay.
local kAccountKinds = { friend = true, message = true, mention = true, match = true, party = true }

--- The notices and toasts of the account that signed out or switched.
function Notifier:ClearHistory()
    -- The newest notices come first, so the unseen ones are the first `unseen`: count those that stay.
    local notices, toasts, unseen = {}, {}, 0
    for index, notice in ipairs(self.notices) do
        if not kAccountKinds[notice.kind] then
            table.insert(notices, notice)
            if index <= self.unseen then
                unseen = unseen + 1
            end
        end
    end
    for _, toast in self.toasts do
        if kAccountKinds[toast.kind] then
            toast:Destroy()
        else
            table.insert(toasts, toast)
        end
    end
    self.notices, self.toasts = notices, toasts
    self.unseen = unseen
    self:PlaceToasts()
    self:PaintBell()
end

function Notifier:PollPhoneShare()
    if not rawget(_G, 'ScfaPhoneShare_State') then
        return
    end
    local now = GetSystemTimeSeconds()
    if self.phonePollAt and (now - self.phonePollAt) < 0.5 then
        return
    end
    self.phonePollAt = now
    local state = ScfaPhoneShare_State()
    if not state then
        self.phoneFinished = false
        self.phoneApkDone = false
        return
    end
    if state.finished then
        if not self.phoneFinished then
            self.phoneFinished = true
            local phone = (state.phone and state.phone ~= '') and state.phone or T('the phone')
            self:Add('phone', T('Transfer to phone complete'), T('%s sent to %s.', Bytes(state.sent), phone))
        end
    else
        self.phoneFinished = false
    end
    if state.apkDownloaded then
        if not self.phoneApkDone then
            self.phoneApkDone = true
            self:Add('phone', T('APK downloaded to phone'),
                T('Install the app on your phone, then press Transfer game files.'))
        end
    else
        self.phoneApkDone = false
    end
end

function Notifier:Poll()
    local okPhone, whyPhone = pcall(self.PollPhoneShare, self)
    if not okPhone and not self.failed then
        self.failed = true
        WARN('LAUNCHER: notices: PollPhoneShare: ' .. tostring(whyPhone))
    end
    local status = self.launcher.lastStatus
    -- Keyed on the account, not the lobby connection: a lobby that reconnects keeps what was seen.
    -- A sign-in from the FAF client's token has no login until the lobby's welcome; that is no account yet. Each FAF
    -- server has a sign-in of its own, so the same login on another server is another account; on another way to the
    -- same server it is the same one.
    local login = status and status.signIn == 'signedin' and status.login or ''
    local account = login ~= '' and (Servers.Base(status.server) .. '/' .. login) or nil
    if self.account ~= account then
        if self.account then
            self:ClearHistory()
        end
        self.account = account
        self.friends, self.partyInvites = nil, nil
        self.matchState, self.matchCount = nil, nil
        self.chatStarted, self.chatSeen = false, {}
    end
    if not account then
        self:ExpireToasts()
        return
    end
    -- Friends, matches and party come from the lobby; chat has its own connection and goes on while the lobby retries.
    local sources = { 'PollChat' }
    if status.lobby == 'signedin' then
        sources = { 'PollFriends', 'PollChat', 'PollMatch', 'PollParty' }
    end
    for _, source in sources do
        local ok, why = pcall(self[source], self)
        if not ok and not self.failed then
            self.failed = true
            WARN('LAUNCHER: notices: ' .. source .. ': ' .. tostring(why))
        end
    end
    self:ExpireToasts()
end

function Create(launcher)
    return setmetatable({ launcher = launcher, notices = {}, toasts = {}, unseen = 0, chatSeen = {} }, Notifier)
end
