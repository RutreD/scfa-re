package dev.draiget.scfare;

import static org.junit.Assert.*;

import android.content.Intent;

import org.junit.Test;

public class SetupActivityTest {
    @Test public void firstLaunchWhenNotReadyStaysOnSetup() {
        assertFalse(SetupActivity.shouldAutoPlay(false, false, Intent.ACTION_MAIN, 0));
    }

    @Test public void normalLaunchWhenReadyAutoPlays() {
        assertTrue(SetupActivity.shouldAutoPlay(true, false, Intent.ACTION_MAIN, 0));
    }

    @Test public void recreationAfterShowingPageStaysOnSetup() {
        assertFalse(SetupActivity.shouldAutoPlay(true, true, Intent.ACTION_MAIN, 0));
        assertFalse(SetupActivity.shouldAutoPlay(true, true, null, 0));
    }

    @Test public void gameFilesIntentStaysOnSetupUnlessFromHistory() {
        assertFalse(SetupActivity.shouldAutoPlay(true, false, SetupActivity.ACTION_GAME_FILES, 0));
        assertTrue(SetupActivity.shouldAutoPlay(
            true, false, SetupActivity.ACTION_GAME_FILES, Intent.FLAG_ACTIVITY_LAUNCHED_FROM_HISTORY));
    }

    @Test public void gameFilesFromHistoryStaysOnSetupOncePageWasShown() {
        assertFalse(SetupActivity.shouldAutoPlay(
            true, true, SetupActivity.ACTION_GAME_FILES, Intent.FLAG_ACTIVITY_LAUNCHED_FROM_HISTORY));
    }
}
