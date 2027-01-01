package dev.draiget.scfare;

import static org.junit.Assert.*;

import org.junit.Test;

public class AppLanguageTest {
    @Test public void mapsAllSupportedGameCodesAndCases() {
        assertEquals(AppLanguage.US, AppLanguage.fromGameCode("US"));
        assertEquals(AppLanguage.US, AppLanguage.fromGameCode("us"));
        assertEquals(AppLanguage.RU, AppLanguage.fromGameCode("ru"));
        assertEquals(AppLanguage.DE, AppLanguage.fromGameCode("DE"));
        assertEquals(AppLanguage.FR, AppLanguage.fromGameCode("fr"));
        assertEquals(AppLanguage.ES, AppLanguage.fromGameCode("Es"));
        assertEquals(AppLanguage.IT, AppLanguage.fromGameCode("it"));
        assertEquals(AppLanguage.PL, AppLanguage.fromGameCode("PL"));
        assertEquals(AppLanguage.CZ, AppLanguage.fromGameCode("cz"));
        assertEquals(AppLanguage.CN, AppLanguage.fromGameCode("CN"));
        assertEquals(AppLanguage.TW, AppLanguage.fromGameCode("tw"));
        assertEquals(AppLanguage.KO, AppLanguage.fromGameCode("ko"));
    }

    @Test public void mapsAliasesAndFallsBackToEnglish() {
        assertEquals(AppLanguage.US, AppLanguage.fromGameCode("en"));
        assertEquals(AppLanguage.CZ, AppLanguage.fromGameCode("cs"));
        assertEquals(AppLanguage.CN, AppLanguage.fromGameCode("zh"));
        assertEquals(AppLanguage.CN, AppLanguage.fromGameCode("zh-CN"));
        assertEquals(AppLanguage.CN, AppLanguage.fromGameCode("zh_Hans"));
        assertEquals(AppLanguage.TW, AppLanguage.fromGameCode("zh-TW"));
        assertEquals(AppLanguage.TW, AppLanguage.fromGameCode("zh-HK"));
        assertEquals(AppLanguage.TW, AppLanguage.fromGameCode("zh-MO"));
        assertEquals(AppLanguage.TW, AppLanguage.fromGameCode("zh-Hant"));

        assertEquals(AppLanguage.US, AppLanguage.fromGameCode(null));
        assertEquals(AppLanguage.US, AppLanguage.fromGameCode(""));
        assertEquals(AppLanguage.US, AppLanguage.fromGameCode("   "));
        assertEquals(AppLanguage.US, AppLanguage.fromGameCode("TZM"));
        assertEquals(AppLanguage.US, AppLanguage.fromGameCode("xx"));
    }

    @Test public void aGameLanguageTheAppLacksIsNoneOfItsOwn() {
        assertNull(AppLanguage.knownGameCode("TZM"));
        assertNull(AppLanguage.knownGameCode(""));
        assertNull(AppLanguage.knownGameCode(null));
        assertEquals(AppLanguage.KO, AppLanguage.knownGameCode("ko"));
        assertEquals(AppLanguage.US, AppLanguage.knownGameCode("us"));
    }

    @Test public void resolvesLanguageTagsByPriorityAndVariants() {
        assertEquals(AppLanguage.RU, AppLanguage.fromLanguageTags("ru-RU"));
        assertEquals(AppLanguage.RU, AppLanguage.fromLanguageTags("uk-UA,ru-RU"));
        assertEquals(AppLanguage.DE, AppLanguage.fromLanguageTags("ja-JP,de-DE"));
        assertEquals(AppLanguage.CZ, AppLanguage.fromLanguageTags("cs-CZ"));
        assertEquals(AppLanguage.CN, AppLanguage.fromLanguageTags("zh-CN"));
        assertEquals(AppLanguage.CN, AppLanguage.fromLanguageTags("zh-Hans-SG"));
        assertEquals(AppLanguage.TW, AppLanguage.fromLanguageTags("zh-TW"));
        assertEquals(AppLanguage.TW, AppLanguage.fromLanguageTags("zh-Hant-HK"));
        assertEquals(AppLanguage.TW, AppLanguage.fromLanguageTags("zh-MO"));
        assertEquals(AppLanguage.KO, AppLanguage.fromLanguageTags("ko_KR"));
        assertEquals(AppLanguage.US, AppLanguage.fromLanguageTags("ar-EG,en-GB"));
        assertEquals(AppLanguage.US, AppLanguage.fromLanguageTags("uk-UA,ar-EG"));
        assertEquals(AppLanguage.US, AppLanguage.fromLanguageTags(""));
        assertEquals(AppLanguage.US, AppLanguage.fromLanguageTags(null));
    }
}
