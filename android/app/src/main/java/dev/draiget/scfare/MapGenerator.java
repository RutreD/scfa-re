package dev.draiget.scfare;

import android.content.Context;

import java.io.File;
import java.io.IOException;
import java.util.Map;

/**
 * The desktop generator needs Java 25 and headless AWT. ART has neither.
 */
final class MapGenerator {
    private MapGenerator() {}

    // Android clears the code cache on an app update. Only a complete copy gets the final name.
    private static File runtime(Context context) throws IOException {
        File home = new File(context.getCodeCacheDir(), "map-java");
        if (!home.isDirectory()) {
            File part = GameFiles.part(home);
            GameFiles.deleteTree(part);
            GameFiles.copyAssets(context.getAssets(), "map-java", part);
            if (!part.renameTo(home)) {
                throw new IOException("Cannot install Java for the map generator");
            }
        }
        return home;
    }

    /**
     * LauncherLibrary serializes generation and checks the JAR against the release digest before calling.
     */
    static Process start(Context context, String jar, String name, String maps, String log) throws IOException {
        File home = runtime(context);
        String nativeDir = context.getApplicationInfo().nativeLibraryDir;
        // Only Android's installed launcher is executed. No shell, PATH lookup or executable in writable storage.
        ProcessBuilder builder = new ProcessBuilder(nativeDir + "/libscfa_java.so",
            "-Djava.awt.headless=true", "-Djava.io.tmpdir=" + context.getCacheDir(),
            "-XX:ActiveProcessorCount=3", "-Xmx768m", "-jar", jar, "--map-name", name);
        Map<String, String> env = builder.environment();
        env.put("JAVA_HOME", home.getPath());
        // libjli expects the server VM first. Otherwise it tries to restart through bin/java.
        env.put("LD_LIBRARY_PATH", home + "/lib/server:" + home + "/lib:" + home + "/../lib:" + nativeDir);
        return builder.directory(new File(maps)).redirectErrorStream(true).redirectOutput(new File(log)).start();
    }
}
