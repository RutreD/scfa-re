package dev.draiget.scfare;

import android.content.ContentResolver;
import android.content.Context;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.content.res.AssetManager;
import android.database.Cursor;
import android.net.Uri;
import android.os.Environment;
import android.os.ParcelFileDescriptor;
import android.os.StatFs;
import android.provider.DocumentsContract;
import android.system.ErrnoException;
import android.system.Os;
import android.system.StructStat;
import android.text.format.Formatter;
import android.util.Log;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collection;
import java.util.Collections;
import java.util.Comparator;
import java.util.Enumeration;
import java.util.HashSet;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Set;
import java.util.TreeMap;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.function.BooleanSupplier;
import java.util.function.Function;
import java.util.regex.Matcher;
import java.util.regex.Pattern;
import java.util.zip.CRC32;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;

/**
 * The game's files on the phone, laid out as tools/release/linux/scfa-launch lays them out on Linux. The engine finds
 * the user's folders under HOME (platform/posix/Win32Shim.cpp; FAF's data folder is ~/.faforever,
 * moho/app/LauncherPaths.h), which the game sets to the app's external files folder: Forged Alliance's files, copied
 * from the folder the player chooses, unpacked from a zip, rar or 7z of it or taken from a computer's share (PcShare),
 * go into fa/ there, FAF's, downloaded from FAF (FafFiles), into faf/ (visible on Android, falling back to legacy
 * .faforever/ in moho/app/LauncherPaths.cpp), with a fa_path.lua naming fa/. Each
 * import fills a ".part" folder beside the one it is for, and what is there already stays as it is until the new files
 * are all in (put). The engine's own files (the scfa folder, scfa-lua.nx2, scfa-ui.nx2), which it finds next to its
 * executable, come from the app's assets into engine/ of the app's private files, beside the program path the game
 * names.
 */
final class GameFiles {
    /**
     * Forged Alliance's folders the game reads (FAF's init_faf.lua mounts them from fa_path); its bin is Windows'.
     */
    private static final String[] FA_FOLDERS = {"gamedata", "fonts", "sounds", "movies", "maps"};
    /**
     * The room a copy leaves free on the device.
     */
    private static final long ROOM_KEPT = 256L * 1024 * 1024;
    /**
     * How far below the chosen folder Forged Alliance's is looked for, and at most how many folders are listed.
     */
    private static final int SEARCH_DEPTH = 3;
    private static final int SEARCH_FOLDERS = 2000;
    private static final int MAX_SCAN_DEPTH = 16;
    static final String FAF_DIR = "faf";
    private static final String LEGACY_FAF_DIR = ".faforever";
    private static final String STORAGE_PREFS = "storage";
    private static final String KEY_HOME_PATH = "home_path";
    private static final String KEY_VERIFY_HOME = "verify_home";
    private static final String KEY_VERIFY_TIME = "verify_time";
    private static final String KEY_VERIFY_FA_TIME = "verify_fa_time";
    private static final String KEY_VERIFY_FAF_TIME = "verify_faf_time";
    private static final String KEY_VERIFY_FA_ISSUES = "verify_fa_issues";
    private static final String KEY_VERIFY_FAF_ISSUES = "verify_faf_issues";
    private static final String KEY_VERIFY_BROKEN = "verify_broken";
    private static final String REPAIR_MARKER = ".steam_repair";
    private static final Pattern FA_PATH_LINE = Pattern.compile("(?m)^(fa_path\\s*=\\s*)\"((?:\\\\.|[^\"\\\\])*)\"");

    // How unpackArchive ended: FaUnpack::End's numbers (src/update/FaArchive.h).
    private static final int UNPACK_DONE = 0;
    private static final int UNPACK_NOT_FA = 1;
    private static final int UNPACK_ENCRYPTED = 2;
    private static final int UNPACK_NO_ROOM = 3;
    private static final int UNPACK_STOPPED = 5;

    enum Kind { FA, FAF }

    /**
     * Held while an import runs and while what one left is removed. A page that was closed takes a moment to stop its
     * import, and one started on the next page would fill the same ".part" folder meanwhile.
     */
    static final Object IMPORT = new Object();

    private static final String TAG = "scfa";

    /**
     * How a copy ended: OK, or why not.
     */
    static final class Result {
        /**
         * GONE: a failure because the computer no longer answers, so another try would only wait as long again.
         */
        enum Status { OK, NOT_GAME_FOLDER, ENCRYPTED, NO_ROOM, FAILED, GONE, CANCELLED }

        final Status status;
        /**
         * NO_ROOM: the bytes still needed; FAILED, GONE: the reason; ENCRYPTED: the file that needs a password; OK of
         * receiveMods: the mods left out, a line each with why; OK of receive: the files left out, a line each.
         */
        final long bytes;
        final String reason;

        private Result(Status status, long bytes, String reason) {
            this.status = status;
            this.bytes = bytes;
            this.reason = reason;
        }

        static Result of(Status status) {
            return new Result(status, 0, "");
        }

        static Result noRoom(long bytes) {
            return new Result(Status.NO_ROOM, bytes, "");
        }

        static Result failed(String reason) {
            return new Result(Status.FAILED, 0, reason);
        }

        static Result gone(String reason) {
            return new Result(Status.GONE, 0, reason);
        }

        static Result encrypted(String file) {
            return new Result(Status.ENCRYPTED, 0, file);
        }
    }

    /**
     * The outcome of a full integrity verification across installed game archives (optionally against a PC offer).
     */
    static final class VerifyResult {
        final boolean cancelled;
        final int archivesChecked;
        final long bytesChecked;
        final List<String> brokenPaths;
        final List<String> missingItems;
        final boolean repairedFaPath;
        final int filesChecked;
        final long repairBytes;

        VerifyResult(boolean cancelled, int archivesChecked, long bytesChecked,
                     List<String> brokenPaths, List<String> missingItems, boolean repairedFaPath,
                     int filesChecked, long repairBytes) {
            this.cancelled = cancelled;
            this.archivesChecked = archivesChecked;
            this.bytesChecked = bytesChecked;
            this.brokenPaths = brokenPaths;
            this.missingItems = missingItems;
            this.repairedFaPath = repairedFaPath;
            this.filesChecked = filesChecked;
            this.repairBytes = repairBytes;
        }

        boolean isOk() {
            return !cancelled && brokenPaths.isEmpty() && missingItems.isEmpty();
        }

        boolean hasFaIssues() {
            return faIssueCount() > 0;
        }

        boolean hasFafIssues() {
            return fafIssueCount() > 0;
        }

        int faIssueCount() {
            return issues(Kind.FA);
        }

        int fafIssueCount() {
            return issues(Kind.FAF);
        }

        private int issues(Kind kind) {
            int count = 0;
            for (String path : brokenPaths) {
                count += isOf(kind, path) ? 1 : 0;
            }
            for (String path : missingItems) {
                count += isOf(kind, path) ? 1 : 0;
            }
            return count;
        }
    }

    /**
     * Whether `path`, as a verification names it (its folder first), is one of `kind`'s files.
     */
    private static boolean isOf(Kind kind, String path) {
        return kind == Kind.FA ? path.startsWith("fa/")
            : path.startsWith(FAF_DIR + "/") || path.startsWith(LEGACY_FAF_DIR + "/");
    }

    /**
     * Whether a verification found `path` of FAF's data folder damaged.
     */
    static boolean isBrokenFaf(Set<String> broken, String path) {
        return broken != null && (broken.contains(FAF_DIR + "/" + path) || broken.contains(LEGACY_FAF_DIR + "/" + path));
    }

    /**
     * A copy's or a download's progress, from 0 to `total` bytes (-1: the total isn't known).
     */
    interface Progress {
        void copied(long bytes, long total);

        default void copied(long bytes, long total, int filesDone, int filesTotal) {
            copied(bytes, total);
        }
    }

    private GameFiles() {}

    static File defaultHome(Context context) {
        File external = context.getExternalFilesDir(null);
        return external != null ? external : context.getFilesDir();
    }

    static String customHome(Context context) {
        String path = context.getSharedPreferences(STORAGE_PREFS, Context.MODE_PRIVATE).getString(KEY_HOME_PATH, null);
        return path != null && !path.isEmpty() ? path : null;
    }

    static boolean isCustomHome(Context context) {
        return customHome(context) != null;
    }

    static void setCustomHome(Context context, String path) {
        SharedPreferences.Editor editor = context.getSharedPreferences(STORAGE_PREFS, Context.MODE_PRIVATE).edit();
        String trimmed = path != null ? path.trim() : "";
        if (trimmed.isEmpty()) {
            editor.remove(KEY_HOME_PATH);
        } else {
            editor.putString(KEY_HOME_PATH, trimmed);
        }
        editor.commit();
    }

    static boolean hasAllFilesAccess() {
        return Environment.isExternalStorageManager();
    }

    static boolean storageAccessible(Context context) {
        return !isCustomHome(context) || hasAllFilesAccess();
    }

    static File home(Context context) {
        String custom = customHome(context);
        return custom != null ? new File(custom) : defaultHome(context);
    }

    /**
     * Free bytes on the filesystem backing `folder` (walking up until an existing parent is found), or -1.
     */
    static long availableBytes(File folder) {
        File dir = folder;
        while (dir != null && !dir.exists()) {
            dir = dir.getParentFile();
        }
        if (dir == null) {
            return -1L;
        }
        try {
            return new StatFs(dir.getPath()).getAvailableBytes();
        } catch (IllegalArgumentException e) {
            return -1L;
        }
    }

    /**
     * Turns a Storage Access Framework tree URI from Android's external storage provider into a real filesystem path
     * that the native engine can open with POSIX calls, or null if the URI is not a valid subfolder on device storage.
     */
    static File resolveSharedFolder(Uri tree, File primaryRoot, File storageRoot) {
        if (tree == null || !"com.android.externalstorage.documents".equals(tree.getAuthority())) {
            return null;
        }
        String docId;
        try {
            docId = DocumentsContract.getTreeDocumentId(tree);
        } catch (IllegalArgumentException e) {
            return null;
        }
        return resolveDocumentId(docId, primaryRoot, storageRoot);
    }

    static File resolveDocumentId(String docId, File primaryRoot, File storageRoot) {
        if (docId == null || docId.isEmpty()) {
            return null;
        }
        int colon = docId.indexOf(':');
        if (colon <= 0) {
            return null;
        }
        String volume = docId.substring(0, colon);
        String relative = docId.substring(colon + 1);
        while (relative.endsWith("/")) {
            relative = relative.substring(0, relative.length() - 1);
        }
        if (relative.isEmpty() || relative.startsWith("/") || !staysInside(relative)) {
            return null;
        }
        if ("primary".equalsIgnoreCase(volume)) {
            return new File(primaryRoot, relative);
        }
        if (volume.contains("/") || volume.contains("\\") || volume.contains("\0")
            || volume.equals(".") || volume.equals("..")) {
            return null;
        }
        File mount = new File(storageRoot, volume);
        if (!mount.isDirectory()) {
            return null;
        }
        return new File(mount, relative);
    }

    enum FolderState { MISSING_OR_EMPTY, HAS_GAME_FILES, NON_EMPTY_OTHER }

    /**
     * Inspects whether a directory is missing/empty, holds FA/FAF game files, or contains unrelated entries.
     */
    static FolderState inspectFolder(File dir) {
        if (dir == null || !dir.isDirectory()) {
            return FolderState.MISSING_OR_EMPTY;
        }
        File[] children = dir.listFiles();
        if (children == null || children.length == 0) {
            return FolderState.MISSING_OR_EMPTY;
        }
        if (new File(new File(dir, "fa"), "gamedata").isDirectory()
            || new File(new File(new File(dir, FAF_DIR), "bin"), "init_faf.lua").isFile()
            || new File(new File(dir, FAF_DIR), "gamedata").isDirectory()
            || new File(new File(new File(dir, LEGACY_FAF_DIR), "bin"), "init_faf.lua").isFile()
            || new File(new File(dir, LEGACY_FAF_DIR), "gamedata").isDirectory()) {
            return FolderState.HAS_GAME_FILES;
        }
        return FolderState.NON_EMPTY_OTHER;
    }

    /**
     * Extracts and unescapes the `fa_path = "..."` value from `fa_path.lua`, or null if absent.
     */
    static String parseFaPath(String content) {
        if (content == null) {
            return null;
        }
        Matcher matcher = FA_PATH_LINE.matcher(content);
        if (!matcher.find()) {
            return null;
        }
        String raw = matcher.group(2);
        StringBuilder out = new StringBuilder(raw.length());
        for (int i = 0; i < raw.length(); i++) {
            char c = raw.charAt(i);
            if (c == '\\' && i + 1 < raw.length()) {
                out.append(raw.charAt(++i));
            } else {
                out.append(c);
            }
        }
        return out.toString();
    }

    /**
     * Returns `content` with its `fa_path` line pointed at `actualFa` when it does not already match, or null when
     * `alreadyMatches` is true or no `fa_path = "..."` line exists.
     */
    static String updatedFaPathContent(String content, File actualFa, boolean alreadyMatches) {
        if (alreadyMatches || content == null) {
            return null;
        }
        Matcher matcher = FA_PATH_LINE.matcher(content);
        if (!matcher.find()) {
            return null;
        }
        String replacement = matcher.group(1) + luaQuote(actualFa.getPath());
        return matcher.replaceFirst(Matcher.quoteReplacement(replacement));
    }

    /**
     * Returns `faf/` unless only a legacy unmigrated `.faforever/` folder exists in `home`.
     */
    static File fafDirForHome(File home) {
        File modern = new File(home, FAF_DIR);
        File legacy = new File(home, LEGACY_FAF_DIR);
        return (modern.exists() || !legacy.isDirectory()) ? modern : legacy;
    }

    private static boolean renameLegacyEntry(File from, File to) {
        if (!from.exists() || to.exists()) {
            return false;
        }
        if (from.renameTo(to)) {
            return true;
        }
        try {
            Log.w(TAG, "couldn't rename " + from + " to " + to);
        } catch (RuntimeException ignored) {
            // android.util.Log is not mocked in local JVM unit tests.
        }
        return false;
    }

    /**
     * Renames legacy hidden `.faforever/` (and pending `.whole`/`.part` dirs when no legacy `.faforever/` remains)
     * to visible `faf/` if `faf/` does not exist yet.
     */
    static boolean migrateLegacyFafFolder(File home) {
        if (home == null || !home.isDirectory()) {
            return false;
        }
        boolean migrated = false;
        File legacy = new File(home, LEGACY_FAF_DIR);
        File modern = new File(home, FAF_DIR);
        if (legacy.isDirectory() && !modern.exists() && renameLegacyEntry(legacy, modern)) {
            migrated = true;
        }
        if (!legacy.exists()) {
            if (renameLegacyEntry(whole(legacy), whole(modern))) {
                migrated = true;
            }
            if (renameLegacyEntry(part(legacy), part(modern))) {
                migrated = true;
            }
        }
        return migrated;
    }

    /**
     * Updates `fa_path.lua` if it does not point at this home's `fa/` folder (for example after moving to a shared folder).
     */
    static boolean repairFaPathIfNeeded(File home) {
        File actualFa = new File(home, "fa");
        File faPathFile = new File(fafDirForHome(home), "fa_path.lua");
        if (!new File(actualFa, "gamedata").isDirectory() || !faPathFile.isFile()) {
            return false;
        }
        try {
            String content = readRawText(faPathFile);
            String existing = parseFaPath(content);
            boolean alreadyMatches = actualFa.getPath().equals(existing);
            String updated = updatedFaPathContent(content, actualFa, alreadyMatches);
            if (updated == null) {
                return false;
            }
            writeText(faPathFile, updated);
            return true;
        } catch (IOException e) {
            Log.w(TAG, "couldn't update " + faPathFile, e);
            return false;
        }
    }

    static File fa(Context context) {
        return new File(home(context), "fa");
    }

    static File faf(Context context) {
        return fafDirForHome(home(context));
    }

    private static File folder(Context context, Kind kind) {
        return kind == Kind.FA ? fa(context) : faf(context);
    }

    /**
     * The folder an import into `folder` fills.
     */
    static File part(File folder) {
        return new File(folder.getPath() + ".part");
    }

    /**
     * The folder an import that is all in goes into `folder` from (put).
     */
    private static File whole(File folder) {
        return new File(folder.getPath() + ".whole");
    }

    /**
     * The program path the game names: no file is there, its folder holds the engine's own files.
     */
    static File program(Context context) {
        return new File(new File(context.getFilesDir(), "engine"), "ForgedAlliance");
    }

    static File initFile(Context context) {
        return new File(new File(faf(context), "bin"), "init_faf.lua");
    }

    static boolean hasFaFiles(File homeDir) {
        return homeDir != null && new File(new File(homeDir, "fa"), "gamedata").isDirectory();
    }

    static File repairMarker(File faFolder) {
        return new File(faFolder, REPAIR_MARKER);
    }

    static boolean hasUnfinishedFaRepair(File faFolder) {
        return faFolder != null && repairMarker(faFolder).exists();
    }

    static boolean hasUnfinishedFaRepair(Context context) {
        return storageAccessible(context) && hasUnfinishedFaRepair(fa(context));
    }

    static boolean faReady(File faFolder) {
        return faFolder != null
            && !whole(faFolder).exists()
            && !hasUnfinishedFaRepair(faFolder)
            && new File(faFolder, "gamedata").isDirectory();
    }

    static boolean ready(Context context, Kind kind) {
        if (!storageAccessible(context)) {
            return false;
        }
        if (kind == Kind.FA) {
            return faReady(fa(context));
        }
        if (whole(faf(context)).exists()) {
            return false; // old and new files are mixed until the last one is in place (finish)
        }
        return initFile(context).isFile() && new File(faf(context), "fa_path.lua").isFile();
    }

    /**
     * Puts an import that is all in, `made`, into `folder`: each of its files and folders replaces the one of its name
     * there, and what it doesn't bring stays, as FAF's data folder also holds the player's replays. The import counts
     * from its rename on: if the app ends before the last file is in place, finishImports goes on with it.
     */
    static synchronized Result put(File made, File folder, AtomicBoolean cancelled) throws IOException {
        if (cancelled.get()) {
            return Result.of(Result.Status.CANCELLED);
        }
        finish(folder);
        rename(made, whole(folder));
        finish(folder);
        return Result.of(Result.Status.OK);
    }

    /**
     * Finishes the imports whose files were still going into place when the app ended. A kind whose import can't be
     * finished isn't ready, and the next import of it says why.
     */
    static synchronized void finishImports(Context context) {
        if (!storageAccessible(context)) {
            return;
        }
        migrateLegacyFafFolder(home(context));
        for (Kind kind : Kind.values()) {
            try {
                finish(folder(context, kind));
            } catch (IOException e) {
                Log.w(TAG, "the import of " + kind + " can't be finished", e);
            }
        }
        repairFaPathIfNeeded(home(context));
    }

    private static void finish(File folder) throws IOException {
        File whole = whole(folder);
        File[] files = whole.listFiles();
        if (files == null) {
            return; // no import to finish
        }
        makeFolder(folder);
        Set<String> replaced = new HashSet<>();
        for (File file : files) {
            if (file.getName().startsWith(".")) {
                continue; // the import's own note of what it was filled from
            }
            replaced.add(file.getName().toLowerCase(Locale.ROOT));
            File place = new File(folder, file.getName());
            deleteTree(place);
            rename(file, place);
        }
        if (replacedAllFaFolders(replaced)) {
            repairMarker(folder).delete();
        }
        deleteTree(whole);
    }

    private static boolean replacedAllFaFolders(Set<String> replaced) {
        for (String name : FA_FOLDERS) {
            if (!replaced.contains(name)) {
                return false;
            }
        }
        return true;
    }

    /**
     * Removes what imports that were stopped left, once the player goes on with the files that are there.
     */
    static void deleteParts(Context context) {
        synchronized (IMPORT) {
            deleteParts(home(context));
        }
    }

    private static void deleteParts(File home) {
        for (String folder : new String[] {"fa", FAF_DIR, LEGACY_FAF_DIR}) {
            deleteTree(part(new File(home, folder)));
        }
        deleteTree(part(PhoneMods.shared(home)));
    }

    /**
     * Removes what stopped imports left in `old`, the home until another was chosen: gigabytes that nothing shows and
     * no import goes on with. Not when the player chose the same folder, or went back to it meanwhile.
     */
    static void leaveHome(Context context, File old) {
        synchronized (IMPORT) {
            leaveHome(old, home(context));
        }
    }

    static void leaveHome(File old, File now) {
        try {
            // Android's shared storage takes both cases for one name.
            if (!old.getCanonicalPath().equalsIgnoreCase(now.getCanonicalPath())) {
                deleteParts(old);
            }
        } catch (IOException e) {
            Log.w(TAG, "can't tell " + old + " from " + now, e);
        }
    }

    /**
     * The engine's own files from the assets, again whenever the app was installed or updated since. One call at a
     * time: a page made again while the first call runs starts the game too, and finds the files in place then.
     */
    static synchronized void prepareEngine(Context context) throws IOException, PackageManager.NameNotFoundException {
        File folder = program(context).getParentFile();
        long installed = context.getPackageManager().getPackageInfo(context.getPackageName(), 0).lastUpdateTime;
        File stamp = new File(folder, ".installed");
        if (stamp.isFile() && readText(stamp).equals(Long.toString(installed))) {
            return;
        }
        deleteTree(folder);
        copyAssets(context.getAssets(), "engine", folder);
        writeText(stamp, Long.toString(installed));
    }

    /**
     * Copies Forged Alliance's files from `tree`, the folder the player chose or a folder below it (findGame), into
     * place: into a ".part" folder first, which a copy that was stopped goes on from (a file there with the source's size
     * is kept), put into place when everything is in.
     */
    static Result copy(Context context, Uri tree, Progress progress, AtomicBoolean cancelled) {
        if (!storageAccessible(context)) {
            return Result.failed(context.getString(R.string.storage_permission_needed));
        }
        ContentResolver resolver = context.getContentResolver();
        try {
            makeFolder(home(context));
            File fa = fa(context);
            finishFolder(fa);
            Entry game = findGame(resolver, tree, new Entry(DocumentsContract.getTreeDocumentId(tree), "", true, 0));
            if (game == null) {
                return Result.of(Result.Status.NOT_GAME_FOLDER);
            }
            List<Entry> files = new ArrayList<>();
            List<Entry> top = children(resolver, tree, game);
            for (String name : FA_FOLDERS) {
                Entry folder = find(top, name, true);
                if (folder != null) {
                    collect(resolver, tree, folder, name, files);
                }
            }

            boolean incremental = !hasPendingImport(fa) && !hasUnfinishedFaRepair(fa)
            && new File(fa, "gamedata").isDirectory();
            List<Entry> neededFiles = files;
            if (incremental) {
                neededFiles = new ArrayList<>();
                for (Entry file : files) {
                    if (!isIntactFile(new File(fa, file.path), file.size)) {
                        neededFiles.add(file);
                    }
                }
                if (neededFiles.isEmpty()) {
                    deleteTree(part(fa));
                    return Result.of(Result.Status.OK);
                }
            }

            File part = partFrom(context, "folder " + tree);

            long total = 0;
            long needed = 0;
            for (Entry file : neededFiles) {
                total += file.size;
                needed += copied(new File(part, file.path), file) ? 0 : file.size;
            }
            long room = new StatFs(home(context).getPath()).getAvailableBytes() - ROOM_KEPT;
            if (needed > room) {
                return Result.noRoom(needed - Math.max(room, 0));
            }

            long done = 0;
            int filesDone = 0;
            int filesTotal = neededFiles.size();
            byte[] buffer = new byte[1 << 20];
            for (Entry file : neededFiles) {
                File out = new File(part, file.path);
                if (!copied(out, file)) {
                    copyFile(resolver, DocumentsContract.buildDocumentUriUsingTree(tree, file.id), out, buffer,
                        done, total, filesDone, filesTotal, progress, cancelled);
                }
                if (isZipArchiveName(out.getName()) && !isValidZipHeader(out)) {
                    out.delete();
                    throw new IOException(out.getName() + " came incomplete");
                }
                done += file.size;
                filesDone++;
                progress.copied(done, total, filesDone, filesTotal);
            }
            if (incremental) {
                List<String> relPaths = new ArrayList<>(neededFiles.size());
                for (Entry file : neededFiles) {
                    relPaths.add(file.path);
                }
                installRepairedFiles(part, fa, relPaths, cancelled);
                deleteTree(part);
                return Result.of(Result.Status.OK);
            }
            return put(part, fa, cancelled);
        } catch (Cancelled e) {
            return Result.of(Result.Status.CANCELLED);
        } catch (IOException | RuntimeException e) {
            return Result.failed(String.valueOf(e.getMessage()));
        }
    }

    /**
     * Unpacks Forged Alliance's files from `archive`, a zip, rar, 7z or tar the player chose, as libscfa_import finds
     * them in it (src/update/FaArchive.h): into a ".part" folder first, which an unpacking that was stopped goes on from,
     * the game's folders put into place when everything is in.
     */
    static Result unpack(Context context, Uri archive, Progress progress, AtomicBoolean cancelled) {
        if (!storageAccessible(context)) {
            return Result.failed(context.getString(R.string.storage_permission_needed));
        }
        try (ParcelFileDescriptor file = context.getContentResolver().openFileDescriptor(archive, "r")) {
            if (file == null) {
                throw new IOException("can't open " + archive);
            }
            makeFolder(home(context));
            long total = file.getStatSize(); // -1 for a file that isn't on the device
            File part = partFrom(context, "archive " + archive + " " + total);
            System.loadLibrary("scfa_import");
            Unpacked unpacked = unpackArchive(file.getFd(), part.getPath(), ROOM_KEPT, read -> {
                progress.copied(total < 0 ? read : Math.min(read, total), total);
                return !cancelled.get();
            });
            switch (unpacked.end) {
                case UNPACK_DONE -> {
                    Result result = put(new File(unpacked.folder), fa(context), cancelled);
                    if (result.status == Result.Status.OK) {
                        deleteTree(part);
                    }
                    return result;
                }
                case UNPACK_NOT_FA -> {
                    deleteTree(part);
                    return Result.of(Result.Status.NOT_GAME_FOLDER);
                }
                case UNPACK_ENCRYPTED -> {
                    deleteTree(part);
                    return Result.encrypted(unpacked.reason);
                }
                case UNPACK_NO_ROOM -> {
                    return Result.noRoom(unpacked.bytes);
                }
                case UNPACK_STOPPED -> {
                    return Result.of(Result.Status.CANCELLED);
                }
                default -> {
                    return Result.failed(unpacked.reason);
                }
            }
        } catch (IOException | RuntimeException | UnsatisfiedLinkError e) {
            return Result.failed(String.valueOf(e.getMessage()));
        }
    }

    static boolean isZipArchiveName(String name) {
        if (name == null) {
            return false;
        }
        String lower = name.toLowerCase(Locale.ROOT);
        return lower.endsWith(".scd") || lower.endsWith(".nx2") || lower.endsWith(".zip");
    }

    static boolean isValidZipHeader(File file) {
        try (ZipFile zip = new ZipFile(file)) {
            return zip.entries().hasMoreElements();
        } catch (IOException | RuntimeException | java.util.zip.ZipError e) {
            return false;
        }
    }

    static boolean isIntactFile(File file, long expectedSize) {
        if (file == null || !file.isFile() || !file.canRead() || file.length() != expectedSize) {
            return false;
        }
        return !isZipArchiveName(file.getName()) || isValidZipHeader(file);
    }

    static boolean hasPendingImport(File folder) {
        return whole(folder).exists();
    }

    static boolean hasAnyInstalledFiles(Context context) {
        if (!storageAccessible(context)) {
            return false;
        }
        return new File(fa(context), "gamedata").isDirectory()
            || new File(faf(context), "gamedata").isDirectory()
            || initFile(context).isFile();
    }

    static byte[] readBytesOrNull(File file) {
        if (file == null || !file.isFile()) {
            return null;
        }
        try (InputStream in = new java.io.FileInputStream(file)) {
            java.io.ByteArrayOutputStream out = new java.io.ByteArrayOutputStream();
            byte[] buffer = new byte[8192];
            for (int read; (read = in.read(buffer)) > 0; ) {
                out.write(buffer, 0, read);
            }
            return out.toByteArray();
        } catch (IOException e) {
            return null;
        }
    }

    /**
     * Moves only the specified relative paths from `part` into `targetRoot`, replacing each file individually so
     * intact sibling files in `targetRoot` stay untouched.
     */
    static void installRepairedFiles(File part, File targetRoot, List<String> relativePaths, AtomicBoolean cancelled)
        throws IOException {
        for (String rel : relativePaths) {
            if (cancelled.get()) {
                throw new PcShare.Cancelled();
            }
            File src = new File(part, rel);
            File dst = new File(targetRoot, rel);
            File parent = dst.getParentFile();
            if (parent != null) {
                makeFolder(parent);
            }
            if (!src.renameTo(dst)) {
                if (!(dst.exists() && dst.delete() && src.renameTo(dst))) {
                    throw new IOException("couldn't rename " + src + " to " + dst);
                }
            }
        }
    }

    static synchronized void finishFolder(File folder) throws IOException {
        finish(folder);
    }

    /**
     * What the last verification found, less what imports have put right since.
     */
    static final class LastVerify {
        /**
         * The issues of a kind whose files an import has changed since.
         */
        static final int UNKNOWN = -1;

        final long faTimeMs;
        final long fafTimeMs;
        final int faIssues;
        final int fafIssues;
        /**
         * The damaged files, and those an import had to leave out. Size and header don't show the damage, so an import
         * takes them for whole: it has to fetch them because they are listed here, also when the repair broke off and
         * goes on after a restart.
         */
        final Set<String> broken;

        LastVerify(long timeMs, int faIssues, int fafIssues, Set<String> broken) {
            this(timeMs, timeMs, faIssues, fafIssues, broken);
        }

        LastVerify(long faTimeMs, long fafTimeMs, int faIssues, int fafIssues, Set<String> broken) {
            this.faTimeMs = faTimeMs;
            this.fafTimeMs = fafTimeMs;
            this.faIssues = faIssues;
            this.fafIssues = fafIssues;
            this.broken = broken;
        }

        long timeMs(Kind kind) {
            return kind == Kind.FA ? faTimeMs : fafTimeMs;
        }

        int issues(Kind kind) {
            return kind == Kind.FA ? faIssues : fafIssues;
        }

        /**
         * What stays of it once an import of `kind` is in but for its files `leftOut`; null: nothing.
         */
        LastVerify after(Kind kind, Collection<String> leftOut) {
            Set<String> still = new HashSet<>(leftOut);
            for (String path : broken) {
                if (!isOf(kind, path)) {
                    still.add(path);
                }
            }
            int issues = leftOut.isEmpty() ? UNKNOWN : leftOut.size();
            int fa = kind == Kind.FA ? issues : faIssues;
            int faf = kind == Kind.FAF ? issues : fafIssues;
            return fa == UNKNOWN && faf == UNKNOWN ? null : new LastVerify(faTimeMs, fafTimeMs, fa, faf, still);
        }

        LastVerify verified(Kind kind, long nowMs) {
            Set<String> still = new HashSet<>();
            for (String path : broken) {
                if (!isOf(kind, path)) {
                    still.add(path);
                }
            }
            long faTime = kind == Kind.FA ? nowMs : faTimeMs;
            long fafTime = kind == Kind.FAF ? nowMs : fafTimeMs;
            int fa = kind == Kind.FA ? 0 : faIssues;
            int faf = kind == Kind.FAF ? 0 : fafIssues;
            return new LastVerify(faTime, fafTime, fa, faf, still);
        }
    }

    static void saveLastVerify(Context context, VerifyResult result) {
        if (context == null || result == null || result.cancelled) {
            return;
        }
        save(context, new LastVerify(System.currentTimeMillis(), result.faIssueCount(), result.fafIssueCount(),
            new HashSet<>(result.brokenPaths)));
    }

    private static void save(Context context, LastVerify verify) {
        long latest = Math.max(verify.faTimeMs, verify.fafTimeMs);
        context.getSharedPreferences(STORAGE_PREFS, Context.MODE_PRIVATE).edit()
            .putString(KEY_VERIFY_HOME, home(context).getPath())
            .putLong(KEY_VERIFY_TIME, latest)
            .putLong(KEY_VERIFY_FA_TIME, verify.faTimeMs)
            .putLong(KEY_VERIFY_FAF_TIME, verify.fafTimeMs)
            .putInt(KEY_VERIFY_FA_ISSUES, verify.faIssues)
            .putInt(KEY_VERIFY_FAF_ISSUES, verify.fafIssues)
            .putStringSet(KEY_VERIFY_BROKEN, verify.broken)
            .apply();
    }

    /**
     * Records that `kind` was verified with zero issues, keeping the other kind's verification state and timestamp.
     */
    static void verified(Context context, Kind kind) {
        if (context == null) {
            return;
        }
        LastVerify last = lastVerify(context);
        long now = System.currentTimeMillis();
        LastVerify updated = last != null
            ? last.verified(kind, now)
            : new LastVerify(kind == Kind.FA ? now : 0L, kind == Kind.FAF ? now : 0L,
                kind == Kind.FA ? 0 : LastVerify.UNKNOWN, kind == Kind.FAF ? 0 : LastVerify.UNKNOWN,
                Collections.emptySet());
        save(context, updated);
    }

    /**
     * An import of `kind` is in: what the last verification found wrong with it is put right, but for `leftOut`.
     */
    static void imported(Context context, Kind kind, Collection<String> leftOut) {
        LastVerify last = lastVerify(context);
        if (last == null) { // a first install can leave files out too
            last = new LastVerify(System.currentTimeMillis(), LastVerify.UNKNOWN, LastVerify.UNKNOWN,
                Collections.emptySet());
        }
        LastVerify left = last.after(kind, leftOut);
        if (left != null) {
            save(context, left);
        } else {
            clearLastVerify(context);
        }
    }

    /**
     * The files the last verification found damaged and no import has replaced since.
     */
    static Set<String> brokenFiles(Context context) {
        LastVerify last = lastVerify(context);
        return last != null ? last.broken : Collections.emptySet();
    }

    static LastVerify lastVerify(Context context) {
        if (context == null) {
            return null;
        }
        SharedPreferences prefs = context.getSharedPreferences(STORAGE_PREFS, Context.MODE_PRIVATE);
        String savedHome = prefs.getString(KEY_VERIFY_HOME, null);
        long timeMs = prefs.getLong(KEY_VERIFY_TIME, 0L);
        if (timeMs <= 0 || !home(context).getPath().equals(savedHome)) {
            return null;
        }
        long faTimeMs = prefs.contains(KEY_VERIFY_FA_TIME) ? prefs.getLong(KEY_VERIFY_FA_TIME, 0L) : timeMs;
        long fafTimeMs = prefs.contains(KEY_VERIFY_FAF_TIME) ? prefs.getLong(KEY_VERIFY_FAF_TIME, 0L) : timeMs;
        return new LastVerify(faTimeMs, fafTimeMs, prefs.getInt(KEY_VERIFY_FA_ISSUES, 0),
            prefs.getInt(KEY_VERIFY_FAF_ISSUES, 0),
            new HashSet<>(prefs.getStringSet(KEY_VERIFY_BROKEN, Collections.emptySet())));
    }

    static void clearLastVerify(Context context) {
        if (context == null) {
            return;
        }
        context.getSharedPreferences(STORAGE_PREFS, Context.MODE_PRIVATE).edit()
            .remove(KEY_VERIFY_HOME)
            .remove(KEY_VERIFY_TIME)
            .remove(KEY_VERIFY_FA_TIME)
            .remove(KEY_VERIFY_FAF_TIME)
            .remove(KEY_VERIFY_FA_ISSUES)
            .remove(KEY_VERIFY_FAF_ISSUES)
            .remove(KEY_VERIFY_BROKEN)
            .apply();
    }

    private static final class ArchiveCheck {
        final File file;
        final String displayPath;
        final long expectedSize;

        ArchiveCheck(File file, String displayPath, long expectedSize) {
            this.file = file;
            this.displayPath = displayPath;
            this.expectedSize = expectedSize;
        }
    }

    static VerifyResult verifyAgainstOffer(Context context, PcShare.Offer offer, Progress progress,
                                           AtomicBoolean cancelled) {
        return verifyHomeAgainstOffer(home(context), offer, progress, cancelled);
    }

    /**
     * Verifies a local install against the file list advertised by a PC share: detects missing files (including
     * non-archives), size mismatches, invalid {@code fa_path.lua}, and full CRC32 corruption inside matching archives.
     * FAF's packages come from FAF, and the computer may have another version of them: only their CRC32 counts.
     */
    static VerifyResult verifyHomeAgainstOffer(File home, PcShare.Offer offer, Progress progress,
                                               AtomicBoolean cancelled) {
        boolean repairedFaPath = repairFaPathIfNeeded(home);
        List<String> brokenPaths = new ArrayList<>();
        List<String> missingItems = new ArrayList<>();
        List<ArchiveCheck> archivesToVerify = new ArrayList<>();

        File faDir = new File(home, "fa");
        boolean faRepairUnfinished = hasUnfinishedFaRepair(faDir);
        File fafDir = fafDirForHome(home);
        String fafPrefix = fafDir.getName() + "/";
        boolean hasFaScdInOffer = false;
        boolean hasFafInOffer = false;
        int filesChecked = 0;
        long repairBytes = 0L;

        for (PcShare.Shared shared : offer.files) {
            File target;
            String displayPath;
            if (shared.name.startsWith("fa/")) {
                String rel = shared.name.substring(3);
                if (!isSafePath(rel)) {
                    continue;
                }
                if (rel.startsWith("gamedata/") && rel.toLowerCase(Locale.ROOT).endsWith(".scd")) {
                    hasFaScdInOffer = true;
                }
                target = new File(faDir, rel);
                displayPath = "fa/" + rel;
            } else if (shared.name.startsWith("faf/")) {
                String rel = shared.name.substring(4);
                if (!staysInside(rel)) {
                    continue;
                }
                hasFafInOffer = true;
                target = new File(fafDir, rel);
                displayPath = fafPrefix + rel;
            } else {
                continue;
            }
            filesChecked++;
            boolean isInitFaf = "faf/bin/init_faf.lua".equals(shared.name);
            boolean isFafPackage = shared.name.startsWith("faf/") && isZipArchiveName(target.getName());
            if (!target.isFile()) {
                missingItems.add(displayPath);
                repairBytes += Math.max(0L, shared.size);
            } else if (isInitFaf) {
                // FafFiles always downloads init_faf.lua from FAF's servers, not the PC share, so its byte size may
                // legitimately differ from the PC's copy (different FAF version or line endings).
                if (!target.canRead() || target.length() == 0) {
                    brokenPaths.add(displayPath);
                    repairBytes += Math.max(0L, shared.size);
                }
            } else if (!target.canRead() || (!isFafPackage && target.length() != shared.size)
                || (faRepairUnfinished && shared.name.startsWith("fa/"))) {
                brokenPaths.add(displayPath);
                repairBytes += Math.max(0L, shared.size);
            } else if (isZipArchiveName(target.getName())) {
                archivesToVerify.add(new ArchiveCheck(target, displayPath, shared.size));
            }
        }

        if (!hasFaScdInOffer) {
            File faGamedata = new File(faDir, "gamedata");
            if (!faGamedata.isDirectory()) {
                missingItems.add("fa/gamedata");
            } else {
                List<File> localFaArchives = new ArrayList<>();
                collectArchives(faGamedata, localFaArchives, 0);
                boolean hasLocalScd = false;
                for (File f : localFaArchives) {
                    if (f.getName().toLowerCase(Locale.ROOT).endsWith(".scd")) {
                        hasLocalScd = true;
                        break;
                    }
                }
                if (!hasLocalScd) {
                    missingItems.add("fa/gamedata/*.scd");
                }
            }
        }

        File faPath = new File(fafDir, "fa_path.lua");
        if (!faPath.isFile() || faPath.length() == 0) {
            missingItems.add(fafPrefix + "fa_path.lua");
        } else if (parseFaPath(readTextOrEmpty(faPath)) == null) {
            brokenPaths.add(fafPrefix + "fa_path.lua");
        }

        if (!hasFafInOffer) {
            File fafGamedata = new File(fafDir, "gamedata");
            if (!fafGamedata.isDirectory()) {
                missingItems.add(fafPrefix + "gamedata");
            } else {
                if (!new File(fafGamedata, "lua.nx2").isFile()) {
                    missingItems.add(fafPrefix + "gamedata/lua.nx2");
                }
                if (!new File(fafGamedata, "units.nx2").isFile()) {
                    missingItems.add(fafPrefix + "gamedata/units.nx2");
                }
            }
            File initFaf = new File(new File(fafDir, "bin"), "init_faf.lua");
            if (!initFaf.isFile() || initFaf.length() == 0) {
                missingItems.add(fafPrefix + "bin/init_faf.lua");
            }
        }

        archivesToVerify.sort(Comparator.comparing(check -> check.file.getPath()));
        long[] expectedPerArchive = new long[archivesToVerify.size()];
        long totalBytes = 0;
        for (int i = 0; i < archivesToVerify.size(); i++) {
            File archive = archivesToVerify.get(i).file;
            long expected = uncompressedSize(archive);
            expectedPerArchive[i] = expected;
            totalBytes += expected;
        }

        byte[] buffer = new byte[256 * 1024];
        CRC32 crc = new CRC32();
        long done = 0;
        long bytesChecked = 0;
        int archivesChecked = 0;

        for (int i = 0; i < archivesToVerify.size(); i++) {
            if (cancelled.get()) {
                return new VerifyResult(true, archivesChecked, bytesChecked, brokenPaths, missingItems,
                    repairedFaPath, filesChecked, repairBytes);
            }
            ArchiveCheck check = archivesToVerify.get(i);
            long archiveExpected = expectedPerArchive[i];
            long readBytes = verifyZipArchiveCrc(check.file, buffer, crc, done, totalBytes, i,
                archivesToVerify.size(), progress, cancelled);
            if (cancelled.get()) {
                return new VerifyResult(true, archivesChecked, bytesChecked, brokenPaths, missingItems,
                    repairedFaPath, filesChecked, repairBytes);
            }
            archivesChecked++;
            if (readBytes < 0) {
                brokenPaths.add(check.displayPath);
                repairBytes += Math.max(0L, check.expectedSize);
            } else {
                bytesChecked += readBytes;
            }
            done += archiveExpected;
            if (progress != null) {
                progress.copied(Math.min(done, totalBytes), totalBytes, i + 1, archivesToVerify.size());
            }
        }

        return new VerifyResult(false, archivesChecked, bytesChecked, brokenPaths, missingItems,
            repairedFaPath, filesChecked, repairBytes);
    }

    private static long uncompressedSize(File archive) {
        long expected = 0;
        try (ZipFile zip = new ZipFile(archive)) {
            Enumeration<? extends ZipEntry> entries = zip.entries();
            while (entries.hasMoreElements()) {
                ZipEntry entry = entries.nextElement();
                long sz = entry.getSize();
                if (!entry.isDirectory() && sz > 0) {
                    expected += sz;
                }
            }
        } catch (IOException | RuntimeException | java.util.zip.ZipError e) {
            expected = archive.length();
        }
        return expected > 0 ? expected : Math.max(archive.length(), 1L);
    }

    /**
     * Whether every file in `archive` reads back as it went in (CRC32); a cancelled check says yes.
     */
    static boolean isWholeArchive(File archive, AtomicBoolean cancelled) {
        return verifyZipArchiveCrc(archive, new byte[256 * 1024], new CRC32(), 0, 0, 0, 0, null, cancelled) >= 0;
    }

    /**
     * Returns total uncompressed bytes verified, or -1 if the archive is unreadable or fails CRC/size checks.
     */
    private static long verifyZipArchiveCrc(File archive, byte[] buffer, CRC32 crc, long doneStart, long totalBytes,
                                            int archiveIndex, int archiveCount, Progress progress,
                                            AtomicBoolean cancelled) {
        if (!archive.canRead() || archive.length() <= 0) {
            return -1L;
        }
        long done = doneStart;
        long bytesRead = 0;
        try (ZipFile zip = new ZipFile(archive)) {
            int entryCount = 0;
            Enumeration<? extends ZipEntry> entries = zip.entries();
            while (entries.hasMoreElements()) {
                ZipEntry entry = entries.nextElement();
                entryCount++;
                if (entry.isDirectory()) {
                    continue;
                }
                crc.reset();
                long entryRead = 0;
                try (InputStream in = zip.getInputStream(entry)) {
                    if (in == null) {
                        throw new IOException("null stream for " + entry.getName());
                    }
                    for (int read; (read = in.read(buffer)) > 0; ) {
                        if (cancelled.get()) {
                            return bytesRead;
                        }
                        crc.update(buffer, 0, read);
                        entryRead += read;
                        bytesRead += read;
                        done += read;
                        if (progress != null) {
                            progress.copied(Math.min(done, totalBytes), totalBytes, archiveIndex, archiveCount);
                        }
                    }
                }
                long expectedCrc = entry.getCrc();
                long expectedSize = entry.getSize();
                if ((expectedCrc != -1L && crc.getValue() != expectedCrc)
                    || (expectedSize != -1L && entryRead != expectedSize)) {
                    throw new IOException("CRC or size mismatch in " + entry.getName());
                }
            }
            return entryCount > 0 ? bytesRead : -1L;
        } catch (IOException | RuntimeException | java.util.zip.ZipError e) {
            return -1L;
        }
    }

    private static void collectArchives(File dir, List<File> out, int depth) {
        if (depth > MAX_SCAN_DEPTH) {
            return;
        }
        File[] children = dir.listFiles();
        if (children == null) {
            return;
        }
        for (File child : children) {
            if (child.isDirectory()) {
                collectArchives(child, out, depth + 1);
            } else if (isZipArchiveName(child.getName())) {
                out.add(child);
            }
        }
    }

    static final class ReceivePlan {
        final boolean incremental;
        final List<PcShare.Shared> neededFiles;
        final long totalBytes;

        ReceivePlan(boolean incremental, List<PcShare.Shared> neededFiles) {
            this.incremental = incremental;
            this.neededFiles = neededFiles;
            long total = 0;
            for (PcShare.Shared file : neededFiles) {
                total += file.size;
            }
            this.totalBytes = total;
        }

        long totalBytes() {
            return totalBytes;
        }

        int fileCount() {
            return neededFiles.size();
        }
    }

    static ReceivePlan buildReceivePlan(File fa, PcShare.Offer offer) {
        return buildReceivePlan(fa, offer, null);
    }

    static ReceivePlan buildReceivePlan(File fa, PcShare.Offer offer, Set<String> forcePaths) {
        List<PcShare.Shared> files = new ArrayList<>();
        boolean gamedata = false;
        for (PcShare.Shared file : offer.files) {
            String path = file.name.startsWith("fa/") ? file.name.substring(3) : null;
            if (path != null && isSafePath(path)) {
                files.add(file);
                gamedata |= path.startsWith("gamedata/");
            }
        }
        if (!gamedata) {
            return null;
        }
        boolean incremental = !hasPendingImport(fa) && !hasUnfinishedFaRepair(fa)
            && new File(fa, "gamedata").isDirectory();
        if (!incremental) {
            return new ReceivePlan(false, files);
        }
        List<PcShare.Shared> neededFiles = new ArrayList<>();
        for (PcShare.Shared file : files) {
            String rel = file.name.substring(3);
            boolean forced = forcePaths != null && forcePaths.contains(file.name);
            if (forced || !isIntactFile(new File(fa, rel), file.size)) {
                neededFiles.add(file);
            }
        }
        return new ReceivePlan(true, neededFiles);
    }

    static ReceivePlan planReceive(Context context, PcShare.Offer offer) {
        return planReceive(context, offer, null);
    }

    static ReceivePlan planReceive(Context context, PcShare.Offer offer, Set<String> forcePaths) {
        if (offer == null || !storageAccessible(context)) {
            return null;
        }
        return buildReceivePlan(fa(context), offer, forcePaths);
    }

    /**
     * Takes Forged Alliance's files from a computer's share (PcShare): its fa/<folder>/... files into a ".part" folder
     * first, which a transfer that was stopped goes on from (a file there with the computer's size is kept, one cut
     * short goes on from where it stopped), put into place when everything is in.
     */
    static Result receive(Context context, PcShare.Offer offer, Progress progress, AtomicBoolean cancelled) {
        return receive(context, offer, null, null, progress, cancelled);
    }

    static Result receive(Context context, PcShare.Offer offer, ReceivePlan precomputedPlan, Progress progress,
                          AtomicBoolean cancelled) {
        return receive(context, offer, precomputedPlan, null, progress, cancelled);
    }

    static Result receive(Context context, PcShare.Offer offer, ReceivePlan precomputedPlan, Set<String> forcePaths,
                          Progress progress, AtomicBoolean cancelled) {
        if (!storageAccessible(context)) {
            return Result.failed(context.getString(R.string.storage_permission_needed));
        }
        try {
            makeFolder(home(context));
            File fa = fa(context);
            boolean hadPending = hasPendingImport(fa);
            finishFolder(fa);
            ReceivePlan plan = (!hadPending && precomputedPlan != null) ? precomputedPlan
                : buildReceivePlan(fa, offer, forcePaths);
            if (plan == null) {
                return Result.of(Result.Status.NOT_GAME_FOLDER);
            }
            boolean incremental = plan.incremental;
            List<PcShare.Shared> neededFiles = plan.neededFiles;
            if (incremental && neededFiles.isEmpty()) {
                deleteTree(part(fa));
                imported(context, Kind.FA, List.of());
                return Result.of(Result.Status.OK);
            }

            File part = partFrom(context, computer(offer.name));

            long total = plan.totalBytes();
            long needed = toFetch(part, offer.name, neededFiles);
            long room = new StatFs(home(context).getPath()).getAvailableBytes() - ROOM_KEPT;
            if (needed > room) {
                return Result.noRoom(needed - Math.max(room, 0));
            }

            long all = total;
            int filesTotal = neededFiles.size();
            PcShare.fetch(offer, neededFiles, file -> new File(part, file.name.substring(3)),
                (bytes, filesDone) -> progress.copied(bytes, all, filesDone, filesTotal), cancelled);
            List<String> relPaths = new ArrayList<>(neededFiles.size());
            List<String> leftOut = takeOutUnreadable(part, neededFiles, forcePaths, relPaths, cancelled);
            if (incremental) {
                installRepairedFiles(part, fa, relPaths, cancelled);
                deleteTree(part);
            } else if (put(part, fa, cancelled).status != Result.Status.OK) {
                return Result.of(Result.Status.CANCELLED);
            }
            imported(context, Kind.FA, leftOut);
            return new Result(Result.Status.OK, 0, String.join("\n", leftOut));
        } catch (PcShare.Cancelled e) {
            return Result.of(Result.Status.CANCELLED);
        } catch (IOException | RuntimeException e) {
            return Result.failed(String.valueOf(e.getMessage()));
        }
    }

    /**
     * What the player is asked before a download from Steam.
     */
    interface SteamSize {
        /**
         * Whether to download `bytes`, over a network that may cost by the amount when `metered`.
         */
        boolean agreed(long bytes, boolean metered);
    }

    /**
     * The SOURCE of what Steam sent: its files are checked part by part, so any language's try goes on there.
     */
    private static final String STEAM = "steam";

    /**
     * Forged Alliance's files from Steam with the account that `steam` is signed in to: into a ".part" folder first,
     * which a download that was stopped goes on from, put into place when everything is in. Asks for the size before,
     * and again when the network turns `metered` meanwhile. `checking` tells how much of an earlier try was right.
     */
    static Result fromSteam(Context context, SteamDownload steam, String language, BooleanSupplier metered,
                            SteamSize size, Progress checking, Progress progress, AtomicBoolean cancelled) {
        if (!storageAccessible(context)) {
            return Result.failed(context.getString(R.string.storage_permission_needed));
        }
        try {
            int planned = steam.plan(language);
            if (planned != SteamDownload.DONE) {
                return steamFailed(context, steam, planned, cancelled);
            }
            makeFolder(home(context));
            File fa = fa(context);
            finishFolder(fa);
            while (true) {
                boolean paid = metered.getAsBoolean();
                boolean goesOn = readTextOrEmpty(new File(part(fa), SOURCE)).equals(STEAM);
                if (!size.agreed(leftFromSteam(steam.size(), goesOn ? stored(part(fa)) : 0), paid)) {
                    return Result.of(Result.Status.CANCELLED);
                }
                File part = partFrom(context, STEAM);
                long needed = Math.max(steam.size() - stored(part), 0);
                long room = new StatFs(home(context).getPath()).getAvailableBytes() - ROOM_KEPT;
                if (needed > room) {
                    return Result.noRoom(needed - Math.max(room, 0));
                }
                boolean[] costsNow = {false};
                int end = steam.download(part, ROOM_KEPT, (done, total, looking) -> {
                    (looking ? checking : progress).copied(done, total);
                    costsNow[0] = !paid && metered.getAsBoolean();
                    return !cancelled.get() && !costsNow[0];
                });
                if (end == SteamDownload.DONE) {
                    Result result = put(part, fa, cancelled);
                    if (result.status == Result.Status.OK) {
                        imported(context, Kind.FA, List.of());
                    }
                    return result;
                }
                if (cancelled.get() || !costsNow[0]) {
                    return steamFailed(context, steam, end, cancelled);
                }
            }
        } catch (IOException | RuntimeException e) {
            return Result.failed(context.getString(R.string.download_failed, String.valueOf(e.getMessage())));
        }
    }

    interface FaVerifier {
        int verify(SteamDownload.Fetching watch);
    }

    /**
     * Checks an already-installed Forged Alliance folder directly against Steam's manifest by SHA-1 and downloads only
     * missing or corrupted chunks in place. Unrelated files (such as bin/ or fa_path.lua) are left untouched.
     * Writes an unfinished-repair marker only once Steam finishes checking and is about to modify `fa/`, removing it
     * only when Steam returns DONE.
     */
    static Result verifyFromSteam(Context context, SteamDownload steam, String language, BooleanSupplier metered,
                                  SteamSize size, Progress checking, Progress progress, AtomicBoolean cancelled) {
        if (!storageAccessible(context)) {
            return Result.failed(context.getString(R.string.storage_permission_needed));
        }
        try {
            int planned = steam.plan(language);
            if (planned != SteamDownload.DONE) {
                return steamFailed(context, steam, planned, cancelled);
            }
            File fa = fa(context);
            while (true) {
                boolean paid = metered.getAsBoolean();
                if (!size.agreed(steam.size(), paid)) {
                    return Result.of(Result.Status.CANCELLED);
                }
                boolean[] costsNow = {false};
                IOException[] markerError = {null};
                int end = runFaVerify(fa, watch -> steam.verify(fa, ROOM_KEPT, watch), (done, total, looking) -> {
                    (looking ? checking : progress).copied(done, total);
                    costsNow[0] = !paid && metered.getAsBoolean();
                    return !cancelled.get() && !costsNow[0];
                }, markerError);
                if (markerError[0] != null) {
                    throw markerError[0];
                }
                if (end == SteamDownload.DONE) {
                    verified(context, Kind.FA);
                    return Result.of(Result.Status.OK);
                }
                if (cancelled.get() || !costsNow[0]) {
                    return steamFailed(context, steam, end, cancelled);
                }
            }
        } catch (IOException | RuntimeException e) {
            return Result.failed(context.getString(R.string.verify_failed, String.valueOf(e.getMessage())));
        }
    }

    /**
     * Runs an in-place Steam verification on `fa`. Writes `.steam_repair` only when Steam reports `looking == false`
     * (right before modifying files) and returns false to abort if writing the marker fails; removes the marker only on
     * DONE.
     */
    static int runFaVerify(File fa, FaVerifier verifier, SteamDownload.Fetching watch, IOException[] markerError) {
        boolean[] marked = {hasUnfinishedFaRepair(fa)};
        int end = verifier.verify((done, total, looking) -> {
            if (!watch.fetched(done, total, looking)) {
                return false;
            }
            if (!looking && !marked[0]) {
                try {
                    makeFolder(fa);
                    writeText(repairMarker(fa), STEAM);
                    marked[0] = true;
                } catch (IOException e) {
                    if (markerError != null && markerError.length > 0) {
                        markerError[0] = e;
                    }
                    return false;
                }
            }
            return true;
        });
        if (end == SteamDownload.DONE) {
            repairMarker(fa).delete();
        }
        return end;
    }

    private static Result steamFailed(Context context, SteamDownload steam, int answer, AtomicBoolean cancelled) {
        SteamDownload.Problem problem = SteamDownload.Problem.of(answer);
        if (cancelled.get() || problem == SteamDownload.Problem.STOPPED) {
            return Result.of(Result.Status.CANCELLED);
        }
        IOException why = steam.why();
        Log.w(TAG, "the download from Steam: " + problem, why);
        Logs.recordError(context, "GameFiles.fromSteam " + problem, why);
        return Result.failed(context.getString(problem.text));
    }

    /**
     * What the player is told is still to come of `size` bytes. A memory card's file system may give the files their
     * whole room at the start, and then `stored` says nothing about what has come: all of it is named.
     */
    static long leftFromSteam(long size, long stored) {
        return stored < size ? size - stored : size;
    }

    /**
     * The bytes that the files below `folder` have on the device: a file from Steam has its whole length at once,
     * and takes room as its parts come.
     */
    private static long stored(File folder) {
        long bytes = 0;
        File[] files = folder.listFiles();
        for (File file : files != null ? files : new File[0]) {
            if (file.isDirectory()) {
                bytes += stored(file);
                continue;
            }
            try {
                StructStat stat = Os.stat(file.getPath());
                bytes += Math.min(stat.st_size, stat.st_blocks * 512);
            } catch (ErrnoException e) {
                Log.w(TAG, "can't tell the size of " + file, e);
            }
        }
        return bytes;
    }

    /**
     * Removes the archives among `files` that don't open from `part` and names them. Each has all of the computer's
     * bytes (PcShare.fetch), so the computer's own copy is damaged and another try would bring the same: they must not
     * hold up the others, whose paths go into `good`. The ones that replace `broken` files are read whole, as damage
     * inside is what they are to put right.
     */
    static List<String> takeOutUnreadable(File part, List<PcShare.Shared> files, Set<String> broken, List<String> good,
                                          AtomicBoolean cancelled) {
        List<String> leftOut = new ArrayList<>();
        for (PcShare.Shared file : files) {
            String path = file.name.substring(3);
            File fetched = new File(part, path);
            boolean replacesBroken = broken != null && broken.contains(file.name);
            if (isZipArchiveName(path)
                && !(replacesBroken ? isWholeArchive(fetched, cancelled) : isValidZipHeader(fetched))) {
                fetched.delete();
                leftOut.add(file.name);
            } else {
                good.add(path);
            }
        }
        return leftOut;
    }

    /**
     * Removes what stopped imports into `home` hold of the files `broken`, as a repair begins: it takes them anew. One
     * that goes on after it broke off keeps what it got.
     */
    static void forgetParts(File home, Set<String> broken) {
        for (String path : broken) {
            File folder = isOf(Kind.FA, path) ? new File(home, "fa") : fafDirForHome(home);
            File file = new File(part(folder), path.substring(path.indexOf('/') + 1));
            file.delete();
            new File(file.getPath() + ".part").delete();
        }
    }

    /**
     * A path below one of the game's folders, as the share names it.
     */
    private static boolean isSafePath(String path) {
        String folder = path.substring(0, Math.max(path.indexOf('/'), 0));
        return staysInside(path) && isGameFolder(folder) && folder.equals(folder.toLowerCase(Locale.ROOT));
    }

    /**
     * Whether a path the share names stays in the folder it is for: no step out, no root, no backslash.
     */
    private static boolean staysInside(String path) {
        if (path.contains("\\") || path.contains("\0")) {
            return false;
        }
        for (String step : path.split("/", -1)) {
            if (step.isEmpty() || step.equals(".") || step.equals("..")) {
                return false;
            }
        }
        return true;
    }

    /**
     * Takes the UI mods that are on on a computer from its share: its mods/... files, with the list of them. They wait
     * in shared-mods/ for the launcher, which moves them to the player's mods and turns them on at its next start
     * (src/moho/app/SharedMods.h). Whole each time, as they are small next to the game's files. A mod that can't be had
     * is left out, and the result names it; the others come.
     */
    static Result receiveMods(Context context, PcShare.Offer offer, Progress progress, AtomicBoolean cancelled) {
        if (!storageAccessible(context)) {
            return Result.failed(context.getString(R.string.storage_permission_needed));
        }
        try {
            makeFolder(home(context));
            List<PcShare.Shared> list = new ArrayList<>();
            Map<String, List<PcShare.Shared>> mods = new TreeMap<>(); // each one's folder and its files
            long size = 0;
            for (PcShare.Shared file : offer.mods()) {
                String path = file.name.substring(PcShare.MODS.length());
                if (staysInside(file.name) && !path.startsWith(".")) {
                    int slash = path.indexOf('/');
                    (slash < 0 ? list : mods.computeIfAbsent(path.substring(0, slash), mod -> new ArrayList<>()))
                        .add(file);
                    size += file.size;
                }
            }
            File shared = PhoneMods.shared(home(context));
            File part = part(shared);
            deleteTree(part);
            Function<PcShare.Shared, File> place = file -> new File(part, file.name.substring(PcShare.MODS.length()));
            PcShare.fetch(offer, list, place, bytes -> {}, cancelled);
            List<String> leftOut = new ArrayList<>();
            long all = size;
            long done = 0;
            boolean whole = false;
            PcShare.Gone gone = null;
            for (Map.Entry<String, List<PcShare.Shared>> mod : mods.entrySet()) {
                long before = done;
                for (PcShare.Shared file : mod.getValue()) {
                    done += file.size;
                }
                try {
                    long room = new StatFs(home(context).getPath()).getAvailableBytes() - ROOM_KEPT;
                    if (done - before > room) {
                        throw new IOException(context.getString(R.string.no_room,
                            Formatter.formatShortFileSize(context, done - before - Math.max(room, 0))));
                    }
                    PcShare.fetch(offer, mod.getValue(), place, bytes -> progress.copied(before + bytes, all),
                        cancelled);
                    whole = true;
                } catch (PcShare.Cancelled e) {
                    throw e;
                } catch (PcShare.Gone e) {
                    // The mods that are in whole stay; the list names the others for the launcher.
                    deleteTree(new File(part, mod.getKey()));
                    gone = e;
                    break;
                } catch (IOException e) {
                    deleteTree(new File(part, mod.getKey()));
                    leftOut.add(mod.getKey() + ": " + e.getMessage());
                }
            }
            if (PhoneMods.replaces(home(context), whole, gone != null)) {
                deleteTree(shared); // an earlier transfer's that no launcher took yet
                rename(part, shared);
            } else {
                deleteTree(part);
            }
            return gone != null ? Result.gone(gone.getMessage())
                : new Result(Result.Status.OK, 0, String.join("\n", leftOut));
        } catch (PcShare.Cancelled e) {
            return Result.of(Result.Status.CANCELLED);
        } catch (PcShare.Gone e) {
            return Result.gone(e.getMessage());
        } catch (IOException | RuntimeException e) {
            return Result.failed(String.valueOf(e.getMessage()));
        }
    }

    /**
     * How libscfa_import's unpacking ended (FaUnpack, src/update/FaArchive.h); the native side makes it.
     */
    static final class Unpacked {
        final int end;
        /**
         * UNPACK_DONE: the folder below the ".part" folder that holds the game's folders.
         */
        final String folder;
        /**
         * UNPACK_NO_ROOM: the bytes still needed.
         */
        final long bytes;
        /**
         * Why it failed, or for UNPACK_ENCRYPTED the file that needs a password.
         */
        final String reason;

        /**
         * The texts come as UTF-8 bytes: a name from an archive needn't be the modified UTF-8 JNI's strings take.
         */
        Unpacked(int end, byte[] folder, long bytes, byte[] reason) {
            this.end = end;
            this.folder = new String(folder, StandardCharsets.UTF_8);
            this.bytes = bytes;
            this.reason = new String(reason, StandardCharsets.UTF_8);
        }
    }

    /**
     * An unpacking's progress, which says whether it goes on.
     */
    interface Unpacking {
        /**
         * The archive's bytes read so far; false stops the unpacking.
         */
        boolean unpacked(long read);
    }

    /**
     * Forged Alliance's folders from the archive open on `fd` into a folder below `part`, with `kept` bytes of the
     * device's room left free (src/update/FaArchiveAndroid.cpp).
     */
    private static native Unpacked unpackArchive(int fd, String part, long kept, Unpacking watch);

    /**
     * The ".part" folder's file naming what it was filled from.
     */
    private static final String SOURCE = ".source";

    /**
     * The SOURCE of what a computer's share sent; `name` is the computer's.
     */
    private static String computer(String name) {
        return "computer " + name;
    }

    /**
     * The bytes of `files` that the computer still has to send: a try that was stopped left the others in `part`.
     */
    static long toFetch(File part, String computer, List<PcShare.Shared> files) {
        boolean goesOn = readTextOrEmpty(new File(part, SOURCE)).equals(computer(computer));
        long left = 0;
        for (PcShare.Shared file : files) {
            long have = goesOn ? new File(part, file.name.substring(3)).length() : 0;
            left += have <= file.size ? file.size - have : file.size;
        }
        return left;
    }

    /**
     * Forged Alliance's ".part" folder for an import from `source`: with what a run that was stopped left there if that
     * run read `source` too, else empty.
     */
    private static File partFrom(Context context, String source) throws IOException {
        File part = part(fa(context));
        File stamp = new File(part, SOURCE);
        if (!readTextOrEmpty(stamp).equals(source)) {
            deleteTree(part);
            makeFolder(part);
            writeText(stamp, source);
        }
        return part;
    }

    /**
     * The folder of `tree` that holds Forged Alliance, `top` or one below it, as libscfa_import finds it in an archive
     * (src/update/FaArchive.h): of the folders whose gamedata holds .scd files, the one with the most, the nearest of
     * those. FAF's data folder, whose gamedata holds .nx2 files, is none of them. The game's own folders aren't looked
     * into; neither is anything deeper than SEARCH_DEPTH, nor past SEARCH_FOLDERS folders.
     */
    private static Entry findGame(ContentResolver resolver, Uri tree, Entry top) throws IOException {
        Entry best = null;
        int bestData = 0;
        int listed = 0;
        List<Entry> level = Collections.singletonList(top);
        for (int depth = 0; depth <= SEARCH_DEPTH && !level.isEmpty(); depth++) {
            List<Entry> below = new ArrayList<>();
            for (Entry folder : level) {
                if (++listed > SEARCH_FOLDERS) {
                    return best;
                }
                List<Entry> children = children(resolver, tree, folder);
                Entry gamedata = find(children, "gamedata", true);
                int data = gamedata != null ? gameData(children(resolver, tree, gamedata)) : 0;
                if (data > bestData) {
                    best = folder;
                    bestData = data;
                }
                for (Entry child : children) {
                    if (child.folder && !isGameFolder(child.name)) {
                        below.add(child);
                    }
                }
            }
            level = below;
        }
        return best;
    }

    /**
     * The .scd files among a gamedata folder's `entries`.
     */
    private static int gameData(List<Entry> entries) {
        int count = 0;
        for (Entry entry : entries) {
            if (!entry.folder && entry.name.toLowerCase(Locale.ROOT).endsWith(".scd")) {
                count++;
            }
        }
        return count;
    }

    private static boolean isGameFolder(String name) {
        for (String folder : FA_FOLDERS) {
            if (folder.equalsIgnoreCase(name)) {
                return true;
            }
        }
        return false;
    }

    /**
     * fa_path.lua, which FAF's init file reads, as scfa-re-setup writes it (tools/cmd/scfa-re-setup/gamefiles.go): the
     * phone's copy of Forged Alliance, and the featured mod and version of FAF's files. The game's default vault is the
     * player's Documents folder.
     */
    static void writeFaPath(File file, File fa, int version, String client) throws IOException {
        writeText(file, "fa_path = " + luaQuote(fa.getPath()) + "\nGameType = \"faf\"\nGameVersion = \"" + version
            + "\"\nClientVersion = " + luaQuote(client) + "\n");
    }

    private static String luaQuote(String text) {
        return "\"" + text.replace("\\", "\\\\").replace("\"", "\\\"") + "\"";
    }

    /**
     * One document of the chosen tree, with its path under the target.
     */
    private static final class Entry {
        final String id;
        final String name;
        final boolean folder;
        final long size;
        String path;

        Entry(String id, String name, boolean folder, long size) {
            this.id = id;
            this.name = name;
            this.folder = folder;
            this.size = size;
            this.path = name;
        }

        Entry at(String path) {
            this.path = path;
            return this;
        }
    }

    private static final class Cancelled extends IOException {
        Cancelled() {
            super("cancelled");
        }
    }

    private static List<Entry> children(ContentResolver resolver, Uri tree, Entry folder) throws IOException {
        Uri uri = DocumentsContract.buildChildDocumentsUriUsingTree(tree, folder.id);
        String[] columns = {
            DocumentsContract.Document.COLUMN_DOCUMENT_ID,
            DocumentsContract.Document.COLUMN_DISPLAY_NAME,
            DocumentsContract.Document.COLUMN_MIME_TYPE,
            DocumentsContract.Document.COLUMN_SIZE,
        };
        List<Entry> entries = new ArrayList<>();
        try (Cursor cursor = resolver.query(uri, columns, null, null, null)) {
            if (cursor == null) {
                throw new IOException("can't list " + folder.path);
            }
            while (cursor.moveToNext()) {
                boolean isFolder = DocumentsContract.Document.MIME_TYPE_DIR.equals(cursor.getString(2));
                entries.add(new Entry(cursor.getString(0), cursor.getString(1), isFolder, cursor.isNull(3) ? 0 : cursor.getLong(3)));
            }
        }
        return entries;
    }

    /**
     * Whether an earlier copy that was stopped got `file` in already.
     */
    private static boolean copied(File out, Entry file) {
        return out.isFile() && out.length() == file.size;
    }

    /**
     * The entry named `name` in any case (Windows' names), a folder or a file as asked.
     */
    private static Entry find(List<Entry> entries, String name, boolean folder) {
        for (Entry entry : entries) {
            if (entry.folder == folder && entry.name.equalsIgnoreCase(name)) {
                return entry;
            }
        }
        return null;
    }

    /**
     * The files below `folder`, at any depth, under `path` (the folder's name in lower case).
     */
    private static void collect(ContentResolver resolver, Uri tree, Entry folder, String path, List<Entry> files) throws IOException {
        for (Entry entry : children(resolver, tree, folder)) {
            String below = path + "/" + entry.name;
            if (entry.folder) {
                collect(resolver, tree, entry, below, files);
            } else {
                files.add(entry.at(below));
            }
        }
    }

    private static void copyFile(ContentResolver resolver, Uri source, File out, byte[] buffer, long done, long total,
                                 int filesDone, int filesTotal, Progress progress, AtomicBoolean cancelled)
        throws IOException {
        File folder = out.getParentFile();
        if (folder != null && !folder.isDirectory() && !folder.mkdirs()) {
            throw new IOException("can't make " + folder);
        }
        try (InputStream in = resolver.openInputStream(source); OutputStream to = new FileOutputStream(out)) {
            if (in == null) {
                throw new IOException("can't read " + out.getName());
            }
            long copied = 0;
            for (int read; (read = in.read(buffer)) > 0; ) {
                if (cancelled.get()) {
                    throw new Cancelled();
                }
                to.write(buffer, 0, read);
                copied += read;
                progress.copied(done + copied, total, filesDone, filesTotal);
            }
        } catch (IOException e) {
            // A file cut short would count as copied the next time if its size came out right; it can't, but one
            // that failed is removed all the same.
            if (!out.delete() && out.exists()) {
                e.addSuppressed(new IOException("couldn't remove " + out));
            }
            throw e;
        }
    }

    static void copyAssets(AssetManager assets, String path, File to) throws IOException {
        String[] names = assets.list(path);
        if (names == null || names.length == 0) {
            try (InputStream in = assets.open(path); OutputStream out = new FileOutputStream(to)) {
                byte[] buffer = new byte[64 * 1024];
                for (int read; (read = in.read(buffer)) > 0; ) {
                    out.write(buffer, 0, read);
                }
            }
            return;
        }
        if (!to.isDirectory() && !to.mkdirs()) {
            throw new IOException("can't make " + to);
        }
        for (String name : names) {
            copyAssets(assets, path + "/" + name, new File(to, name));
        }
    }

    static void deleteTree(File file) {
        File[] children = file.listFiles();
        if (children != null) {
            for (File child : children) {
                deleteTree(child);
            }
        }
        // A folder still holding what couldn't go stays; the rename over it then fails and says so.
        file.delete();
    }

    private static String readText(File file) throws IOException {
        try (InputStream in = new java.io.FileInputStream(file)) {
            return readAll(in);
        }
    }

    private static String readRawText(File file) throws IOException {
        try (InputStream in = new java.io.FileInputStream(file)) {
            java.io.ByteArrayOutputStream out = new java.io.ByteArrayOutputStream();
            byte[] buffer = new byte[4096];
            for (int read; (read = in.read(buffer)) > 0; ) {
                out.write(buffer, 0, read);
            }
            return new String(out.toByteArray(), StandardCharsets.UTF_8);
        }
    }

    /**
     * The file's text, empty when there is no such file or it can't be read.
     */
    static String readTextOrEmpty(File file) {
        try {
            return file.isFile() ? readText(file) : "";
        } catch (IOException e) {
            return "";
        }
    }

    private static String readAll(InputStream in) throws IOException {
        StringBuilder text = new StringBuilder();
        try (BufferedReader reader = new BufferedReader(new InputStreamReader(in, StandardCharsets.UTF_8))) {
            for (String line; (line = reader.readLine()) != null; ) {
                text.append(line).append('\n');
            }
        }
        return text.toString().trim();
    }

    static void writeText(File file, String text) throws IOException {
        writeBytes(file, text.getBytes(StandardCharsets.UTF_8));
    }

    static void writeBytes(File file, byte[] bytes) throws IOException {
        try (OutputStream out = new FileOutputStream(file)) {
            out.write(bytes);
        }
    }

    static void makeFolder(File folder) throws IOException {
        if (!folder.mkdirs() && !folder.isDirectory()) { // in this order: another thread may make it meanwhile
            throw new IOException("can't make " + folder);
        }
    }

    private static void rename(File from, File to) throws IOException {
        if (!from.renameTo(to)) {
            throw new IOException("couldn't rename " + from + " to " + to);
        }
    }
}
