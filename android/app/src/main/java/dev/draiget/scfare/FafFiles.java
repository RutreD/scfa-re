package dev.draiget.scfare;

import android.content.Context;
import android.os.StatFs;
import android.os.SystemClock;

import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.HashSet;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Set;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.regex.Pattern;
import java.util.zip.ZipFile;

/**
 * FAF's game files from FAF's own servers, for a phone without FAF's client and without a sign-in: the game version FAF
 * released last (FAForever/fa's latest release, once FAF's updater has its files), its packages and its init file as
 * FAF's updater publishes them (tools/replays/Faf.cpp: {@code <package>.<version>.nx2}, {@code
 * init_faf_<version>.lua}), put into FAF's data folder in FAF's own layout (bin/init_faf.lua, gamedata/, fa_path.lua),
 * as scfa-re-setup lays them out on a computer (tools/cmd/scfa-re-setup/gamefiles.go). One request at a time, a second
 * apart, as tools/replays asks of FAF's servers. A package a computer's share has at FAF's size comes from the
 * computer instead (PcShare), unpaced.
 */
final class FafFiles {
    private static final String GAME_URL = "https://content.faforever.com/faf/updaterNew/updates_faf_files/";
    private static final String LATEST_URL = "https://api.github.com/repos/FAForever/fa/releases/latest";
    /**
     * The first page: GitHub lists the highest numbers there.
     */
    private static final String TAGS_URL = "https://api.github.com/repos/FAForever/fa/tags?per_page=100";
    /**
     * A game version's tag is a number and nothing else: "3840", not "v1.5.3634" or "patch_3608".
     */
    private static final Pattern VERSION = Pattern.compile("\\d{4,6}");
    /**
     * Lower versions tried when FAF's updater doesn't have the latest release's files yet: a deploy lags its tag.
     */
    private static final int LOWER_TRIES = 5;
    /**
     * The packages FAF's init file mounts (tools/replays/Prewarm.cpp); a version may leave out all but two.
     */
    private static final String[] PACKAGES = {"effects", "env", "etc", "loc", "lua", "meshes", "mods", "projectiles",
        "textures", "units"};
    private static final Set<String> REQUIRED = Set.of("lua", "units");
    private static final long REQUEST_GAP_MS = 1000;
    /**
     * The waits before each try again after a dropped connection; a download goes on from where it stopped.
     */
    private static final long[] RETRY_MS = {2_000, 5_000, 15_000, 30_000};

    private static long sLastRequest;

    private final String userAgent;
    /**
     * fa_path.lua's ClientVersion, as scfa-re-setup writes its own.
     */
    private final String client;
    private final AtomicBoolean cancelled;

    FafFiles(String appVersion, AtomicBoolean cancelled) {
        this.cancelled = cancelled;
        userAgent = "scfa-re-android/" + appVersion + " (+https://github.com/Draiget/scfa-re)";
        client = "scfa-re-android " + appVersion;
    }

    /**
     * An answer of FAF's servers or GitHub's that isn't the file: its HTTP status.
     */
    static final class StatusException extends IOException {
        final int status;

        StatusException(int status, String url) {
            super("HTTP " + status + " from " + url);
            this.status = status;
        }
    }

    /**
     * The installed FAF game version recorded in fa_path.lua, or 0 when unavailable.
     */
    static int installedVersion(Context context) {
        if (!GameFiles.storageAccessible(context)) {
            return 0;
        }
        return parseVersion(ReplayRequest.version(
            GameFiles.readTextOrEmpty(new File(GameFiles.faf(context), "fa_path.lua"))));
    }

    static int parseVersion(String raw) {
        if (raw == null || !VERSION.matcher(raw).matches()) {
            return 0;
        }
        try {
            return Integer.parseInt(raw);
        } catch (NumberFormatException e) {
            return 0;
        }
    }

    static boolean isUpdateAvailable(int installed, int latest) {
        return latest > 0 && latest > installed;
    }

    /**
     * Checks installed `.nx2` archives in `faf/gamedata/` by full CRC32 and returns `faf/gamedata/<name>` paths of any
     * corrupted ones.
     */
    static Set<String> damagedArchives(File faf, AtomicBoolean cancelled) {
        Set<String> damaged = new HashSet<>();
        File gamedata = new File(faf, "gamedata");
        File[] files = gamedata.listFiles();
        if (files == null) {
            return damaged;
        }
        for (File file : files) {
            if (cancelled.get()) {
                break;
            }
            if (file.isFile() && file.getName().toLowerCase(Locale.ROOT).endsWith(".nx2")
                && !GameFiles.isWholeArchive(file, cancelled)) {
                damaged.add("faf/gamedata/" + file.getName());
            }
        }
        return damaged;
    }

    /**
     * The game version to download: FAF's latest release, or the highest version below it FAF's updater has when the
     * release isn't on it yet.
     */
    int newest() throws IOException {
        String tag;
        try {
            tag = new JSONObject(github(LATEST_URL)).getString("tag_name");
        } catch (JSONException e) {
            throw new IOException("GitHub's answer has no release of FAForever/fa", e);
        }
        if (!VERSION.matcher(tag).matches()) {
            throw new IOException("FAForever/fa's latest release is " + tag + ", not a game version");
        }
        int latest = Integer.parseInt(tag);
        if (onUpdater(latest)) {
            return latest;
        }
        List<Integer> lower = new ArrayList<>();
        try {
            JSONArray tags = new JSONArray(github(TAGS_URL));
            for (int i = 0; i < tags.length(); ++i) {
                String name = tags.getJSONObject(i).optString("name");
                if (VERSION.matcher(name).matches() && Integer.parseInt(name) < latest) {
                    lower.add(Integer.parseInt(name));
                }
            }
        } catch (JSONException e) {
            throw new IOException("GitHub's answer has no tags of FAForever/fa", e);
        }
        Collections.sort(lower, Collections.reverseOrder());
        for (int version : lower.subList(0, Math.min(LOWER_TRIES, lower.size()))) {
            if (onUpdater(version)) {
                return version;
            }
        }
        throw new IOException("FAF's updater has no files of version " + latest + " or the ones below it yet");
    }

    /**
     * Downloads `version` into FAF's data folder: into a ".part" folder first, which a download that was stopped goes
     * on from, put into place when every file is in. A package the computer's share `pc` (or null) has at the
     * size FAF publishes comes from the computer; FAF still names the version and the sizes, and gives the init file.
     */
    GameFiles.Result download(Context context, int version, PcShare.Offer pc, GameFiles.Progress progress) {
        return download(context, version, pc, null, progress);
    }

    GameFiles.Result download(Context context, int version, PcShare.Offer pc, Set<String> forcePaths,
                              GameFiles.Progress progress) {
        if (!GameFiles.storageAccessible(context)) {
            return GameFiles.Result.failed(context.getString(R.string.storage_permission_needed));
        }
        File faf = GameFiles.faf(context);
        File part = GameFiles.part(faf);
        File gamedata = new File(part, "gamedata");
        try {
            GameFiles.makeFolder(GameFiles.home(context));
            byte[] initBytes = bytes(GAME_URL + "init_faf_" + version + ".lua");
            if (cancelled.get()) {
                return GameFiles.Result.of(GameFiles.Result.Status.CANCELLED);
            }
            GameFiles.finishFolder(faf);

            // Files another version's download left are that version's.
            File stamp = new File(part, ".version");
            if (part.isDirectory() && !Integer.toString(version).equals(GameFiles.readTextOrEmpty(stamp))) {
                GameFiles.deleteTree(part);
            }
            GameFiles.makeFolder(gamedata);
            GameFiles.writeText(stamp, Integer.toString(version));

            // What each package weighs; a package this version doesn't publish is left out.
            Map<String, Long> published = new LinkedHashMap<>();
            for (String name : PACKAGES) {
                long size;
                try {
                    size = length(GAME_URL + name + "." + version + ".nx2");
                } catch (StatusException e) {
                    if (e.status == 404 && !REQUIRED.contains(name)) {
                        continue;
                    }
                    throw e;
                }
                if (cancelled.get()) {
                    return GameFiles.Result.of(GameFiles.Result.Status.CANCELLED);
                }
                published.put(name, size);
            }
            Plan plan = plan(faf, version, initBytes, published, forcePaths);
            Map<String, Long> toDownload = plan.packages;
            long total = 0;
            long needed = 0;
            for (Map.Entry<String, Long> entry : toDownload.entrySet()) {
                long size = entry.getValue();
                File file = new File(gamedata, entry.getKey() + ".nx2");
                total = size < 0 || total < 0 ? -1 : total + size;
                needed += toFetch(file, size);
            }
            if (plan.inPlace && toDownload.isEmpty()) {
                ensureFaPath(context, faf, version);
                GameFiles.deleteTree(part);
                GameFiles.imported(context, GameFiles.Kind.FAF, List.of());
                return GameFiles.Result.of(GameFiles.Result.Status.OK);
            }
            if (pc != null) {
                long pcBytes = 0;
                int pcFiles = 0;
                for (Map.Entry<String, Long> entry : toDownload.entrySet()) {
                    PcShare.Shared shared = pc.find("faf/gamedata/" + entry.getKey() + ".nx2");
                    if (shared != null && shared.size == entry.getValue()) {
                        pcBytes += toFetch(new File(gamedata, entry.getKey() + ".nx2"), shared.size);
                        pcFiles++;
                    }
                }
                if (pcFiles > 0) {
                    pc.addPlanned(pcBytes, pcFiles);
                }
            }
            long room = new StatFs(GameFiles.home(context).getPath()).getAvailableBytes() - 256L * 1024 * 1024;
            if (total >= 0 && needed > room) {
                return GameFiles.Result.noRoom(needed - Math.max(room, 0));
            }

            long done = 0;
            int filesDone = 0;
            int filesTotal = toDownload.size();
            for (Map.Entry<String, Long> entry : toDownload.entrySet()) {
                File file = new File(gamedata, entry.getKey() + ".nx2");
                long size = entry.getValue();
                boolean broken = GameFiles.isBrokenFaf(forcePaths, "gamedata/" + file.getName());
                if (broken && file.isFile() && !GameFiles.isWholeArchive(file, cancelled)) {
                    file.delete(); // the computer's, from a try that ended before it was read
                }
                if (!(file.isFile() && file.length() == size)) {
                    long before = done;
                    long all = total;
                    int doneFiles = filesDone;
                    Bytes heard = bytes -> progress.copied(before + bytes, all, doneFiles, filesTotal);
                    String url = GAME_URL + entry.getKey() + "." + version + ".nx2";
                    PcShare.Shared shared = pc != null ? pc.find("faf/gamedata/" + entry.getKey() + ".nx2") : null;
                    boolean had = false;
                    if (shared != null && shared.size == size) {
                        try {
                            downloadPackage(pc.url(shared), file, size, heard);
                            had = !broken || GameFiles.isWholeArchive(file, cancelled);
                            if (!had) {
                                file.delete(); // the computer's own copy is damaged too
                            }
                        } catch (PcShare.Cancelled e) {
                            throw e;
                        } catch (IOException e) {
                            pc = null; // it stopped sharing or left: the rest comes from FAF's server
                        }
                    }
                    if (!had) {
                        downloadPackage(url, file, size, heard);
                    }
                }
                filesDone++;
                done += size;
                progress.copied(done, total, filesDone, filesTotal);
            }

            if (plan.inPlace) {
                List<String> relPaths = new ArrayList<>(toDownload.size());
                for (String name : toDownload.keySet()) {
                    relPaths.add("gamedata/" + name + ".nx2");
                }
                GameFiles.installRepairedFiles(part, faf, relPaths, cancelled);
                ensureFaPath(context, faf, version);
                GameFiles.deleteTree(part);
                GameFiles.imported(context, GameFiles.Kind.FAF, List.of());
                return GameFiles.Result.of(GameFiles.Result.Status.OK);
            }

            File init = new File(new File(part, "bin"), "init_faf.lua");
            GameFiles.makeFolder(init.getParentFile());
            GameFiles.writeBytes(init, initBytes);
            GameFiles.writeFaPath(new File(part, "fa_path.lua"), GameFiles.fa(context), version, client);
            GameFiles.Result result = GameFiles.put(part, faf, cancelled);
            if (result.status == GameFiles.Result.Status.OK) {
                GameFiles.imported(context, GameFiles.Kind.FAF, List.of());
            }
            return result;
        } catch (PcShare.Cancelled e) {
            return GameFiles.Result.of(GameFiles.Result.Status.CANCELLED);
        } catch (IOException | RuntimeException e) {
            return GameFiles.Result.failed(String.valueOf(e.getMessage()));
        }
    }

    /**
     * What a download has to get.
     */
    static final class Plan {
        /**
         * `packages` replace those of the same version one by one; else they are all of it, and go in together.
         */
        final boolean inPlace;
        /**
         * Their names and sizes.
         */
        final Map<String, Long> packages;

        Plan(boolean inPlace, Map<String, Long> packages) {
            this.inPlace = inPlace;
            this.packages = packages;
        }
    }

    /**
     * What of `version`, whose packages are `published` and whose init file is `init`, `faf` lacks: only the packages
     * that are missing, unreadable or among the `broken` ones when it holds that version already. fa_path.lua says
     * which one it holds; the init file alone doesn't, as FAF seldom changes it.
     */
    static Plan plan(File faf, int version, byte[] init, Map<String, Long> published, Set<String> broken) {
        File gamedata = new File(faf, "gamedata");
        Map<String, Long> stale = new LinkedHashMap<>();
        for (Map.Entry<String, Long> entry : published.entrySet()) {
            String path = "gamedata/" + entry.getKey() + ".nx2";
            if (GameFiles.isBrokenFaf(broken, path) || !GameFiles.isIntactFile(new File(faf, path), entry.getValue())) {
                stale.put(entry.getKey(), entry.getValue());
            }
        }
        String installed = ReplayRequest.version(GameFiles.readTextOrEmpty(new File(faf, "fa_path.lua")));
        // Without a version to read, packages that all have this one's sizes are this one's.
        boolean sameVersion = installed.equals(Integer.toString(version)) || (installed.isEmpty() && stale.isEmpty());
        boolean inPlace = sameVersion && !GameFiles.hasPendingImport(faf) && gamedata.isDirectory()
            && !GameFiles.isBrokenFaf(broken, "bin/init_faf.lua")
            && Arrays.equals(GameFiles.readBytesOrNull(new File(faf, "bin/init_faf.lua")), init);
        return new Plan(inPlace, inPlace ? stale : published);
    }

    private void ensureFaPath(Context context, File faf, int version) throws IOException {
        File faPath = new File(faf, "fa_path.lua");
        String text = GameFiles.readTextOrEmpty(faPath);
        if (GameFiles.parseFaPath(text) == null || ReplayRequest.version(text).isEmpty()) {
            GameFiles.writeFaPath(faPath, GameFiles.fa(context), version, client);
        } else {
            GameFiles.repairFaPathIfNeeded(GameFiles.home(context));
        }
    }

    /**
     * Whether FAF's updater has `version`'s files: its init file, which is the last of them.
     */
    private boolean onUpdater(int version) throws IOException {
        try {
            length(GAME_URL + "init_faf_" + version + ".lua");
            return true;
        } catch (StatusException e) {
            if (e.status == 404) {
                return false;
            }
            throw e;
        }
    }

    private String github(String url) throws IOException {
        try {
            return new String(bytes(url), StandardCharsets.UTF_8);
        } catch (StatusException e) {
            if (e.status == 403 || e.status == 429) {
                // Without a key GitHub answers 60 requests an hour from one address, which a phone may share.
                throw new IOException("GitHub's limit for this network is used up; try again in an hour", e);
            }
            throw e;
        }
    }

    interface Bytes {
        void downloaded(long bytes);
    }

    /**
     * One request at a time, a second apart.
     */
    private void pace() throws IOException {
        synchronized (FafFiles.class) {
            PcShare.pause(sLastRequest + REQUEST_GAP_MS - SystemClock.elapsedRealtime(), cancelled::get);
            sLastRequest = SystemClock.elapsedRealtime();
        }
    }

    /**
     * A computer's share on this network, not a server on the internet.
     */
    private static boolean isNearby(String url) {
        return url.startsWith("http://");
    }

    private HttpURLConnection open(String url, String method, long from) throws IOException {
        boolean nearby = isNearby(url);
        if (!nearby) {
            pace(); // FAF's servers and GitHub's; a computer on this network needn't be spared
        }
        HttpURLConnection connection = (HttpURLConnection) new URL(url).openConnection();
        connection.setRequestMethod(method);
        connection.setConnectTimeout(nearby ? 10_000 : 30_000);
        connection.setReadTimeout(nearby ? 15_000 : 60_000);
        connection.setRequestProperty("User-Agent", userAgent);
        if (from > 0) {
            connection.setRequestProperty("Range", "bytes=" + from + "-");
        }
        int status = connection.getResponseCode();
        if (status != HttpURLConnection.HTTP_OK && status != HttpURLConnection.HTTP_PARTIAL) {
            connection.disconnect();
            throw new StatusException(status, url);
        }
        return connection;
    }

    /**
     * The file's length, -1 when the server doesn't say it.
     */
    private long length(String url) throws IOException {
        return withRetries(url, () -> {
            HttpURLConnection connection = open(url, "HEAD", 0);
            try {
                return connection.getContentLengthLong();
            } finally {
                connection.disconnect();
            }
        });
    }

    private byte[] bytes(String url) throws IOException {
        return withRetries(url, () -> {
            HttpURLConnection connection = open(url, "GET", 0);
            try (InputStream in = connection.getInputStream()) {
                ByteArrayOutputStream out = new ByteArrayOutputStream();
                byte[] buffer = new byte[64 * 1024];
                for (int read; (read = in.read(buffer)) > 0; ) {
                    out.write(buffer, 0, read);
                }
                return out.toByteArray();
            } finally {
                connection.disconnect();
            }
        });
    }

    /**
     * The bytes of a package of `size` that `file` and its .part, which downloadPackage goes on from, don't have.
     */
    static long toFetch(File file, long size) {
        if (size < 0 || (file.isFile() && file.length() == size)) {
            return 0;
        }
        long have = new File(file.getPath() + ".part").length();
        return have <= size ? size - have : size;
    }

    /**
     * Downloads `url` to `file` through `file`.part, which a dropped connection (or a later start) goes on from with a
     * Range request; a package goes into place only whole, as an archive that opens.
     */
    private void downloadPackage(String url, File file, long size, Bytes progress) throws IOException {
        File part = new File(file.getPath() + ".part");
        if (size >= 0 && part.length() > size) {
            part.delete(); // not this file's start
        }
        // A part already whole (the app ended before it went into place) needs no request, which would be refused.
        withRetries(url, () -> size >= 0 && part.length() == size ? null : fetch(url, file, part, progress));
        try {
            new ZipFile(part).close();
        } catch (IOException e) {
            // An error page or a cut file can't go into place: the next try starts it over.
            part.delete();
            throw new IOException(file.getName() + " came incomplete: " + e.getMessage(), e);
        }
        if (!part.renameTo(file)) {
            throw new IOException("couldn't rename " + part + " to " + file);
        }
    }

    /**
     * One try at `url`, from where `part` stopped.
     */
    private Void fetch(String url, File file, File part, Bytes progress) throws IOException {
        long from = part.length();
        HttpURLConnection connection = open(url, "GET", from);
        try (InputStream in = connection.getInputStream()) {
            // A server that sends the whole file for a Range request starts it over.
            boolean resumed = from > 0 && connection.getResponseCode() == HttpURLConnection.HTTP_PARTIAL;
            long expected = connection.getContentLengthLong();
            long start = resumed ? from : 0;
            long got = 0;
            byte[] buffer = new byte[256 * 1024];
            try (OutputStream out = new FileOutputStream(part, resumed)) {
                for (int read; (read = in.read(buffer)) > 0; ) {
                    if (cancelled.get()) {
                        throw new PcShare.Cancelled();
                    }
                    out.write(buffer, 0, read);
                    got += read;
                    progress.downloaded(start + got);
                }
            }
            if (expected >= 0 && got != expected) {
                throw new IOException(file.getName() + " stopped at " + (start + got) + " bytes");
            }
        } finally {
            connection.disconnect();
        }
        return null;
    }

    private interface Request<T> {
        T run() throws IOException;
    }

    /**
     * `request` again after a dropped connection; an answer with a status, or a cancel, is final. A computer nearby
     * gets fewer tries: FAF's server has what it doesn't give.
     */
    private <T> T withRetries(String url, Request<T> request) throws IOException {
        int retries = isNearby(url) ? 2 : RETRY_MS.length;
        for (int attempt = 0; ; ++attempt) {
            try {
                return request.run();
            } catch (StatusException | PcShare.Cancelled e) {
                throw e;
            } catch (IOException e) {
                if (attempt == retries) {
                    throw new IOException(url + ": " + e.getMessage(), e);
                }
                PcShare.pause(RETRY_MS[attempt], cancelled::get);
            }
        }
    }
}
