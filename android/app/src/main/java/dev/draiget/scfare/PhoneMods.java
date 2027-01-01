package dev.draiget.scfare;

import java.io.File;

/**
 * The mods on the phone, as a computer's share finds and leaves them (docs/playing/PHONE_SHARE.md): the player's own, and in
 * shared-mods/ a transfer's that wait for the launcher's next start (src/moho/app/SharedMods.h). Only files, so its
 * tests need no phone.
 */
final class PhoneMods {
    /**
     * Where the game keeps the player's mods, in the app's folder.
     */
    private static final String OWN = "Documents/My Games/Gas Powered Games/Supreme Commander Forged Alliance/mods";
    private static final String SHARED = "shared-mods";
    /**
     * The player's own that a transfer's were to take the place of, while a start that was cut off left them there.
     */
    private static final String ASIDE = SHARED + ".replaced";

    private PhoneMods() {}

    /**
     * Where a transfer's mods wait.
     */
    static File shared(File home) {
        return new File(home, SHARED);
    }

    /**
     * Whether the player has mods, UI mods or others, or a transfer's wait. A list with no mod beside it is none.
     */
    static boolean any(File home) {
        return hasFolder(new File(home, OWN)) || hasFolder(shared(home)) || hasFolder(new File(home, ASIDE));
    }

    /**
     * Whether what a transfer brought takes the place of what waits: with a mod that is in `whole`, or else, when the
     * computer is still there (not `gone`), its list alone where no mod waits, as the launcher names the mods that
     * didn't come along by it.
     */
    static boolean replaces(File home, boolean whole, boolean gone) {
        return whole || (!gone && !hasFolder(shared(home)));
    }

    private static boolean hasFolder(File parent) {
        File[] entries = parent.listFiles();
        if (entries != null) {
            for (File entry : entries) {
                if (entry.isDirectory()) {
                    return true;
                }
            }
        }
        return false;
    }
}
