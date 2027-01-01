package dev.draiget.scfare;

import android.app.Activity;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.net.Uri;
import android.os.Bundle;
import android.os.SystemClock;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;

/**
 * Accept one replay from the client. Never forward the caller's intent or command line to SDL.
 */
public final class ReplayActivity extends Activity {
    private static boolean preparing;

    static boolean preparing() {
        return preparing;
    }

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        Intent intent = getIntent();
        if (!StatusProvider.allowed(this, getCallingPackage()) || !ReplayRequest.ACTION.equals(intent.getAction())
            || !StatusProvider.TOKEN.spend(intent.getStringExtra(ReplayRequest.EXTRA + "TOKEN"), SystemClock.elapsedRealtime())) {
            refuse("CALLER", "The client needs a fresh replay token.");
            return;
        }
        if (preparing || SetupActivity.open() || GameActivity.runs()) {
            refuse("BUSY", "Close the game or its setup before starting a replay.");
            return;
        }
        Uri file = intent.getData();
        if (file != null && (!"content".equals(file.getScheme())
            || !(ReplayRequest.CLIENT + ".fileprovider").equals(file.getAuthority())
            || (intent.getFlags() & Intent.FLAG_GRANT_READ_URI_PERMISSION) == 0)) {
            refuse("REPLAY", "Grant read access to a replay from the client.");
            return;
        }
        for (String key : intent.getExtras().keySet()) {
            if (key != null && key.startsWith(ReplayRequest.EXTRA) && !ReplayRequest.supported(key)) {
                refuse("ARGUMENTS", "Unsupported replay option.");
                return;
            }
        }
        String[] args = intent.getStringArrayExtra(ReplayRequest.EXTRA + "LAUNCHER_ARGUMENTS");
        String map = intent.getStringExtra(ReplayRequest.EXTRA + "MAP");
        int version = intent.getIntExtra(ReplayRequest.EXTRA + "GAME_VERSION", -1);
        if (!ReplayRequest.valid(file != null, args, map)
            || (intent.hasExtra(ReplayRequest.EXTRA + "LAUNCHER_ARGUMENTS") && args == null)
            || (intent.hasExtra(ReplayRequest.EXTRA + "MAP") && map == null)
            || (intent.hasExtra(ReplayRequest.EXTRA + "GAME_VERSION") && version < 1)) {
            refuse("ARGUMENTS", "Supply one replay file or one loopback replay.");
            return;
        }
        preparing = true;
        new Thread(() -> prepare(file, file == null ? args[1] : null, version), "prepare replay").start();
    }

    private void prepare(Uri file, String live, int version) {
        try {
            synchronized (GameFiles.IMPORT) {
                GameFiles.finishImports(this);
                String installed = StatusProvider.installed(this);
                if (!GameFiles.ready(this, GameFiles.Kind.FA) || installed.isEmpty()
                    || (version > 0 && !installed.equals(Integer.toString(version)))) {
                    runOnUiThread(() -> failed("NO_GAME_FILES", "Set up Forged Alliance and the required FAF version"
                        + (version > 0 ? " " + version : "") + " in the engine app first."));
                    return;
                }
                GameFiles.prepareEngine(this);
            }
            String replay = file == null ? live : copy(file);
            runOnUiThread(() -> {
                if (!isFinishing() && !isDestroyed()) {
                    startActivity(new Intent(this, Player.class).putExtra("replay", replay)
                        .addFlags(Intent.FLAG_ACTIVITY_FORWARD_RESULT));
                    finish();
                } else {
                    preparing = false;
                }
            });
        } catch (IOException | PackageManager.NameNotFoundException | SecurityException e) {
            runOnUiThread(() -> failed("REPLAY", "Could not prepare the replay: " + e.getMessage()));
        }
    }

    private String copy(Uri file) throws IOException {
        File part = new File(getCacheDir(), "client.replay.part");
        int first;
        try (InputStream input = getContentResolver().openInputStream(file);
             FileOutputStream output = new FileOutputStream(part)) {
            if (input == null) {
                throw new IOException("Replay provider unavailable");
            }
            first = ReplayRequest.copy(input, output, ReplayRequest.MAX_BYTES);
        } catch (IOException | SecurityException e) {
            part.delete();
            throw e;
        }
        // The engine reads a FAF vault replay only under its own extension (LIBRARY_PlayableReplay).
        File target = new File(getCacheDir(), ReplayRequest.cacheName(first));
        if (!part.renameTo(target)) {
            part.delete();
            throw new IOException("Could not keep the replay");
        }
        return target.getPath();
    }

    private void failed(String failure, String message) {
        preparing = false;
        refuse(failure, message);
    }

    private void refuse(String failure, String message) {
        setResult(RESULT_FIRST_USER, new Intent().putExtra("failure", failure).putExtra("message", message));
        finish();
    }

    /**
     * The normal GameActivity is singleTask. This private activity stays in the caller's task for the result.
     */
    public static final class Player extends GameActivity {
        @Override
        protected void onCreate(Bundle state) {
            super.onCreate(state);
            preparing = false;
            setResult(RESULT_OK);
        }

        @Override
        protected String[] getArguments() {
            String[] base = super.getArguments();
            String[] arguments = java.util.Arrays.copyOf(base, base.length + 2);
            arguments[base.length] = "/replay";
            arguments[base.length + 1] = getIntent().getStringExtra("replay");
            return arguments;
        }
    }
}
