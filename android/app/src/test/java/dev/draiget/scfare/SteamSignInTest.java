package dev.draiget.scfare;

import static org.junit.Assert.*;

import org.junit.Before;
import org.junit.Test;

import java.nio.charset.StandardCharsets;
import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.Deque;
import java.util.List;

public class SteamSignInTest {
    private static final int DONE = SteamDownload.DONE;
    private static final int WAITING = SteamDownload.WAITING;

    /**
     * Steam's answers in the order they are asked for; every kind of call says so in `told`.
     */
    private final Deque<Integer> answers = new ArrayDeque<>();
    private final List<String> told = new ArrayList<>();
    private String link = "https://s.team/q/1/a";
    private boolean interacted;
    private byte[] seenPassword;
    private SteamSignIn signIn;
    /**
     * What the player does at each of the page's changes, one after the other.
     */
    private final Deque<Runnable> taps = new ArrayDeque<>();

    private final SteamSignIn.Steam steam = new SteamSignIn.Steam() {
        private int answer(String call) {
            told.add(call);
            assertFalse("Steam is asked more than the test expects: " + told, answers.isEmpty());
            return answers.remove();
        }

        @Override public int startQr() {
            return answer("startQr");
        }

        @Override public int startPassword(byte[] name, byte[] password) {
            seenPassword = password;
            return answer("startPassword " + new String(name, StandardCharsets.UTF_8) + " "
                + new String(password, StandardCharsets.UTF_8));
        }

        @Override public int giveCode(String code) {
            return answer("giveCode " + code);
        }

        @Override public int ask() {
            return answer("ask");
        }

        @Override public String qrLink() {
            return link;
        }

        @Override public int guard() {
            return SteamDownload.GUARD_CODE;
        }

        @Override public boolean hadInteraction() {
            return interacted;
        }

        @Override public long pauseMs() {
            return 0;
        }
    };

    private final SteamSignIn.Page page = new SteamSignIn.Page() {
        @Override public void qr(String shown) {
            told.add("qr " + shown);
            if (shown != null) {
                tap();
            }
        }

        @Override public void qrScanned() {
            told.add("qrScanned");
        }

        @Override public void confirm(int guard) {
            told.add("confirm " + guard);
            tap();
        }

        @Override public void problem(SteamDownload.Problem problem) {
            told.add("problem " + problem);
            tap();
        }

        private void tap() {
            if (!taps.isEmpty()) {
                taps.remove().run();
            }
        }
    };

    @Before public void setUp() {
        signIn = new SteamSignIn(steam, page);
    }

    private void steamSays(int... numbers) {
        for (int number : numbers) {
            answers.add(number);
        }
    }

    private void password() {
        signIn.password("me".getBytes(StandardCharsets.UTF_8), "secret".getBytes(StandardCharsets.UTF_8));
    }

    @Test(timeout = 10_000) public void anApprovedCodeSignsIn() {
        steamSays(DONE, WAITING, DONE);
        assertTrue(signIn.run());
        assertEquals(List.of("startQr", "qr https://s.team/q/1/a", "ask", "ask"), told);
    }

    @Test(timeout = 10_000) public void aChangedLinkIsShownAgain() {
        taps.add(() -> link = "https://s.team/q/1/b");
        steamSays(DONE, WAITING, WAITING, DONE);
        assertTrue(signIn.run());
        assertEquals(List.of("startQr", "qr https://s.team/q/1/a", "ask", "qr https://s.team/q/1/b", "ask", "ask"),
            told);
    }

    @Test(timeout = 10_000) public void remoteInteractionIsReportedOnce() {
        taps.add(() -> interacted = true);
        steamSays(DONE, WAITING, WAITING, DONE);
        assertTrue(signIn.run());
        assertEquals(List.of("startQr", "qr https://s.team/q/1/a", "ask", "qrScanned", "ask", "ask"), told);
    }

    @Test(timeout = 10_000) public void withoutAutoQrStartsAtPasswordAndReturnsThereOnFailure() {
        List<String> events = new ArrayList<>();
        SteamSignIn[] holder = new SteamSignIn[1];
        SteamSignIn passwordFirst = new SteamSignIn(steam, new SteamSignIn.Page() {
            @Override public void qr(String shown) {
                events.add("qr " + shown);
            }

            @Override public void passwordForm() {
                events.add("passwordForm");
            }

            @Override public void confirm(int guard) {
                events.add("confirm " + guard);
            }

            @Override public void problem(SteamDownload.Problem problem) {
                events.add("problem " + problem);
                holder[0].end();
            }
        }, false);
        holder[0] = passwordFirst;
        passwordFirst.password("me".getBytes(StandardCharsets.UTF_8), "wrong".getBytes(StandardCharsets.UTF_8));
        steamSays(SteamDownload.Problem.PASSWORD.ordinal());
        assertFalse(passwordFirst.run());
        assertEquals(List.of("passwordForm", "problem PASSWORD"), events);
        assertEquals(List.of("startPassword me wrong"), told);
    }

    @Test(timeout = 10_000) public void aShortGapInTheNetworkEndsNothing() {
        int network = SteamDownload.Problem.NETWORK.ordinal();
        steamSays(DONE, network, network, network, network, WAITING, network, DONE);
        assertTrue(signIn.run());
        assertFalse(told.contains("problem NETWORK"));
    }

    @Test(timeout = 10_000) public void aLongGapEndsTheCodeUntilThePlayerWantsANewOne() {
        int network = SteamDownload.Problem.NETWORK.ordinal();
        steamSays(DONE);
        for (int i = 0; i < SteamSignIn.MOST_MISSES; i++) {
            steamSays(network);
        }
        steamSays(DONE, DONE);
        taps.add(() -> {});
        taps.add(signIn::newQr);
        assertTrue(signIn.run());
        assertEquals("problem NETWORK", told.get(told.size() - 4));
        assertEquals("qr null", told.get(told.size() - 5));
    }

    @Test(timeout = 10_000) public void aWrongPasswordIsAskedForAgainBesideANewCode() {
        taps.add(this::password);
        taps.add(() -> {});
        taps.add(this::password);
        steamSays(DONE, SteamDownload.Problem.PASSWORD.ordinal(), DONE, DONE, DONE);
        assertTrue(signIn.run());
        assertEquals(List.of("startQr", "qr https://s.team/q/1/a", "startPassword me secret", "startQr",
            "qr https://s.team/q/1/a", "problem PASSWORD", "startPassword me secret", "confirm 1", "ask"), told);
    }

    @Test(timeout = 10_000) public void aWrongCodeLeavesTheSignInWaitingForAnother() {
        taps.add(this::password);
        taps.add(() -> signIn.code("11111"));
        taps.add(() -> signIn.code("22222"));
        steamSays(DONE, DONE, SteamDownload.Problem.CODE.ordinal(), DONE, DONE);
        assertTrue(signIn.run());
        assertEquals(List.of("giveCode 11111", "problem CODE", "giveCode 22222", "ask"),
            told.subList(told.size() - 4, told.size()));
    }

    @Test(timeout = 10_000) public void aSignInThatRanOutBeginsAgain() {
        taps.add(this::password);
        taps.add(() -> {});
        taps.add(() -> {});
        taps.add(signIn::end);
        steamSays(DONE, DONE, SteamDownload.Problem.EXPIRED.ordinal(), DONE);
        assertFalse(signIn.run());
        assertEquals(List.of("ask", "startQr", "qr https://s.team/q/1/a", "problem EXPIRED"),
            told.subList(told.size() - 4, told.size()));
    }

    @Test(timeout = 10_000) public void noPasswordStaysInMemory() {
        taps.add(this::password);
        taps.add(signIn::end);
        steamSays(DONE, DONE);
        assertFalse(signIn.run());
        assertArrayEquals(new byte[6], seenPassword);

        byte[] unused = {1, 2, 3};
        signIn = new SteamSignIn(steam, page);
        taps.add(() -> {
            signIn.password(new byte[0], unused);
            signIn.end();
        });
        steamSays(DONE);
        assertFalse(signIn.run());
        assertArrayEquals(new byte[3], unused);
    }
}
