package dev.draiget.scfare;

import static org.junit.Assert.*;

import org.junit.Test;

import java.nio.charset.StandardCharsets;
import java.util.HashSet;
import java.util.Set;

public class SteamDownloadTest {
    /**
     * Steam's names of the languages that Forged Alliance has files in there.
     */
    private static final Set<String> ON_STEAM = Set.of("english", "french", "italian", "german", "spanish", "tchinese",
        "czech", "polish", "russian");

    @Test public void everyLanguageOfTheAppIsOneSteamHas() {
        for (AppLanguage language : AppLanguage.values()) {
            assertTrue(language + " is " + language.steamName, ON_STEAM.contains(language.steamName));
        }
        assertEquals("german", AppLanguage.DE.steamName);
        assertEquals("french", AppLanguage.FR.steamName);
        assertEquals("italian", AppLanguage.IT.steamName);
        assertEquals("spanish", AppLanguage.ES.steamName);
        assertEquals("tchinese", AppLanguage.TW.steamName);
        assertEquals("czech", AppLanguage.CZ.steamName);
        assertEquals("polish", AppLanguage.PL.steamName);
        assertEquals("russian", AppLanguage.RU.steamName);
        assertEquals("english", AppLanguage.US.steamName);
        assertEquals("english", AppLanguage.CN.steamName);
        assertEquals("english", AppLanguage.KO.steamName);
    }

    /**
     * The numbers of src/steampipe/Failure.h, which SteamAndroid.cpp holds on its side.
     */
    @Test public void problemsHaveTheNumbersOfTheNativeSide() {
        SteamDownload.Problem[] inOrder = {SteamDownload.Problem.NETWORK, SteamDownload.Problem.PASSWORD,
            SteamDownload.Problem.CODE, SteamDownload.Problem.TOO_MANY, SteamDownload.Problem.EXPIRED,
            SteamDownload.Problem.NOT_OWNED, SteamDownload.Problem.NO_ROOM, SteamDownload.Problem.DISK,
            SteamDownload.Problem.STOPPED, SteamDownload.Problem.REFUSED, SteamDownload.Problem.MALFORMED};
        assertEquals(inOrder.length, SteamDownload.Problem.values().length);
        for (int i = 0; i < inOrder.length; i++) {
            assertSame(inOrder[i], SteamDownload.Problem.of(i));
        }
        assertSame(SteamDownload.Problem.MALFORMED, SteamDownload.Problem.of(inOrder.length));
        assertSame(SteamDownload.Problem.MALFORMED, SteamDownload.Problem.of(SteamDownload.WAITING));
    }

    @Test public void everyProblemHasItsOwnText() {
        Set<Integer> texts = new HashSet<>();
        for (SteamDownload.Problem problem : SteamDownload.Problem.values()) {
            assertTrue(problem + " shares its text", texts.add(problem.text));
            assertEquals(problem + "", problem == SteamDownload.Problem.STOPPED, problem.text == 0);
        }
    }

    @Test public void thePlayerIsToldWhatSteamAsksFor() {
        int code = SteamDownload.GUARD_CODE;
        int mail = SteamDownload.GUARD_MAIL;
        int approval = SteamDownload.GUARD_APPROVAL;
        assertEquals(R.string.steam_confirm_app, SteamSignInActivity.how(approval));
        assertEquals(R.string.steam_confirm_app_or_code, SteamSignInActivity.how(code | approval));
        assertEquals(R.string.steam_confirm_code, SteamSignInActivity.how(code));
        assertEquals(R.string.steam_confirm_mail, SteamSignInActivity.how(code | mail));
        assertEquals(R.string.steam_confirm_other, SteamSignInActivity.how(0));
    }

    @Test public void aPasswordGoesOutAsUtf8() {
        String password = "pä$$ wörd 密 \uD83D\uDE00";
        assertArrayEquals(password.getBytes(StandardCharsets.UTF_8), SteamSignInActivity.utf8(password));
        assertArrayEquals(new byte[0], SteamSignInActivity.utf8(""));
    }
}
