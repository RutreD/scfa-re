-- Engine hook on /lua/userInit.lua (appended to FAF's file).
--
-- FAF's userInit.lua wraps DiskGetFileInfo with a cache that keeps every answer for the session, "no such file"
-- included. The launcher mounts maps and mods while the game runs (and takes them out again), so a map downloaded
-- after its scenario file was looked up stayed missing until a restart. This keeps the same cache, emptied by
-- DiskForgetFileInfo(), which the engine calls after each mount change; ScfaDisk_FileInfo is the engine's own lookup.

do
    local raw = rawget(_G, 'ScfaDisk_FileInfo')
    if raw then
        local cache = {}

        ---@param file FileName
        ---@return FileInfo | false
        function DiskGetFileInfo(file)
            if type(file) ~= 'string' then error('string expected but got ' .. type(file), 2) end
            local info = cache[file]
            if info == nil then
                info = raw(file) or false
                cache[file] = info
            end
            return info
        end

        function DiskForgetFileInfo()
            cache = {}
        end
    end
end

-- The engine's own preferences were saved as fafre_<name> before 2026-12-08 and are scfa_<name> now: the options,
-- every profile and every profile's options (where the Options screen keeps its values) move theirs once, so a player
-- keeps what they set.
--
-- Issue #572: releases up to 2026.12.003 skipped the profiles' options, so Options > Battle behind the launcher, Update
-- automatically and Reduce motion went back to their defaults. FAF's options logic (GetCurrent) then wrote those
-- defaults under the new names, so a new name holding its default doesn't stop the player's old choice from moving.
do
    -- The options above that FAF's options logic fills in with their default (options.lua).
    local filledDefaults = { scfa_menu_battle = true, scfa_auto_update = true, scfa_reduce_motion = false }

    local function MoveKeys(t, defaults)
        if type(t) ~= 'table' then return false end
        local old = {}
        for k, v in t do
            if type(k) == 'string' and string.sub(k, 1, 6) == 'fafre_' then
                table.insert(old, k)
            end
        end
        for _, k in old do
            local new = 'scfa_' .. string.sub(k, 7)
            if t[new] == nil or (defaults and defaults[new] ~= nil and t[new] == defaults[new]) then
                t[new] = t[k]
            end
            t[k] = nil
        end
        return table.getn(old) > 0
    end
    local options = GetPreference('options')
    if MoveKeys(options) then
        SetPreference('options', options)
    end
    local profile = GetPreference('profile')
    if type(profile) == 'table' and type(profile.profiles) == 'table' then
        local moved = false
        for _, one in profile.profiles do
            moved = MoveKeys(one) or moved
            if type(one) == 'table' then
                moved = MoveKeys(one.options, filledDefaults) or moved
            end
        end
        if moved then
            SetPreference('profile', profile)
        end
    end
end

-- Synchronize language between the Android app UI (LocaleManager) and the game engine.
-- On first start (no saved language in Game.prefs) or after an explicit pick in SetupActivity (`forced`), apply the
-- Android language to the game. Otherwise, push the game's saved language back to Android so SetupActivity stays in
-- step with Options > Interface > Language. An Android language the game's files don't have (FAF's release has no
-- Korean) stays: the game plays in English then, the app keeps the language its player reads, and the game takes it
-- up at the first start whose files have it (scfa_android_language_missing names it until then).
do
    local getAndroidLang = rawget(_G, 'ScfaAndroid_StartupLanguage')
    if getAndroidLang then
        local function ResolveInstalledLanguage(code)
            if type(code) ~= 'string' or code == '' then
                return nil
            end
            local wanted = string.lower(code)
            local installed = rawget(_G, '__installedlanguages')
            if type(installed) == 'table' then
                for _, entry in installed do
                    local key = type(entry) == 'table' and entry.key or entry
                    if type(key) == 'string' and string.lower(key) == wanted then
                        return key
                    end
                end
            end
            return nil
        end

        local ok, androidCode, forced = pcall(getAndroidLang)
        if ok and type(androidCode) == 'string' and androidCode ~= '' then
            local Prefs = import('/lua/user/prefs.lua')
            local profileOptions = Prefs.GetFromCurrentProfile('options')
            local savedProfileLang = type(profileOptions) == 'table' and profileOptions.selectedlanguage or nil
            local savedOverrideLang = GetPreference('options_overrides.language', '')
            local hasGameChoice = (type(savedProfileLang) == 'string' and savedProfileLang ~= '')
                or (type(savedOverrideLang) == 'string' and savedOverrideLang ~= '')
            local setAndroidLang = rawget(_G, 'ScfaAndroid_SetAppLanguage')
            local installed = ResolveInstalledLanguage(androidCode)
            local arrived = installed and GetPreference('scfa_android_language_missing', '') == androidCode

            if forced or arrived or not hasGameChoice then
                local target = installed or ResolveInstalledLanguage('US') or 'US'
                local current = rawget(_G, '__language')
                local switch = rawget(_G, 'language')
                if switch then
                    if type(current) ~= 'string' or string.lower(current) ~= string.lower(target) then
                        switch(target)
                    end
                end
                local applied = rawget(_G, '__language') or target
                SetPreference('options_overrides.language', applied)
                SetPreference('scfa_android_language_missing', installed and '' or androidCode)
                if type(profileOptions) == 'table' then
                    profileOptions.selectedlanguage = applied
                    Prefs.SetToCurrentProfile('options', profileOptions)
                end
                SavePreferences()
            elseif setAndroidLang and installed then
                local current = rawget(_G, '__language')
                if type(current) == 'string' and current ~= '' then
                    pcall(setAndroidLang, current)
                end
            end
        end
    end
end

-- Translate engine-added <LOC scfa_...> strings through launcher/lang.lua when the game's strings_db.lua lacks them.
do
    local baseLOC = rawget(_G, 'LOC')
    if type(baseLOC) == 'function' then
        local langMod
        local function Translate(text)
            if langMod == nil then
                local ok, m = pcall(import, '/scfa/modules/lua/ui/launcher/lang.lua')
                langMod = ok and type(m) == 'table' and type(m.T) == 'function' and m or false
            end
            return langMod and langMod.T(text) or text
        end
        function LOC(str)
            if type(str) == 'string' and string.sub(str, 1, 10) == '<LOC scfa_' then
                local pos = string.find(str, '>', 11, true)
                if pos then
                    local fallback = string.sub(str, pos + 1)
                    local out = baseLOC(str)
                    if fallback ~= '' and out == fallback then
                        return Translate(fallback)
                    end
                    return out
                end
            end
            return baseLOC(str)
        end
    end
end
