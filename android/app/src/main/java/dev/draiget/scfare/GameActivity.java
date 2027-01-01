package dev.draiget.scfare;

import android.app.GameManager;
import android.app.GameState;
import android.content.Context;
import android.content.Intent;
import android.os.Bundle;
import android.os.PowerManager;
import android.provider.Settings;
import android.util.DisplayMetrics;
import android.view.Display;
import android.view.HapticFeedbackConstants;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.View;
import android.view.Window;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.WindowManager;
import android.view.inputmethod.InputMethodManager;
import android.widget.RelativeLayout;

import java.io.IOException;
import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.atomic.AtomicBoolean;

import org.libsdl.app.SDLActivity;
import org.libsdl.app.SDLSurface;
import org.libsdl.app.ScfaTextEdit;

/**
 * The game: SDL's activity running the engine's client (libscfa_client.so, src/platform/posix/ClientMainPosix.cpp) on
 * the game files GameFiles put in place, as tools/release/linux/scfa-launch starts it on Linux. The client sets HOME to
 * SCFA_ANDROID_HOME (GameFiles.home), falling back to SDL_GetAndroidExternalStoragePath or the private folder.
 */
public class GameActivity extends SDLActivity {
    // The launcher status query runs on a Binder thread. Publish SDL's state after creation.
    private static volatile boolean running;
    private volatile boolean reopenSetup;
    private final AtomicBoolean restartLaunched = new AtomicBoolean();
    private volatile String saveName;
    // The wanted frame rate, kept on the UI thread alone: a surface made later is told it.
    private float frameRate;

    /**
     * Whether the game runs: it ends with the process it was started in (onDestroy).
     */
    static boolean runs() {
        return running;
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        // The setup page did this, but Android can bring back a game that was killed without that page.
        GameFiles.finishImports(this);
        super.onCreate(savedInstanceState);
        running = mActivityCreated;
        if (running) {
            getWindow().setDecorFitsSystemWindows(false);
            restoreGameScreen();
        }
    }

    @Override
    protected String[] getLibraries() {
        // SDL is linked into the client; its JNI_OnLoad is there.
        return new String[] {"scfa_client"};
    }

    @Override
    protected String[] getArguments() {
        // SDL asks once, as it starts the engine: the run before keeps its log, for a crash's report (Logs), and
        // Android notes that this process has the game (Exits).
        Logs.keepPrevious(this);
        Exits.noteGame(this);
        // Android's id for this app on this phone, which only Java can ask for: FAF's lobby wants it in the unique_id
        // (src/online/FafUidMachineAndroid.cpp).
        String id = Settings.Secure.getString(getContentResolver(), Settings.Secure.ANDROID_ID);
        if (id != null) {
            nativeSetenv("SCFA_ANDROID_ID", id);
        }
        // The folder holding fa/, faf/, Documents/ and logs/ (default app external files, or a player-chosen
        // shared folder that survives reinstalls).
        nativeSetenv("SCFA_ANDROID_HOME", GameFiles.home(this).getPath());
        // The program path first, which ClientMainPosix.cpp takes as the executable's, then the command line.
        List<String> arguments = new ArrayList<>(List.of(GameFiles.program(this).getPath(), "/init",
            GameFiles.initFile(this).getPath(), "/log", Logs.current(this).getPath()));
        if (ResetGraphicsActivity.takeRequest(this)) {
            arguments.add("/resetgraphics");
        }
        return arguments.toArray(new String[0]);
    }

    @Override
    protected SDLSurface createSDLSurface(Context context) {
        return new GameSurface(context);
    }

    /**
     * The engine's ShareLogs (platform/Process.h, through JNI from its thread): the logs to the share sheet.
     */
    public boolean shareLogs() {
        Logs.share(this, null);
        return true;
    }

    /**
     * Called from Options > Game files so the setup screen opens cleanly once this game process ends.
     */
    public boolean openGameFiles() {
        reopenSetup = true;
        runOnUiThread(this::launchRestartToSetup);
        return true;
    }

    /**
     * Returns the Android UI language code for engine startup (prefixed with '!' when explicitly changed in setup).
     */
    public String startupLanguage() {
        return AppLanguage.takeStartupLanguage(this);
    }

    /**
     * Updates Android's per-app locale to match the game's language choice, where the app has it.
     */
    public boolean setAppLanguage(String code) {
        runOnUiThread(() -> AppLanguage.syncFromGame(this, code));
        return true;
    }

    private void launchRestartToSetup() {
        if (!restartLaunched.compareAndSet(false, true)) {
            return;
        }
        reopenSetup = false;
        running = false;
        KeepRunning.need(this, KeepRunning.Need.NOTHING);
        startActivity(new Intent(this, RestartToSetupActivity.class)
            .putExtra(RestartToSetupActivity.EXTRA_OLD_PID, android.os.Process.myPid())
            .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_NO_ANIMATION));
        overridePendingTransition(0, 0);
    }

    /**
     * Called on the launcher's map worker. It owns the process and stops it on timeout or shutdown.
     */
    public Process startMapGenerator(String jar, String name, String maps, String log) throws IOException {
        return MapGenerator.start(this, jar, name, maps, log);
    }

    /**
     * Whether Reset graphics brought the player back to a game that runs (src/platform/Background.h, as shareLogs).
     */
    public boolean takeGraphicsReset() {
        return ResetGraphicsActivity.takeRequest(this);
    }

    /**
     * What goes on once the player has left the app (src/platform/Background.h, from the engine's thread).
     */
    public void keepRunning(int need) {
        runOnUiThread(() -> KeepRunning.need(this, KeepRunning.Need.values()[need]));
    }

    /**
     * The name the save dialog opened next starts with (WindowSdlPosix.cpp, from the engine's thread).
     */
    public void nameNextSave(String name) {
        saveName = name;
    }

    /**
     * SDL's save dialog has no name for the file (SDL 3.4 leaves it out on Android): the player would type one.
     */
    @Override
    public void startActivityForResult(Intent intent, int requestCode, Bundle options) {
        // Once: a later save dialog that didn't name its file (the log window's, say) starts empty.
        if (Intent.ACTION_CREATE_DOCUMENT.equals(intent.getAction()) && saveName != null) {
            intent.putExtra(Intent.EXTRA_TITLE, saveName);
            saveName = null;
        }
        super.startActivityForResult(intent, requestCode, options);
    }

    /**
     * The touch layer's buzz (WindowSdlPosix.cpp, from the engine's thread): a hold, a rest, a group stored.
     */
    public void buzz() {
        runOnUiThread(() -> {
            if (mSurface != null) {
                mSurface.performHapticFeedback(HapticFeedbackConstants.LONG_PRESS);
            }
        });
    }

    private void detachTextEdit() {
        if (mTextEdit != null) {
            if (mTextEdit instanceof ScfaTextEdit) {
                ((ScfaTextEdit) mTextEdit).closeInput();
            }
            mTextEdit.clearFocus();
            if (mLayout != null) {
                mLayout.removeView(mTextEdit);
            }
            mTextEdit = null;
        }
    }

    /**
     * Detaches and clears SDL's hidden editor so the next text session starts with a clean IME buffer.
     */
    public void clearTextInput() {
        runOnUiThread(this::detachTextEdit);
    }

    /**
     * Replaces SDL's hidden editor with a fresh {@link ScfaTextEdit} (new view/field id and empty InputConnection).
     */
    public void prepareTextInput(boolean showNow, int inputType, int x, int y, int w, int h) {
        runOnUiThread(() -> {
            if (mLayout == null) {
                return;
            }
            detachTextEdit();
            ScfaTextEdit fresh = new ScfaTextEdit(this);
            int width = Math.max(1, w);
            int height = Math.max(1, h + 15);
            RelativeLayout.LayoutParams params = new RelativeLayout.LayoutParams(width, height);
            params.leftMargin = x;
            params.topMargin = y;
            mLayout.addView(fresh, params);
            mTextEdit = fresh;
            if (showNow) {
                fresh.applyInputType(inputType);
                fresh.setVisibility(View.VISIBLE);
                fresh.requestFocus();
                InputMethodManager imm = getSystemService(InputMethodManager.class);
                if (imm != null) {
                    imm.showSoftInput(fresh, 0);
                    if (imm.isAcceptingText()) {
                        onNativeScreenKeyboardShown();
                    }
                }
            }
        });
    }

    /**
     * What the screen says of its size, for the touch layer's millimetre (src/platform/touch/ScreenSize.h, from the
     * engine's thread): the short side of the active display mode and of the largest in pixels, the panel's dots per
     * inch, the short side the apps see in pixels and their dots per inch. Phones that scale their panel down say the
     * largest mode's dots per inch in a smaller one, so the engine needs them all to tell.
     */
    @SuppressWarnings("deprecation") // the real metrics are the panel's numbers the engine's rule was measured on
    public float[] screenNumbers() {
        Display display = getDisplay();
        DisplayMetrics metrics = new DisplayMetrics();
        display.getRealMetrics(metrics);
        int largest = 0;
        for (Display.Mode mode : display.getSupportedModes()) {
            largest = Math.max(largest, shortSide(mode));
        }
        return new float[] {shortSide(display.getMode()), largest, (metrics.xdpi + metrics.ydpi) / 2,
            Math.min(metrics.widthPixels, metrics.heightPixels), metrics.densityDpi};
    }

    /**
     * The mode the player gave this game on the phone (platform/Power.h, from the engine's thread): GameManager's
     * GAME_MODE_... numbers.
     */
    public int gameMode() {
        return getSystemService(GameManager.class).getGameMode();
    }

    /**
     * What goes on in the game, for Android (SpeedAndroid.cpp): `mode` is one of GameState's MODE_... numbers.
     */
    public void gameState(boolean loading, int mode) {
        getSystemService(GameManager.class).setGameState(new GameState(loading, mode));
    }

    /**
     * The frame rate that the game keeps to, 0 for none (SpeedAndroid.cpp, from a thread of its own).
     */
    public void wantFrameRate(float framesPerSecond) {
        runOnUiThread(() -> {
            frameRate = framesPerSecond;
            if (mSurface instanceof GameSurface surface) {
                surface.wantFrameRate(framesPerSecond);
            }
        });
    }

    /**
     * The wanted rate, for GameSurface when its surface is made (UI thread).
     */
    float wantedFrameRate() {
        return frameRate;
    }

    /**
     * Whether the phone saves power, all of it or in this game (SpeedAndroid.cpp).
     */
    public boolean savesPower() {
        PowerManager power = getSystemService(PowerManager.class);
        return gameMode() == GameManager.GAME_MODE_BATTERY || (power != null && power.isPowerSaveMode());
    }

    /**
     * Android's thermal status for the engine's match log.
     */
    public int thermalStatus() {
        PowerManager power = getSystemService(PowerManager.class);
        return power == null ? -1 : power.getCurrentThermalStatus();
    }

    private static int shortSide(Display.Mode mode) {
        return Math.min(mode.getPhysicalWidth(), mode.getPhysicalHeight());
    }

    @Override
    public boolean dispatchKeyEvent(KeyEvent event) {
        // Back is the game's Escape: it closes a dialog, goes back a page, opens the game's menu. A mouse's back
        // button stays SDL's.
        if (event.getKeyCode() == KeyEvent.KEYCODE_BACK && (event.getSource() & InputDevice.SOURCE_MOUSE) != InputDevice.SOURCE_MOUSE) {
            event = new KeyEvent(event.getDownTime(), event.getEventTime(), event.getAction(), KeyEvent.KEYCODE_ESCAPE,
                event.getRepeatCount(), event.getMetaState(), event.getDeviceId(), event.getScanCode(), event.getFlags(),
                event.getSource());
        }
        return super.dispatchKeyEvent(event);
    }

    // SDL posts its initial window style asynchronously. Apply immersive mode after that message and again
    // when returning from another window. A swipe still reveals the system bars and the keyboard is untouched.
    private void restoreGameScreen() {
        Window window = getWindow();
        window.getDecorView().post(() -> {
            if (!running || !hasWindowFocus() || isFinishing() || isDestroyed()) return;
            window.clearFlags(WindowManager.LayoutParams.FLAG_FORCE_NOT_FULLSCREEN);
            WindowInsetsController controller = window.getInsetsController();
            if (controller != null) {
                controller.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
                controller.hide(WindowInsets.Type.systemBars());
            }
        });
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (hasFocus && running) restoreGameScreen();
    }

    @Override
    protected void onResume() {
        super.onResume();
        if (running) restoreGameScreen();
        KeepRunning.entered(this);
    }

    @Override
    protected void onPause() {
        super.onPause();
        KeepRunning.left(this);
    }

    @Override
    public void finish() {
        if (reopenSetup) {
            if (android.os.Looper.myLooper() == android.os.Looper.getMainLooper()) {
                launchRestartToSetup();
            } else {
                runOnUiThread(this::launchRestartToSetup);
            }
        }
        super.finish();
    }

    @Override
    protected void onDestroy() {
        super.onDestroy();
        // The engine runs once per process: after it has ended, the next start is a process of its own, not SDL's
        // second activity, which would only end the process then.
        if (mSDLMainFinished) {
            System.exit(0);
        }
    }
}
