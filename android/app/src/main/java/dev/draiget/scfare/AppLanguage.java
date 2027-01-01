package dev.draiget.scfare;

import android.app.LocaleManager;
import android.content.Context;
import android.content.SharedPreferences;
import android.os.LocaleList;

import java.util.Locale;

/**
 * Languages supported by both the Android setup UI and the game's localization archives (/loc/&lt;code&gt;/strings_db.lua).
 * Unknown Android locales or game codes fall back to English (US).
 */
enum AppLanguage {
    US("US", "en", "EN", "English", "english"),
    RU("RU", "ru", "RU", "Русский", "russian"),
    DE("DE", "de", "DE", "Deutsch", "german"),
    FR("FR", "fr", "FR", "Français", "french"),
    ES("ES", "es", "ES", "Español", "spanish"),
    IT("IT", "it", "IT", "Italiano", "italian"),
    PL("PL", "pl", "PL", "Polski", "polish"),
    CZ("CZ", "cs", "CZ", "Čeština", "czech"),
    CN("CN", "zh-CN", "CN", "简体中文", "english"),
    TW("TW", "zh-TW", "TW", "繁體中文", "tchinese"),
    KO("KO", "ko", "KO", "한국어", "english");

    private static final String PREFS = "start";
    private static final String KEY_PENDING_GAME_LANG = "pending_game_lang";

    final String gameCode;
    final String bcp47Tag;
    final String shortLabel;
    final String nativeName;
    /**
     * Steam's name of it, for Forged Alliance's texts and speech there; English for one Steam has none in.
     */
    final String steamName;

    AppLanguage(String gameCode, String bcp47Tag, String shortLabel, String nativeName, String steamName) {
        this.gameCode = gameCode;
        this.bcp47Tag = bcp47Tag;
        this.shortLabel = shortLabel;
        this.nativeName = nativeName;
        this.steamName = steamName;
    }

    /**
     * Maps a game localization code (or common BCP-47 alias) to a supported language, falling back to {@link #US}.
     */
    static AppLanguage fromGameCode(String code) {
        AppLanguage known = knownGameCode(code);
        return known != null ? known : US;
    }

    /**
     * As {@link #fromGameCode}, but null for a language the app has no texts in (FAF ships Tamazight, "TZM").
     */
    static AppLanguage knownGameCode(String code) {
        if (code == null) {
            return null;
        }
        String normalized = code.trim().replace('_', '-').toUpperCase(Locale.ROOT);
        for (AppLanguage lang : values()) {
            if (lang.gameCode.equals(normalized)) {
                return lang;
            }
        }
        return switch (normalized) {
            case "EN" -> US;
            case "CS" -> CZ;
            case "ZH", "ZH-CN", "ZH-HANS", "ZH-SG" -> CN;
            case "ZH-TW", "ZH-HK", "ZH-MO", "ZH-HANT" -> TW;
            default -> null;
        };
    }

    /**
     * Resolves a comma-separated BCP-47 locale list (e.g. {@code "uk-UA,ru-RU"}) to the first supported language,
     * falling back to {@link #US}.
     */
    static AppLanguage fromLanguageTags(String tags) {
        if (tags == null || tags.isEmpty()) {
            return US;
        }
        String[] entries = tags.split(",");
        for (String raw : entries) {
            String tag = raw.trim().replace('_', '-').toLowerCase(Locale.ROOT);
            if (tag.isEmpty()) {
                continue;
            }
            String[] parts = tag.split("-");
            String primary = parts[0];
            AppLanguage match = switch (primary) {
                case "en" -> US;
                case "ru" -> RU;
                case "de" -> DE;
                case "fr" -> FR;
                case "es" -> ES;
                case "it" -> IT;
                case "pl" -> PL;
                case "cs", "cz" -> CZ;
                case "ko" -> KO;
                case "zh" -> resolveChinese(parts);
                default -> null;
            };
            if (match != null) {
                return match;
            }
        }
        return US;
    }

    private static AppLanguage resolveChinese(String[] parts) {
        for (int i = 1; i < parts.length; i++) {
            String sub = parts[i];
            if ("hant".equals(sub) || "tw".equals(sub) || "hk".equals(sub) || "mo".equals(sub)) {
                return TW;
            }
        }
        return CN;
    }

    /**
     * The language currently applied to the Android UI.
     */
    static AppLanguage current(Context context) {
        LocaleManager locales = context.getSystemService(LocaleManager.class);
        if (locales != null) {
            LocaleList appLocales = locales.getApplicationLocales();
            if (!appLocales.isEmpty()) {
                return fromLanguageTags(appLocales.toLanguageTags());
            }
        }
        return fromGameCode(context.getString(R.string.lang_button));
    }

    /**
     * Records an explicit language pick on the setup screen so the next game start applies it over Game.prefs.
     */
    static void chooseInSetup(Context context, AppLanguage lang) {
        prefs(context).edit().putString(KEY_PENDING_GAME_LANG, lang.gameCode).apply();
        applyAppLocale(context, lang);
    }

    /**
     * Updates Android's per-app locale to match a language chosen in the game; one the app lacks changes nothing.
     */
    static void syncFromGame(Context context, String gameCode) {
        AppLanguage target = knownGameCode(gameCode);
        if (target == null) {
            return;
        }
        prefs(context).edit().remove(KEY_PENDING_GAME_LANG).apply();
        applyAppLocale(context, target);
    }

    /**
     * Returns the startup language code for the game engine. A leading {@code '!'} marks an explicit choice made on
     * the setup screen that should override any existing {@code Game.prefs} value once.
     */
    static String takeStartupLanguage(Context context) {
        SharedPreferences shared = prefs(context);
        String pending = shared.getString(KEY_PENDING_GAME_LANG, null);
        if (pending != null && !pending.isEmpty()) {
            shared.edit().remove(KEY_PENDING_GAME_LANG).apply();
            return "!" + fromGameCode(pending).gameCode;
        }
        return current(context).gameCode;
    }

    private static void applyAppLocale(Context context, AppLanguage lang) {
        LocaleManager locales = context.getSystemService(LocaleManager.class);
        if (locales == null) {
            return;
        }
        LocaleList appLocales = locales.getApplicationLocales();
        if (!appLocales.isEmpty()) {
            if (fromLanguageTags(appLocales.toLanguageTags()) == lang) {
                return;
            }
        } else if (fromGameCode(context.getString(R.string.lang_button)) == lang) {
            return;
        }
        locales.setApplicationLocales(LocaleList.forLanguageTags(lang.bcp47Tag));
    }

    private static SharedPreferences prefs(Context context) {
        return context.getSharedPreferences(PREFS, Context.MODE_PRIVATE);
    }
}
