package dev.draiget.scfare;

import android.content.Context;

import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.Locale;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/**
 * Reads the launcher look ({@code scfa_launcher_look}) saved by the game in {@code Game.prefs}, so the native setup
 * page matches the player's choice when set to {@code metal} (defaulting to Modern on Android, like {@code look.lua}).
 */
final class LauncherLook {
    private static final String PREFS_REL_PATH =
        ".local/share/Gas Powered Games/Supreme Commander Forged Alliance/Game.prefs";
    private static final Pattern LOOK_LINE =
        Pattern.compile("\\bscfa_launcher_look\\s*=\\s*['\"]([^'\"]+)['\"]", Pattern.CASE_INSENSITIVE);

    private LauncherLook() {}

    static boolean isMetal(Context context) {
        if (context == null) {
            return false;
        }
        File home = GameFiles.home(context);
        if (home == null) {
            return false;
        }
        File prefs = new File(home, PREFS_REL_PATH);
        if (!prefs.isFile() || prefs.length() > 8L * 1024L * 1024L) {
            return false;
        }
        try {
            String text = Files.readString(prefs.toPath(), StandardCharsets.UTF_8);
            return "metal".equals(parseLook(text));
        } catch (IOException | SecurityException ignored) {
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
