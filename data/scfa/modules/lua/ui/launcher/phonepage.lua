-- The Options page's Share to phone tab: this computer gives Forged Alliance's files, FAF's game files and the UI mods
-- that are on to the scfa-re app on an Android phone on the same network, so setting the app up needs neither a cable
-- nor FAF's download (src/moho/app/LauncherPhoneShare.cpp, docs/playing/PHONE_SHARE.md). While it shares, a QR code opens the
-- app from the phone's camera; the app also lists the computer under From computer, or takes its address and PIN by
-- hand.

local LayoutHelpers = import('/lua/maui/layouthelpers.lua')
local Group = import('/lua/maui/group.lua').Group
local Theme = import('/scfa/modules/lua/ui/launcher/theme.lua')
local Lang = import('/scfa/modules/lua/ui/launcher/lang.lua')
local T, N = Lang.T, Lang.N
local Bytes = import('/scfa/modules/lua/ui/launcher/downloads.lua').Bytes
local ProfileFile = import('/scfa/modules/lua/ui/launcher/profilefile.lua')
local C = Theme.Colors
local Scale = Theme.Scale

local kPollSeconds = 0.5
local kQuiet = 4 -- the light border around a QR code that readers need, in modules
-- In units: the code, the PIN's and the texts' sizes, and the gaps over each piece, in a window with room and in a low
-- one, which has the code's smaller neighbours and the steps on the glass but no title.
local kRoomy = { code = 264, address = 18, pinCaption = 12, pin = 26, other = 12, about = 10, button = 18, status = 14,
    stepsCaption = 22, step = 8, note = 18, text = 14, noteText = 12 }
local kLow = { code = 150, address = 8, pinCaption = 6, pin = 22, other = 6, about = 0, button = 8, status = 8,
    stepsCaption = 10, step = 4, note = 8, text = 12, noteText = 11 }
local kLight = 'ffffffff'
local kDark = 'ff000000'

--- Whether this build shares: not the Android app, which is the share's other side.
function Available()
    return rawget(_G, 'ScfaPhoneShare_Start') ~= nil
end

--- Why the share stopped by itself (PhoneShare.cpp, in English), in the player's language.
local function StopReason(text)
    local _, _, minutes = string.find(text, '^No phone asked for (%d+) minutes$')
    if minutes then
        return T('No phone asked for %d minutes', tonumber(minutes))
    end
    local _, _, pins = string.find(text, '^Stopped after (%d+) wrong PINs$')
    if pins then
        return T('Stopped after %d wrong PINs', tonumber(pins))
    end
    return text
end

--- How far the transfer is: the bytes that went out, those to send, and both as text. For a phone that goes on after a
--- break, both leave out what it already has.
function Progress(state)
    local moved = (state.hasPlan and state.plannedSent or state.sent) or 0
    local total = (state.hasPlan and state.plannedTotal or state.total) or 0
    return moved, total, total > 0 and (Bytes(math.min(moved, total)) .. ' / ' .. Bytes(total)) or Bytes(moved)
end

local function QuantizeEta(seconds)
    if seconds >= 600 then
        return math.max(600, math.floor((seconds + 30) / 60) * 60)
    elseif seconds >= 120 then
        return math.floor((seconds + 7) / 15) * 15
    elseif seconds >= 30 then
        return math.floor((seconds + 2) / 5) * 5
    end
    return math.max(1, math.floor(seconds + 0.5))
end

local function FormatEta(seconds)
    if seconds < 60 then
        return string.format('%ds', math.max(0, seconds))
    elseif seconds >= 600 and seconds < 3600 and math.mod(seconds, 60) == 0 then
        return string.format('%dm', math.floor(seconds / 60))
    elseif seconds < 3600 then
        return string.format('%dm %02ds', math.floor(seconds / 60), math.mod(seconds, 60))
    end
    local hours = math.floor(seconds / 3600)
    local mins = math.floor(math.mod(seconds, 3600) / 60)
    return string.format('%dh %02dm', hours, mins)
end

function Build(launcher, parent, options)
    local view = { address = 1, step = 'platform', wasHidden = true, leftOut = {}, speedSamples = {}, lastSent = 0 }
    options.phoneView = view
    local low = Theme.Low()
    local at = low and kLow or kRoomy

    local root = Group(parent)
    root.Left:Set(parent.Left)
    root.Right:Set(parent.Right)
    root.Top:Set(function() return options.search.Top() end)
    root.Bottom:Set(parent.Bottom)
    Theme.SizeFromEdges(root)
    view.root = root

    -- Simple prompt panels for platform selection, iOS notice, and the "APK installed?" question.
    local function MakePrompt(titleText, bodyText, buttons)
        local panel = Group(root)
        panel.Left:Set(root.Left)
        panel.Right:Set(root.Right)
        panel.Top:Set(root.Top)
        panel.Bottom:Set(root.Bottom)
        Theme.SizeFromEdges(panel)
        local title = Theme.Text(panel, titleText, low and 18 or 22, C.text, true)
        LayoutHelpers.AtLeftTopIn(title, panel, 0, 12)
        local body = Theme.Paragraph(panel, at.text, C.muted)
        body.Left:Set(panel.Left)
        body.Right:Set(function() return panel.Left() + Scale(520) end)
        body.Top:Set(function() return title.Bottom() + Scale(12) end)
        local prev
        for _, spec in buttons do
            local btn = Theme.Button(panel, spec[1], spec[2], spec[3] or 'secondary', { width = spec[4] or 190 })
            if prev then
                local anchor = prev
                btn.Left:Set(function() return anchor.Right() + Scale(12) end)
            else
                btn.Left:Set(panel.Left)
            end
            btn.Top:Set(function() return body.Bottom() + Scale(20) end)
            prev = btn
        end
        return { panel = panel, body = body, bodyText = bodyText }
    end

    local platformPrompt = MakePrompt(
        T('Which phone are you setting up?'),
        T('Choose your phone platform to continue.'),
        {
            { 'Android', function() view:SetStep('installed') end, 'primary', 180 },
        }
    )
    local installedPrompt = MakePrompt(
        T('Is the APK already installed on your phone?'),
        T('If you already have the scfa-re app installed, go straight to transferring game files. Otherwise, ' ..
            'download the APK via QR code first.'),
        {
            { T('Yes, installed'), function() view:SetStep('files') end, 'primary', 200 },
            { T('No, download APK'), function() view:SetStep('apk') end, 'secondary', 210 },
            { T('Back'), function() view:SetStep('platform') end, 'secondary', 120 },
        }
    )
    view.prompts = {
        platform = platformPrompt,
        installed = installedPrompt,
    }

    -- Shared right-hand QR area (used by both 'apk' and 'files' steps).
    local qr = Theme.Rect(root, kLight)
    qr.Right:Set(root.Right)
    qr.Top:Set(function() return root.Top() + Scale(4) end)
    qr.Width:Set(function() return Scale(at.code) end)
    qr.Height:Set(function() return Scale(at.code) end)
    qr:DisableHitTest()
    view.qr = qr
    view.modules = {}
    local qrFrame = Theme.Panel(root, C.clear, C.line)
    qrFrame.Left:Set(function() return qr.Left() - Scale(10) end)
    qrFrame.Right:Set(function() return qr.Right() + Scale(10) end)
    qrFrame.Top:Set(function() return qr.Top() - Scale(10) end)
    qrFrame.Bottom:Set(function() return qr.Bottom() + Scale(10) end)
    Theme.Brackets(qrFrame, C.accent)
    qrFrame:DisableHitTest()
    view.qrFrame = qrFrame
    view.qrHint = Theme.Paragraph(root, 13, C.subtle)
    view.qrHint.centered = true
    view.qrHint.Left:Set(qr.Left)
    view.qrHint.Right:Set(qr.Right)
    view.qrHint.Top:Set(function() return qr.Top() + Scale(at.code / 2 - 20) end)

    -- Under the code: the address and the PIN for the app's From computer.
    local addressCaption = Theme.Caption(root, T('Address'))
    addressCaption.Left:Set(qrFrame.Left)
    addressCaption.Top:Set(function() return qrFrame.Bottom() + Scale(at.address) end)
    view.addressText = Theme.Text(root, '', 18, C.text, true)
    view.addressText.Left:Set(qrFrame.Left)
    view.addressText.Top:Set(function() return addressCaption.Bottom() + Scale(4) end)
    local pinCaption = Theme.Caption(root, T('PIN'))
    pinCaption.Left:Set(qrFrame.Left)
    pinCaption.Top:Set(function() return view.addressText.Bottom() + Scale(at.pinCaption) end)
    view.pinText = Theme.Text(root, '', at.pin, C.gold, true)
    view.pinText.Left:Set(qrFrame.Left)
    view.pinText.Top:Set(function() return pinCaption.Bottom() + Scale(2) end)
    -- A computer on several networks (a VPN, a virtual switch): the player picks the phone's.
    view.otherButton = Theme.Button(root, T('Other address'), function()
        view.address = view.address + 1
        view:Update()
    end, 'ghost', { icon = 'refresh', width = 170 })
    view.otherButton.Left:Set(qrFrame.Left)
    view.otherButton.Top:Set(function() return view.pinText.Bottom() + Scale(at.other) end)
    view.details = { addressCaption, view.addressText, pinCaption, view.pinText }

    -- Left column for 'apk' step.
    local apkColumn = Group(root)
    apkColumn.Left:Set(root.Left)
    apkColumn.Right:Set(function() return qrFrame.Left() - Scale(40) end)
    apkColumn.Top:Set(root.Top)
    apkColumn.Bottom:Set(root.Bottom)
    Theme.SizeFromEdges(apkColumn)
    view.apkColumn = apkColumn
    local apkOver = apkColumn.Top
    if not low then
        local apkTitle = Theme.Text(apkColumn, T('Install the Android app'), 20, C.text, true)
        LayoutHelpers.AtLeftTopIn(apkTitle, apkColumn, 0, 6)
        apkOver = apkTitle.Bottom
    end
    view.apkAbout = Theme.Paragraph(apkColumn, at.text, C.muted)
    view.apkAbout.Left:Set(apkColumn.Left)
    view.apkAbout.Right:Set(apkColumn.Right)
    view.apkAbout.Top:Set(function() return apkOver() + Scale(at.about) end)

    view.apkStatus = Theme.Paragraph(apkColumn, at.text, C.muted)
    view.apkStatus.Left:Set(apkColumn.Left)
    view.apkStatus.Right:Set(apkColumn.Right)
    view.apkStatus.Top:Set(function() return view.apkAbout.Bottom() + Scale(at.status) end)

    view.apkRetryButton = Theme.Button(apkColumn, T('Retry'), function()
        view.apkStarted = false
        if rawget(_G, 'ScfaPhoneShare_PrepareApk') then
            ScfaPhoneShare_PrepareApk()
        end
        view:Update()
    end, 'primary', { icon = 'refresh', width = 160 })
    view.apkRetryButton.Left:Set(apkColumn.Left)
    view.apkRetryButton.Top:Set(function() return view.apkStatus.Bottom() + Scale(at.button) end)

    view.apkFilesButton = Theme.Button(apkColumn, T('Transfer game files'), function()
        view:LeaveApk('files')
    end, 'primary', { icon = 'upload', width = 230 })
    view.apkFilesButton.Left:Set(apkColumn.Left)
    view.apkFilesButton.Top:Set(function()
        if view.apkRetryButton:IsHidden() then
            return view.apkStatus.Bottom() + Scale(at.button)
        end
        return view.apkRetryButton.Bottom() + Scale(12)
    end)

    view.apkBackButton = Theme.Button(apkColumn, T('Back'), function()
        view:LeaveApk('installed')
    end, 'ghost', { width = 140 })
    view.apkBackButton.Left:Set(function() return view.apkFilesButton.Right() + Scale(12) end)
    view.apkBackButton.Top:Set(view.apkFilesButton.Top)

    -- On the left for 'files' step: what it does, the button, and how it goes.
    local column = Group(root)
    column.Left:Set(root.Left)
    column.Right:Set(function() return qrFrame.Left() - Scale(40) end)
    column.Top:Set(root.Top)
    column.Bottom:Set(root.Bottom)
    Theme.SizeFromEdges(column)
    view.filesColumn = column
    local over = column.Top
    if not low then
        local title = Theme.Text(column, T('Set up the Android app from this computer'), 20, C.text, true)
        LayoutHelpers.AtLeftTopIn(title, column, 0, 6)
        over = title.Bottom
    end
    local about = Theme.Paragraph(column, at.text, C.muted)
    about.Left:Set(column.Left)
    about.Right:Set(column.Right)
    about.Top:Set(function() return over() + Scale(at.about) end)

    view.button = Theme.Button(column, T('Start sharing'), function() view:Toggle() end, 'primary',
        { icon = 'upload', width = 220 })
    view.button.Left:Set(column.Left)
    view.button.Top:Set(function() return about.Bottom() + Scale(at.button) end)

    view.needApkButton = Theme.Button(column, T('Need the APK?'), function()
        if view.running then
            ScfaPhoneShare_Stop()
        end
        view:SetStep('apk')
    end, 'ghost', { width = 170 })
    view.needApkButton.Left:Set(function() return view.button.Right() + Scale(12) end)
    view.needApkButton.Top:Set(view.button.Top)

    view.status = Theme.Paragraph(column, at.text, C.muted)
    view.status.Left:Set(column.Left)
    view.status.Right:Set(column.Right)
    view.status.Top:Set(function() return view.button.Bottom() + Scale(at.status) end)

    local stepsCaption = Theme.Caption(column, T('On the phone'))
    stepsCaption.Left:Set(column.Left)
    stepsCaption.Top:Set(function() return view.status.Bottom() + Scale(at.stepsCaption) end)
    local below = stepsCaption
    local steps = {}
    for i = 1, 3 do
        local step = Theme.Paragraph(column, at.text, C.text)
        local above = below
        step.Left:Set(column.Left)
        step.Right:Set(column.Right)
        step.Top:Set(function() return above.Bottom() + Scale(at.step) end)
        steps[i] = step
        below = step
    end

    local note = Theme.Paragraph(column, at.noteText, C.subtle)
    note.Left:Set(column.Left)
    note.Right:Set(column.Right)
    note.Top:Set(function() return below.Bottom() + Scale(at.note) end)

    -- Wrapped to the column's width each time the tab shows, which follows the window.
    view.texts = {
        { about, T("The scfa-re app takes Forged Alliance's files and FAF's game files from this computer over " ..
            "the network, so it needs no cable and no download from FAF. FAF's files go only when they are FAF's " ..
            'newest; the app downloads the rest. The UI mods that are on here come along. The phone has to be on ' ..
            'the same network as this computer.') },
        { steps[1], T("1. Scan the code with the phone's camera and open the link, or open the app, choose From " ..
            'computer and pick this computer.') },
        { steps[2], T("2. If the app doesn't list it, enter the address and the PIN shown here.") },
        { steps[3], T('3. Keep the game open until the app says Ready.') },
        { note, T('If Windows asks whether the game may use the network, allow it on private networks, or the ' ..
            "phone can't reach this computer. Sharing stops after too many wrong PINs, and after 15 minutes in which " ..
            'no phone asks for anything.') },
        { view.apkAbout, T('Scan the QR code with your phone camera to download the Android APK directly from this ' ..
            'computer over Wi-Fi. Once downloaded, install it and press Transfer game files.') },
        { platformPrompt.body, platformPrompt.bodyText },
        { installedPrompt.body, installedPrompt.bodyText },
    }

    root.elapsed = kPollSeconds
    root:SetNeedsFrameUpdate(true)
    root.OnFrame = function(self, delta)
        local hidden = self:IsHidden()
        if hidden then
            view.wasHidden = true
            return
        end
        if view.wasHidden then
            view.wasHidden = false
            local state = ScfaPhoneShare_State() or {}
            local apk = rawget(_G, 'ScfaPhoneShare_ApkState') and ScfaPhoneShare_ApkState() or {}
            if state.running and not state.apkOnly then
                view.step = 'files'
            elseif (state.running and state.apkOnly) or apk.state == 'checking' or apk.state == 'downloading' then
                view.step = 'apk'
            else
                view.step = 'platform'
            end
            self.elapsed = kPollSeconds
        end
        self.elapsed = self.elapsed + delta
        if self.elapsed >= kPollSeconds then
            self.elapsed = 0
            view:Update()
        end
    end

    ----------------------------------------------------------------------------------------------------------------

    function view:LeaveApk(nextStep)
        if rawget(_G, 'ScfaPhoneShare_CancelApk') then
            ScfaPhoneShare_CancelApk()
        end
        if self.running and self.apkOnly then
            ScfaPhoneShare_Stop()
        end
        self:SetStep(nextStep)
    end

    function view:SetStep(step)
        self.step = step
        self.problem = nil
        if step == 'apk' then
            self.apkStarted = false
            if rawget(_G, 'ScfaPhoneShare_PrepareApk') then
                ScfaPhoneShare_PrepareApk()
            end
        end
        self:Update()
    end

    --- The code of `text`, or none: drawn again only when the text changes.
    function view:DrawQr(text)
        if not text then
            Theme.SetVisible(self.qr, false)
        end
        if text == self.qrText then
            return
        end
        self.qrText = text
        for _, module in self.modules do
            module:Destroy()
        end
        self.modules = {}
        local code = text and ScfaPhoneShare_Qr(text)
        Theme.SetVisible(self.qr, code ~= nil)
        if not code then
            return
        end
        local span = code.size + 2 * kQuiet
        -- Whole pixels per module, the code centred in the white: a reader takes blurred edges badly.
        local function Module() return math.max(1, math.floor(qr.Width() / span)) end
        local function Margin() return math.floor((qr.Width() - Module() * code.size) / 2) end
        for y, row in code.rows do
            local top = y - 1
            local x = 1
            while x <= code.size do
                if string.sub(row, x, x) == '#' then
                    local left, run = x - 1, 1
                    while x + run <= code.size and string.sub(row, x + run, x + run) == '#' do
                        run = run + 1
                    end
                    local rect = Theme.Rect(qr, kDark)
                    rect:DisableHitTest()
                    rect.Left:Set(function() return qr.Left() + Margin() + left * Module() end)
                    rect.Top:Set(function() return qr.Top() + Margin() + top * Module() end)
                    rect.Width:Set(function() return run * Module() end)
                    rect.Height:Set(function() return Module() end)
                    table.insert(self.modules, rect)
                    x = x + run
                else
                    x = x + 1
                end
            end
        end
    end

    function view:Toggle()
        if self.running then
            ScfaPhoneShare_Stop()
            self.problem = nil
        else
            local ok, why = ScfaPhoneShare_Start(ProfileFile.ForShare())
            self.problem = (not ok) and why or nil
            self.leftOut = ok and why or {}
            self.address = 1
        end
        self:Update()
    end

    function view:ResetSpeed()
        self.speedSamples = {}
        self.lastSent = 0
        self.transferStartAt = nil
        self.transferStartBytes = nil
        self.emaBps = nil
        self.lastEmaAt = nil
        self.lastShownEta = nil
        self.lastEtaAt = nil
    end

    function view:MeasureTransfer(sent, total, active)
        sent = sent or 0
        total = total or 0
        if not active or sent < (self.lastSent or 0) then
            self:ResetSpeed()
            self.lastSent = sent
            return nil, nil
        end
        local now = GetSystemTimeSeconds()
        if not self.transferStartAt then
            self.transferStartAt = now
            self.transferStartBytes = sent
        end
        self.lastSent = sent
        local samples = self.speedSamples
        local n = table.getn(samples)
        if n > 0 and samples[n].at == now then
            samples[n] = { at = now, bytes = sent }
        else
            table.insert(samples, { at = now, bytes = sent })
        end
        local cutoff = now - 5.0
        while table.getn(samples) > 2 and samples[1].at < cutoff do
            local first = table.remove(samples, 1)
            if samples[table.getn(samples)].at - samples[1].at < 1.0 then
                table.insert(samples, 1, first)
                break
            end
        end
        local count = table.getn(samples)
        local windowBps
        if count >= 2 then
            local span = samples[count].at - samples[1].at
            local delta = samples[count].bytes - samples[1].bytes
            if span >= 1.0 and delta > 0 then
                windowBps = delta / span
            end
        end
        local elapsed = now - self.transferStartAt
        local overallBps
        if elapsed >= 2.0 and sent > self.transferStartBytes then
            overallBps = (sent - self.transferStartBytes) / elapsed
        end
        if windowBps and windowBps > 0 then
            if not self.emaBps then
                self.emaBps = windowBps
                self.lastEmaAt = now
            elseif (now - self.lastEmaAt) >= 1.0 then
                self.emaBps = 0.15 * windowBps + 0.85 * self.emaBps
                self.lastEmaAt = now
            end
        end
        local eta
        if total > sent and elapsed >= 2.0 then
            local effective
            if self.emaBps and overallBps then
                effective = 0.7 * self.emaBps + 0.3 * overallBps
            else
                effective = self.emaBps or overallBps
            end
            if effective and effective > 0 then
                if self.lastShownEta and (now - self.lastEtaAt) < 1.5 then
                    eta = self.lastShownEta
                else
                    eta = QuantizeEta((total - sent) / effective)
                    self.lastShownEta = eta
                    self.lastEtaAt = now
                end
            end
        end
        return windowBps, eta
    end

    function view:Say(text, color)
        self.status:SetText(text, color or C.muted)
    end

    function view:Update()
        local state = ScfaPhoneShare_State() or {}
        self.running = state.running and true or false
        self.apkOnly = state.apkOnly and true or false

        for name, prompt in self.prompts do
            Theme.SetVisible(prompt.panel, self.step == name)
        end
        local showQrSide = self.step == 'apk' or self.step == 'files'
        Theme.SetVisible(self.qrFrame, showQrSide)
        Theme.SetVisible(self.qrHint, showQrSide)
        Theme.SetVisible(self.apkColumn, self.step == 'apk')
        Theme.SetVisible(self.filesColumn, self.step == 'files')
        if not showQrSide then
            self:DrawQr(nil)
            Theme.SetVisible(self.qr, false)
            for _, control in self.details do
                Theme.SetVisible(control, false)
            end
            Theme.SetVisible(self.otherButton, false)
            return
        end
        local addresses = state.addresses or {}
        local count = table.getn(addresses)
        if self.address > count then
            self.address = 1
        end
        local address = self.running and addresses[self.address]
        for _, control in self.details do
            Theme.SetVisible(control, (address and self.step ~= 'apk') and true or false)
        end
        Theme.SetVisible(self.otherButton, self.running and count > 1)

        if self.step == 'apk' then
            local apk = rawget(_G, 'ScfaPhoneShare_ApkState') and ScfaPhoneShare_ApkState() or { state = 'error', error = 'APK sharing is not available in this build.' }
            local apkReady = apk.state == 'ready'
            if apkReady and not self.apkStarted then
                self.apkStarted = true
                if not self.running or not self.apkOnly then
                    local ok, why = ScfaPhoneShare_Start('apk')
                    self.problem = (not ok) and why or nil
                    self.address = 1
                    return self:Update()
                end
            end

            local stopped = (not self.running) and state.stopped and state.stopped ~= ''
            Theme.SetVisible(self.apkRetryButton, apk.state == 'error' or apk.state == 'cancelled' or
                (apkReady and (self.problem ~= nil or stopped)))
            if address and self.apkOnly then
                local where = address .. ':' .. tostring(state.port)
                Theme.SetText(self.addressText, where)
                Theme.SetText(self.pinText, state.pin or '')
                self:DrawQr('http://' .. where .. '/apk?pin=' .. (state.pin or ''))
                self.qrHint:SetText('')
            else
                self:DrawQr(nil)
                self.qrHint:SetText(stopped and T('APK sharing stopped') or
                    (apkReady and T('Starting APK server...') or T('Preparing APK...')))
            end

            if apk.state == 'checking' then
                self.apkStatus:SetText(T('Checking for the latest APK on GitHub...'), C.muted)
            elseif apk.state == 'downloading' then
                local progress = Bytes(apk.received)
                if (apk.total or 0) > 0 then
                    progress = progress .. ' / ' .. Bytes(apk.total)
                end
                self.apkStatus:SetText(T('Downloading %s: %s', apk.name or 'APK', progress), C.muted)
            elseif apk.state == 'error' then
                local msg = (apk.error and apk.error ~= '') and EngineSays(T(apk.error)) or
                    T('Could not download the APK. Please try again later.')
                self.apkStatus:SetText(msg, C.bad)
            elseif apk.state == 'cancelled' then
                self.apkStatus:SetText(T('APK download cancelled. Press Retry to continue.'), C.warn)
            elseif self.problem then
                self.apkStatus:SetText(EngineSays(T(self.problem)), C.bad)
            elseif stopped then
                self.apkStatus:SetText(StopReason(state.stopped) .. '. ' .. T('Press Retry to share the APK again.'), C.warn)
            elseif state.apkDownloaded then
                self.apkStatus:SetText(T('APK downloaded! Install it on your phone, then press Transfer game files.'), C.good)
            elseif apkReady and (state.apkSent or 0) > 0 then
                local sentShown = (state.apkSize or 0) > 0 and math.min(state.apkSent, state.apkSize) or state.apkSent
                self.apkStatus:SetText(T('Sending APK: %s / %s', Bytes(sentShown), Bytes(state.apkSize)), C.good)
            elseif apkReady then
                self.apkStatus:SetText(T('Ready (%s, %s). Scan the QR code with your phone.', apk.name or 'APK',
                    apk.source or 'local'), C.good)
            else
                self.apkStatus:SetText(T('Preparing APK...'), C.muted)
            end
            return
        end

        self.button:SetLabel(self.running and T('Stop sharing') or T('Start sharing'))
        self.button:SetIconName(self.running and 'power' or 'upload')
        if address then
            local where = address .. ':' .. tostring(state.port)
            Theme.SetText(self.addressText, where)
            Theme.SetText(self.pinText, state.pin or '')
            self:DrawQr('http://' .. where .. '/?pin=' .. (state.pin or ''))
            self.qrHint:SetText('')
        else
            self:DrawQr(nil)
            self.qrHint:SetText(self.running and T('This computer is on no network') or
                T('The code shows here while sharing'))
        end
        if not self.running then
            self:ResetSpeed()
            local phone = (state.phone and state.phone ~= '') and state.phone or T('the phone')
            if self.problem then
                self:Say(EngineSays(self.problem), C.bad)
            elseif state.finished then
                if (state.sent or 0) == 0 then
                    self:Say(T('Transfer to %s complete — all files already up to date.', phone), C.good)
                else
                    self:Say(T('Transfer to %s complete (%s).', phone, Bytes(state.sent or 0)), C.good)
                end
            elseif state.stopped and state.stopped ~= '' then
                self:Say(T('%s. Start sharing again for the phone.', StopReason(state.stopped)), C.warn)
            else
                self:Say(T('Not sharing.'))
            end
            return
        end
        local files = N(state.files or 0, '%d file, %s', '%d files, %s', Bytes(state.total))
        local phone = (state.phone and state.phone ~= '') and state.phone or T('the phone')
        local sent = state.sent or 0
        local moved, total, vol = Progress(state)
        local text
        local tone = C.good
        if state.finished then
            self:ResetSpeed()
            if sent == 0 then
                text = T('Transfer to %s complete — all files already up to date.', phone)
            else
                text = T('Transfer to %s complete (%s).', phone, Bytes(sent))
            end
        elseif state.cancelled then
            self:ResetSpeed()
            text = T('Transfer cancelled by %s (%s). Ready to resume.', phone, vol)
            tone = C.warn
        elseif moved > 0 then
            local idle = state.idleSeconds or 0
            local active = ((state.activeDownloads or 0) > 0 and idle < 15) or idle < 6
            if active then
                local bps, eta = self:MeasureTransfer(moved, total, true)
                local stats = vol
                if total > 0 then
                    stats = stats .. ' (' .. tostring(math.min(100, math.floor(100 * moved / total))) .. '%)'
                end
                if bps and bps > 0 then
                    stats = stats .. ' \194\183 ' .. Bytes(bps) .. '/s'
                end
                if eta and eta > 0 then
                    stats = stats .. ' \194\183 ~' .. FormatEta(eta)
                end
                text = T('Sending to %s: %s.', phone, stats)
            else
                self:ResetSpeed()
                text = T('Paused: waiting for %s (%s).', phone, vol)
                tone = C.warn
            end
        elseif state.phone and state.phone ~= '' then
            self:ResetSpeed()
            if state.hasPlan and (state.plannedTotal or 0) > 0 then
                text = T('The phone at %s is downloading %s.', state.phone, Bytes(state.plannedTotal))
            else
                text = T('The phone at %s asked. Sharing %s.', state.phone, files)
            end
        else
            self:ResetSpeed()
            text = T('Sharing %s. Waiting for the phone.', files)
        end
        if not state.announcing then
            text = text .. ' ' .. T('The app may not list this computer: enter the address and the PIN by hand.')
        end
        local leftOut = table.getn(self.leftOut) > 0
        if leftOut then
            text = text .. ' ' .. T('UI mods left out: %s.', table.concat(self.leftOut, ', '))
            if tone == C.good then
                tone = C.warn
            end
        end
        self:Say(text, tone)
    end

    function view:Refresh()
        for _, entry in self.texts do
            entry[1]:SetText(entry[2])
        end
        self:Update()
    end

    return view
end
