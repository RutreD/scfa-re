package dev.draiget.scfare;

import android.app.Activity;
import android.content.ClipData;
import android.content.Context;
import android.content.Intent;
import android.util.Log;
import android.widget.Toast;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.PrintWriter;
import java.io.StringWriter;
import java.nio.charset.StandardCharsets;
import java.text.SimpleDateFormat;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.Comparator;
import java.util.Date;
import java.util.HashSet;
import java.util.List;
import java.util.Locale;
import java.util.Set;
import java.util.zip.ZipEntry;
import java.util.zip.ZipOutputStream;

/**
 * The game's logs for a bug report. The engine writes this run's into logs/game.log in the game's home folder (the /log
 * GameActivity passes), the run before it stays beside it as game.previous.log, and a crash leaves its report beside
 * the program (scfa/core/diagnostics/posix/DiagnosticsPosix.cpp). Share log zips what of them there is, with the last
 * desync's dump (src/moho/sim/DesyncRecorder.cpp) and how the last runs ended (Exits), and hands the zip to the app
 * the player picks in the system's share sheet (LogProvider): from the game (the engine's ShareLogs,
 * platform/Process.h) and from the app icon's menu (ShareLogsActivity), for a game that doesn't start.
 */
final class Logs {
    private static final String TAG = "scfa";
    private static final int CRASH_REPORTS = 6;
    private static final long MAX_JAVA_ERRORS_BYTES = 256L * 1024;

    private Logs() {}

    private static File javaErrors(Context context) {
        return new File(context.getFilesDir(), "java_errors.log");
    }

    static synchronized void recordError(Context context, String where, Throwable error) {
        if (context == null || error == null) {
            return;
        }
        try {
            File file = javaErrors(context);
            File parent = file.getParentFile();
            if (parent != null && !parent.isDirectory()) {
                parent.mkdirs();
            }
            boolean append = file.isFile() && file.length() < MAX_JAVA_ERRORS_BYTES;
            String stamp = new SimpleDateFormat("yyyy-MM-dd HH:mm:ss", Locale.ROOT).format(new Date());
            StringWriter sw = new StringWriter();
            error.printStackTrace(new PrintWriter(sw));
            String entry = "\n=== " + stamp + " [" + where + "] ===\n" + sw + "\n";
            try (FileOutputStream out = new FileOutputStream(file, append)) {
                out.write(entry.getBytes(StandardCharsets.UTF_8));
            }
        } catch (Throwable ignored) {
            // Never throw while recording a diagnostic error.
        }
    }

    static File current(Context context) {
        return new File(new File(GameFiles.home(context), "logs"), "game.log");
    }

    private static File previous(Context context) {
        return new File(current(context).getParentFile(), "game.previous.log");
    }

    /**
     * The zip Share log made, which LogProvider serves: among the app's files, not in its cache, which the system
     * empties every minute while the storage runs low, before the app the player picked may have read the zip.
     */
    static File shared(Context context) {
        return new File(context.getFilesDir(), "shared-logs");
    }

    /**
     * Before the engine starts: the last run's log becomes the previous one, which a start after a crash still has.
     */
    static synchronized void keepPrevious(Context context) {
        File current = current(context);
        File folder = current.getParentFile();
        if (current.isFile() && !current.renameTo(previous(context))) {
            Log.w(TAG, "the last game's log couldn't be kept as " + previous(context));
        }
        if (!folder.isDirectory() && !folder.mkdirs()) {
            Log.w(TAG, "can't make " + folder + ": the game runs without a log file");
        }
    }

    /**
     * Zips the logs on a thread of its own, then opens the share sheet over `activity` and runs `after` (on its UI
     * thread, also when there was nothing to share).
     */
    static void share(Activity activity, Runnable after) {
        new Thread(() -> {
            File zip = null;
            String failed = null;
            try {
                zip = zipLogs(activity);
            } catch (Exception t) {
                Log.e(TAG, "the logs couldn't be zipped", t);
                recordError(activity, "Logs.share", t);
                failed = t.getClass().getSimpleName() + ": " + t.getMessage();
            }
            File shared = zip;
            String why = failed;
            activity.runOnUiThread(() -> {
                if (activity.isFinishing() || activity.isDestroyed()) {
                    return; // the player left meanwhile
                }
                if (shared != null) {
                    try {
                        activity.startActivity(Intent.createChooser(send(activity, shared), null));
                    } catch (Exception t) {
                        Log.e(TAG, "couldn't open share sheet", t);
                        recordError(activity, "Logs.startActivity", t);
                        Toast.makeText(activity,
                            activity.getString(R.string.logs_failed, t.getClass().getSimpleName() + ": " + t.getMessage()),
                            Toast.LENGTH_LONG).show();
                    }
                } else {
                    Toast.makeText(activity, why != null ? activity.getString(R.string.logs_failed, why)
                        : activity.getString(R.string.no_logs), Toast.LENGTH_LONG).show();
                }
                if (after != null) {
                    after.run();
                }
            });
        }, "share logs").start();
    }

    /**
     * Keep client grants separate from Share log. Crash dumps and exit reports stay in the manual share.
     */
    static File clientFolder(Context context) {
        return new File(context.getFilesDir(), "client-logs");
    }

    static File forClient(Context context) throws IOException {
        File folder = clientFolder(context);
        File[] earlier = folder.listFiles();
        if (earlier != null) {
            for (File file : earlier) {
                context.revokeUriPermission(LogProvider.uri(context, file), Intent.FLAG_GRANT_READ_URI_PERMISSION);
                file.delete();
            }
        }
        GameFiles.makeFolder(folder);
        File zip = File.createTempFile("engine-", ".zip", folder);
        try {
            if (writeLogs(zip, List.of(current(context), previous(context),
                new File(GameFiles.program(context).getParentFile(), "scfa_diag.log")), null)) {
                return zip;
            }
        } catch (IOException e) {
            zip.delete();
            throw e;
        }
        zip.delete();
        return null;
    }

    /**
     * A zip of the logs and the ends there are, in place of the earlier ones; null when there are none.
     */
    private static File zipLogs(Context context) throws IOException {
        File folder = shared(context);
        File[] earlier = folder.listFiles();
        if (earlier != null) {
            for (File file : earlier) {
                file.delete();
            }
        }
        if (!folder.isDirectory() && !folder.mkdirs()) {
            throw new IOException("can't make " + folder);
        }
        File engine = GameFiles.program(context).getParentFile();
        List<File> files = new ArrayList<>(List.of(current(context), previous(context), javaErrors(context)));
        files.addAll(crashReports(engine));
        files.add(new File(engine, "scfa_diag.log"));
        files.addAll(lastDesync(current(context).getParentFile()));
        String stamp = new SimpleDateFormat("yyyyMMdd-HHmmss", Locale.ROOT).format(new Date());
        File zip = new File(folder, "scfa-re-logs-" + stamp + ".zip");
        if (writeLogs(zip, files, context)) {
            return zip;
        }
        zip.delete();
        return null;
    }

    static String uniqueEntryName(String name, Set<String> usedNames) {
        if (usedNames.add(name)) {
            return name;
        }
        int dot = name.lastIndexOf('.');
        String base = dot >= 0 ? name.substring(0, dot) : name;
        String ext = dot >= 0 ? name.substring(dot) : "";
        for (int n = 2; ; n++) {
            String candidate = base + "_" + n + ext;
            if (usedNames.add(candidate)) {
                return candidate;
            }
        }
    }

    private static boolean writeLogs(File zip, List<File> files, Context exits) throws IOException {
        int added = 0;
        byte[] buffer = new byte[64 * 1024];
        Set<String> usedNames = new HashSet<>();
        usedNames.add("exits.txt");
        try (ZipOutputStream out = new ZipOutputStream(new FileOutputStream(zip))) {
            for (File file : files) {
                if (!file.isFile()) {
                    continue;
                }
                InputStream in;
                try {
                    in = new FileInputStream(file);
                } catch (IOException e) {
                    Log.w(TAG, "skipping unreadable log " + file, e);
                    continue;
                }
                try (InputStream opened = in) {
                    ZipEntry entry = new ZipEntry(uniqueEntryName(file.getName(), usedNames));
                    entry.setTime(file.lastModified()); // its last line's: finds the run's end in exits.txt
                    // The engine may still write this run's log: the zip takes what is there now.
                    out.putNextEntry(entry);
                    try {
                        for (;;) {
                            int read;
                            try {
                                read = opened.read(buffer);
                            } catch (IOException e) {
                                Log.w(TAG, "stopped reading log " + file, e);
                                break;
                            }
                            if (read <= 0) {
                                break;
                            }
                            out.write(buffer, 0, read);
                        }
                    } finally {
                        out.closeEntry();
                    }
                    ++added;
                }
            }
            if (exits != null) {
                added += Exits.addTo(out, exits, usedNames);
            }
        }
        return added > 0;
    }

    /**
     * The newest dump of a game that ran apart from the other players': what tells where it began. Each is a megabyte
     * or a few, so the older ones stay on the phone.
     */
    private static List<File> lastDesync(File logs) {
        File[] dumps = logs.listFiles((folder, name) -> name.startsWith("desync_") && name.endsWith(".zip"));
        if (dumps == null || dumps.length == 0) {
            return List.of();
        }
        return List.of(Collections.max(Arrays.asList(dumps), Comparator.comparingLong(File::lastModified)));
    }

    /**
     * The engine's reports of the last crashes: the newest one's in scfa_crash_latest.txt, then each in its own
     * scfa_crash_<time>.txt, where an older engine also left the beginning of a report that failed.
     */
    private static List<File> crashReports(File engine) {
        File[] reports = engine.listFiles((folder, name) -> name.startsWith("scfa_crash_") && name.endsWith(".txt"));
        if (reports == null) {
            return List.of();
        }
        Arrays.sort(reports, Comparator.reverseOrder()); // "latest" comes after every time
        return Arrays.asList(reports).subList(0, Math.min(reports.length, CRASH_REPORTS));
    }

    private static Intent send(Context context, File zip) {
        Intent send = new Intent(Intent.ACTION_SEND)
            .setType("application/zip")
            .putExtra(Intent.EXTRA_STREAM, LogProvider.uri(context, zip))
            .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
        // The grant reaches the app chosen in the share sheet through the clip.
        send.setClipData(ClipData.newRawUri(zip.getName(), LogProvider.uri(context, zip)));
        return send;
    }
}
