-- Added in our engine implementation (issue #791): the launcher's own text in the player's language. A text is written
-- in English where it is used, as T('Start sharing'), and looked up in the table of the game's language
-- (lang/<code>.lua, keyed by the English); a text that table lacks, or a language with no table, shows in English.
-- The language is the game's (__language, the Language option), read at each lookup: the launcher is built again
-- when it changes (language.lua), so pages ask as they are built and as they update, never once at load.
--
-- To add a language: write lang/<code>.lua (Strings, and Plural when its plural forms differ from English) and name
-- the code in kTables below.

local kTables = {
    ru = '/scfa/modules/lua/ui/launcher/lang/ru.lua',
    de = '/scfa/modules/lua/ui/launcher/lang/de.lua',
    fr = '/scfa/modules/lua/ui/launcher/lang/fr.lua',
    es = '/scfa/modules/lua/ui/launcher/lang/es.lua',
    it = '/scfa/modules/lua/ui/launcher/lang/it.lua',
    pl = '/scfa/modules/lua/ui/launcher/lang/pl.lua',
    cz = '/scfa/modules/lua/ui/launcher/lang/cz.lua',
    cn = '/scfa/modules/lua/ui/launcher/lang/cn.lua',
    tw = '/scfa/modules/lua/ui/launcher/lang/tw.lua',
    ko = '/scfa/modules/lua/ui/launcher/lang/ko.lua',
}

--- The game's language code, lower case ('us' when it has none).
function Language()
    return string.lower(tostring(rawget(_G, '__language') or 'us'))
end

-- The tables read so far, by language; false for a language without one.
local loaded = {}

--- The module of `language`'s texts (Strings, Plural), or nil when the launcher has none in it.
local function Table(language)
    local known = loaded[language]
    if known == nil then
        local path = kTables[language]
        known = path and import(path) or false
        loaded[language] = known
    end
    return known or nil
end

--- `text` in the player's language, English when the table lacks it; with arguments, string.format of it with them.
--- A translation keeps the English's % specifiers in the same order.
function T(text, ...)
    local module = Table(Language())
    local shown = module and module.Strings[text]
    if type(shown) ~= 'string' then
        shown = text
    end
    if arg.n > 0 then
        return string.format(shown, unpack(arg))
    end
    return shown
end

--- `text` as it is: marks a text kept in English where it is defined (a table made once, at load) and given to T
--- where it shows, so the check that every text has its translations finds it.
function Mark(text)
    return text
end

--- The form of `count` things: `one` and `other` are the English forms ('%d file', '%d files'), each given
--- string.format with count and then the further arguments. A language with more forms keys a list of them by
--- `other`, in the order its Plural counts them.
function N(count, one, other, ...)
    local module = Table(Language())
    local forms = module and module.Strings[other]
    local shown
    if type(forms) == 'table' and module.Plural then
        shown = forms[module.Plural(count)] or forms[table.getn(forms)]
    elseif type(forms) == 'string' then
        shown = forms
    else
        shown = count == 1 and one or other
    end
    return string.format(shown, count, unpack(arg))
end

--- `n` as a place in an order: '3rd' in English, by the language's Ordinal where it has one.
function Ordinal(n)
    local module = Table(Language())
    if module and module.Ordinal then
        return module.Ordinal(n)
    end
    local tens = math.mod(n, 100)
    local suffix = 'th'
    if tens < 11 or tens > 13 then
        suffix = ({ 'st', 'nd', 'rd' })[math.mod(n, 10)] or 'th'
    end
    return n .. suffix
end

-- The lower-case letters with a capital two bytes long in UTF-8, as lead byte, then the second byte's range and what
-- is taken from it: Latin-1's à..þ (not ÷), Latin Extended-A's Polish and Czech letters (ą..ž), Cyrillic's а..п,
-- р..я and ѐ..џ.
local kCapitals = {
    { lead = '\195', from = 160, to = 190, skip = 183, capital = function(b) return '\195' .. string.char(b - 32) end },
    { lead = '\196', from = 129, to = 175, step = 2, capital = function(b) return '\196' .. string.char(b - 1) end },
    { lead = '\196', from = 179, to = 183, step = 2, capital = function(b) return '\196' .. string.char(b - 1) end },
    { lead = '\196', from = 186, to = 190, step = 2, capital = function(b) return '\196' .. string.char(b - 1) end },
    { lead = '\197', from = 130, to = 136, step = 2, capital = function(b) return '\197' .. string.char(b - 1) end },
    { lead = '\197', from = 139, to = 183, step = 2, capital = function(b) return '\197' .. string.char(b - 1) end },
    { lead = '\197', from = 186, to = 190, step = 2, capital = function(b) return '\197' .. string.char(b - 1) end },
    { lead = '\208', from = 176, to = 191, capital = function(b) return '\208' .. string.char(b - 32) end },
    { lead = '\209', from = 128, to = 143, capital = function(b) return '\208' .. string.char(b + 32) end },
    { lead = '\209', from = 144, to = 159, capital = function(b) return '\208' .. string.char(b - 16) end },
}

--- `text` in capitals, also the Latin-1, Latin Extended-A and Cyrillic letters, which string.upper leaves as they are in UTF-8.
function Upper(text)
    local upper = string.upper(text or '')
    if not string.find(upper, '[\195\196\197\208\209]') then
        return upper
    end
    return (string.gsub(upper, '([\195\196\197\208\209])([\128-\191])', function(lead, second)
        local b = string.byte(second)
        for _, range in kCapitals do
            if lead == range.lead and b >= range.from and b <= range.to and b ~= range.skip
                and (not range.step or math.mod(b - range.from, range.step) == 0) then
                return range.capital(b)
            end
        end
        return lead .. second
    end))
end

--- What the engine says in English (a status, why something didn't work: enginetext.lua) in the player's language.
function EngineSays(text)
    return import('/scfa/modules/lua/ui/launcher/enginetext.lua').Say(tostring(text))
end

--- How wide `text` is in Latin letters, for places sized by a text's length: a Cyrillic letter counts as 1.3, a
--- Chinese or Korean one as two.
function WidthChars(text)
    return math.max(table.getn(Characters(text)), math.ceil(string.len(text or '') * 0.65))
end

--- The characters of the UTF-8 `text`, one by one, for loops that space or cut text by character.
function Characters(text)
    local characters = {}
    for character in string.gfind(text or '', '[%z\1-\127\192-\253][\128-\191]*') do
        table.insert(characters, character)
    end
    return characters
end
