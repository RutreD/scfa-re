package dev.draiget.scfare;

import android.content.Context;
import android.util.Log;

import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.Locale;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/**
 * Reads the launcher look ({@code scfa_launcher_look}) saved by the game in {@code Game.prefs}, so the native setup
 * and sign-in pages match the player's choice when set to {@code metal} (defaulting to Modern on Android).
 * On Android {@code ClientMainPosix.cpp} points {@code XDG_DATA_HOME} to {@code context.getFilesDir()}.
 */
final class LauncherLook {
    private static final String TAG = "scfa";
    private static final String PREFS_SUBPATH =
        "Gas Powered Games/Supreme Commander Forged Alliance/Game.prefs";
    private static final Pattern LOOK_LINE =
        Pattern.compile("(?:\\['scfa_launcher_look'\\]|\\[\"scfa_launcher_look\"\\]|\\bscfa_launcher_look)\\s*=\\s*['\"]([^'\"]+)['\"]",
            Pattern.CASE_INSENSITIVE);

    private LauncherLook() {}

    static boolean isMetal(Context context) {
        if (context == null) {
            return false;
        }
        File internal = new File(context.getFilesDir(), PREFS_SUBPATH);
        if (readIsMetal(internal)) {
            return true;
        }
        if (internal.isFile()) {
            return false;
        }
        File home = GameFiles.home(context);
        if (home != null) {
            File fallback = new File(home, ".local/share/" + PREFS_SUBPATH);
            return readIsMetal(fallback);
        }
        return false;
    }

    private static boolean readIsMetal(File prefs) {
        if (!prefs.isFile() || prefs.length() > 8L * 1024L * 1024L) {
            return false;
        }
        try {
            String text = Files.readString(prefs.toPath(), StandardCharsets.UTF_8);
            String look = parseLook(text);
            Log.i(TAG, "LauncherLook: " + look + " from " + prefs.getPath());
            return "metal".equals(look);
        } catch (IOException | SecurityException e) {
            Log.w(TAG, "LauncherLook: could not read " + prefs.getPath(), e);
            return false;
        }
    }

    static String parseLook(String prefsText) {
        if (prefsText == null || prefsText.isEmpty()) {
            return "modern";
        }
        Matcher matcher = LOOK_LINE.matcher(prefsText);
        String found = null;
        while (matcher.find()) {
            found = matcher.group(1).trim().toLowerCase(Locale.ROOT);
        }
        return "metal".equals(found) ? "metal" : "modern";
    }
}
