package dev.draiget.scfare;

import android.app.Activity;
import android.app.ActivityManager;
import android.content.Intent;
import android.os.Bundle;
import android.os.Process;
import android.view.Gravity;
import android.widget.FrameLayout;
import android.widget.ProgressBar;

import java.io.File;
import java.util.List;

/**
 * Trampoline activity running in a separate {@code :restart} process so the game process can exit completely (closing
 * all open .scd/.nx2 handles and native state) before {@link SetupActivity} opens in {@code ACTION_GAME_FILES} mode.
 */
public class RestartToSetupActivity extends Activity {
    static final String EXTRA_OLD_PID = "old_pid";
    private boolean started;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        FrameLayout root = new FrameLayout(this);
        root.setBackgroundColor(getColor(R.color.page));
        ProgressBar spinner = new ProgressBar(this);
        FrameLayout.LayoutParams params = new FrameLayout.LayoutParams(
            FrameLayout.LayoutParams.WRAP_CONTENT, FrameLayout.LayoutParams.WRAP_CONTENT, Gravity.CENTER);
        root.addView(spinner, params);
        setContentView(root);
    }

    @Override
    protected void onResume() {
        super.onResume();
        if (started) {
            return;
        }
        started = true;
        int oldPid = getIntent().getIntExtra(EXTRA_OLD_PID, -1);
        new Thread(() -> {
            if (oldPid > 0 && oldPid != Process.myPid()) {
                for (int waited = 0; waited < 1800 && isPidAlive(oldPid); waited += 25) {
                    sleepQuietly(25);
                }
                if (isPidAlive(oldPid)) {
                    Process.killProcess(oldPid);
                    for (int waited = 0; waited < 500 && isPidAlive(oldPid); waited += 25) {
                        sleepQuietly(25);
                    }
                }
            }
            runOnUiThread(() -> {
                if (isFinishing() || isDestroyed()) {
                    return;
                }
                startActivity(new Intent(SetupActivity.ACTION_GAME_FILES, null, this, SetupActivity.class)
                    .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_CLEAR_TASK
                        | Intent.FLAG_ACTIVITY_NO_ANIMATION));
                finish();
                overridePendingTransition(0, 0);
            });
        }, "restart to setup").start();
    }

    @Override
    @SuppressWarnings("deprecation")
    public void onBackPressed() {
        // Ignore back while waiting for the game process to finish exiting.
    }

    private boolean isPidAlive(int pid) {
        ActivityManager manager = getSystemService(ActivityManager.class);
        if (manager != null) {
            List<ActivityManager.RunningAppProcessInfo> processes = manager.getRunningAppProcesses();
            if (processes != null) {
                for (ActivityManager.RunningAppProcessInfo info : processes) {
                    if (info.pid == pid) {
                        return true;
                    }
                }
            }
        }
        return new File("/proc/" + pid).exists();
    }

    private static void sleepQuietly(long ms) {
        try {
            Thread.sleep(ms);
        } catch (InterruptedException ignored) {
            Thread.currentThread().interrupt();
        }
    }
}
