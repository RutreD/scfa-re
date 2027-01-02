package dev.draiget.scfare;

import android.app.Activity;
import android.app.AlertDialog;
import android.app.Dialog;
import android.content.ActivityNotFoundException;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.content.res.ColorStateList;
import android.content.res.Configuration;
import android.graphics.Insets;
import android.graphics.Typeface;
import android.net.ConnectivityManager;
import android.net.Uri;
import android.os.Bundle;
import android.os.Environment;
import android.os.SystemClock;
import android.provider.Settings;
import android.text.Editable;
import android.text.TextWatcher;
import android.text.format.Formatter;
import android.util.Log;
import android.view.View;
import android.view.ViewGroup;
import android.view.Window;
import android.view.WindowInsets;
import android.view.WindowManager;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputMethodManager;
import android.widget.Button;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.TextView;
import android.widget.Toast;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.net.ConnectException;
import java.net.NoRouteToHostException;
import java.net.SocketTimeoutException;
import java.text.SimpleDateFormat;
import java.util.Collections;
import java.util.Date;
import java.util.HashSet;
import java.util.List;
import java.util.Locale;
import java.util.Objects;
import java.util.Set;
import java.util.concurrent.CompletableFuture;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.concurrent.atomic.AtomicReference;

/**
 * The app's first page. On the first start it lets the player pick the data folder (app folder or a shared folder that
 * survives reinstalls) and sync Forged Alliance's files, FAF's game files and UI mods over Wi-Fi from a computer running
 * scfa-re (PcShare), chosen here or via its QR code. Without a computer, Forged Alliance's files come from Steam
 * (SteamSignInActivity) and FAF's from FAF.
 * Every start after that goes on into the game at once. The app icon's menu brings the page back (GameFilesActivity) to
 * verify files, switch storage, or sync again.
 */
public class SetupActivity extends Activity {
    /**
     * The action of an intent that asks for the page although the game files are there (GameFilesActivity).
     */
    static final String ACTION_GAME_FILES = "dev.draiget.scfare.GAME_FILES";
    /**
     * Extra set by the transfer-complete notification's Play action to launch the game directly.
     */
    static final String EXTRA_AUTO_PLAY = "dev.draiget.scfare.AUTO_PLAY";
    /**
     * Approximate space required for Forged Alliance (Steam install) + FAF files + reserve (decimal bytes).
     */
    private static final long ESTIMATED_GAME_BYTES = 10_000_000_000L;

    /**
     * The pickers' answers: a shared data folder or QR scanner.
     */
    private static final int CHOSE_STORAGE = 2;
    private static final int CHOSE_QR = 3;
    private static final int REQ_NOTIFICATIONS = 3;
    /**
     * The answer about the local network (LocalNetwork).
     */
    private static final int REQ_LOCAL_NETWORK = 4;
    private static final String STATE_PENDING_STORAGE_PICK = "pendingStoragePick";
    private static final String STATE_PENDING_STEAM_VERIFY = "pendingSteamVerify";
    private static final String STATE_QR_FOR_VERIFY = "qrForVerify";
    private static final String STATE_STAY_ON_PAGE = "stayOnPage";
    private static final String FAF_PREFS = "setup_faf_version";
    private static final String PREF_FAF_LATEST = "latest_version";
    private static final String PREF_FAF_CHECK_MS = "latest_check_ms";
    private static final String PREF_FAF_CHECK_OK = "latest_check_ok";
    private static final long FAF_CHECK_OK_TTL_MS = 60L * 60L * 1000L;
    private static final long FAF_CHECK_FAIL_TTL_MS = 10L * 60L * 1000L;

    private final AtomicBoolean cancelled = new AtomicBoolean();
    private final AtomicBoolean fafCheckCancelled = new AtomicBoolean();
    private volatile int latestFafVersion;
    private int installedFafVersion;
    private boolean checkingFafUpdate;
    private volatile List<PcShare.Pc> lastFoundPcs = Collections.emptyList();
    private volatile PcShare.Offer activeOffer;
    /**
     * The question whether to take another computer (agreed), while it shows.
     */
    private Dialog question;
    private boolean pcTransferActive;
    /**
     * A Steam sign-in held in memory until the player signs out or launches the game (PLAY), and the transfer using it.
     */
    private final Object steamLock = new Object();
    private SteamDownload signedInSteam;
    private String signedInAccount = "";
    private SteamDownload steam;
    private int steamRunId;
    private boolean steamInUse;
    private boolean closeSteamWhenDone;
    private boolean verifyingActive;
    private boolean hasCamera;
    private boolean metalLook;
    private String appliedLocales;
    private boolean recreatingForLocale;
    private boolean busy;
    private Runnable afterAnswer; // what waits for the answer about the local network
    private boolean askedNotifications;
    private boolean pendingStoragePick;
    private boolean pendingSteamVerify;
    private boolean qrForVerify;
    private boolean stayOnPage;
    private String lastStoragePath;
    private boolean lastStorageAccessible;
    private boolean storageStateInitialized;
    private static int pages;

    static boolean open() {
        return pages != 0;
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        if (savedInstanceState != null) {
            pendingStoragePick = savedInstanceState.getBoolean(STATE_PENDING_STORAGE_PICK, false);
            pendingSteamVerify = savedInstanceState.getBoolean(STATE_PENDING_STEAM_VERIFY, false);
            qrForVerify = savedInstanceState.getBoolean(STATE_QR_FOR_VERIFY, false);
            stayOnPage = savedInstanceState.getBoolean(STATE_STAY_ON_PAGE, false);
        }
        pages++;
        if (ReplayActivity.preparing() || GameActivity.runs()) {
            // A replay the FAF client started runs in the client's task, so the icon can't bring it back.
            Toast.makeText(this, R.string.game_runs, Toast.LENGTH_LONG).show();
            finish();
            return;
        }
        GameFiles.finishImports(this);
        boolean again = ready();
        if (shouldAutoPlay(again, stayOnPage, getIntent())) {
            play();
            return;
        }
        stayOnPage = true;
        setContentView(R.layout.setup);
        applyLauncherLook();
        appliedLocales = getResources().getConfiguration().getLocales().toLanguageTags();
        clearOfSystemBars();
        Button pcChoose = findViewById(R.id.pc_choose);
        pcChoose.setOnClickListener(view -> askComputer(false));
        findViewById(R.id.verify_files).setOnClickListener(view -> askComputer(true));
        findViewById(R.id.faf_download).setOnClickListener(view -> download());
        findViewById(R.id.faf_update_inline).setOnClickListener(view -> download());
        findViewById(R.id.steam_download).setOnClickListener(view -> signInToSteam());
        findViewById(R.id.steam_sign_out).setOnClickListener(view -> {
            if (!busy) {
                closeSteamSignIn();
                refreshStorageAndStatuses();
            }
        });
        hasCamera = getPackageManager().hasSystemFeature(PackageManager.FEATURE_CAMERA_ANY);
        View scanQr = findViewById(R.id.pc_scan_qr);
        scanQr.setVisibility(hasCamera ? View.VISIBLE : View.GONE);
        if (!hasCamera && pcChoose.getLayoutParams() instanceof LinearLayout.LayoutParams params) {
            params.setMarginStart(0);
            pcChoose.setLayoutParams(params);
        }
        scanQr.setOnClickListener(view -> {
            qrForVerify = false;
            openQrScanner();
        });
        findViewById(R.id.storage_change).setOnClickListener(view -> {
            if (!busy) {
                showStorageDialog();
            }
        });
        findViewById(R.id.play).setOnClickListener(view -> {
            view.setEnabled(false); // once: a second tap would start the game again
            play();
        });
        findViewById(R.id.cancel_transfer).setOnClickListener(view -> {
            if (!busy) {
                return;
            }
            view.setEnabled(false);
            ((Button) view).setText(R.string.cancelling);
            cancelled.set(true);
            stopSteam();
        });
        findViewById(R.id.lang_toggle).setOnClickListener(view -> {
            if (!busy) {
                showLanguageDialog();
            }
        });
        refreshStorageAndStatuses();
        offerLink(getIntent());
        if (PcShare.Unfinished.get(this) != null && GameFiles.storageAccessible(this)) {
            askComputer(); // whether to go on with it
        }
    }

    /**
     * Styles the setup screen in the chamfered Metal look when {@code scfa_launcher_look} is {@code metal} in
     * {@code Game.prefs}.
     */
    private void applyLauncherLook() {
        metalLook = LauncherLook.isMetal(this);
        if (!metalLook) {
            return;
        }
        View decor = getWindow().getDecorView();
        decor.setBackgroundColor(MetalFrameDrawable.PAGE);
        View pageView = findViewById(R.id.page);
        if (pageView != null) {
            pageView.setBackgroundColor(MetalFrameDrawable.PAGE);
        }
        View bar = findViewById(R.id.bar);
        if (bar != null) {
            bar.setBackgroundColor(MetalFrameDrawable.RAIL);
        }
        View barDivider = findViewById(R.id.bar_divider);
        if (barDivider != null) {
            barDivider.setBackgroundColor(MetalFrameDrawable.LINE);
        }
        MetalFrameDrawable.applyTree(this, decor);
        int[] headings = {R.id.engine_label, R.id.pc_heading, R.id.steam_heading, R.id.files_heading};
        for (int id : headings) {
            if (findViewById(id) instanceof TextView tv) {
                tv.setTextColor(MetalFrameDrawable.GLOW);
            }
        }
    }

    private void applyDialogLook(Dialog dialog) {
        if (dialog != null && dialog.getWindow() != null && metalLook) {
            View decor = dialog.getWindow().getDecorView();
            MetalFrameDrawable.applyTree(this, decor);
            View content = dialog.findViewById(android.R.id.content);
            if (content instanceof ViewGroup group && group.getChildCount() > 0) {
                View card = group.getChildAt(0);
                int pl = card.getPaddingLeft();
                int pt = card.getPaddingTop();
                int pr = card.getPaddingRight();
                int pb = card.getPaddingBottom();
                card.setBackground(MetalFrameDrawable.panel(this));
                card.setPadding(pl, pt, pr, pb);
            }
        }
    }

    /**
     * Whether onCreate should skip the setup page and launch the game straight away.
     */
    static boolean shouldAutoPlay(boolean ready, boolean stayOnPage, String action, int flags) {
        return ready && !stayOnPage && !asksForPage(action, flags);
    }

    private static boolean shouldAutoPlay(boolean ready, boolean stayOnPage, Intent intent) {
        return intent == null
            ? shouldAutoPlay(ready, stayOnPage, null, 0)
            : shouldAutoPlay(ready, stayOnPage, intent.getAction(), intent.getFlags());
    }

    /**
     * Whether `action`/`flags` ask for this page. From the recent apps, after the game has ended, Android starts the
     * app with the intent its task began with once more: that start goes into the game.
     */
    static boolean asksForPage(String action, int flags) {
        return ACTION_GAME_FILES.equals(action)
            && (flags & Intent.FLAG_ACTIVITY_LAUNCHED_FROM_HISTORY) == 0;
    }

    /**
     * A link from a computer's page while the page is open (the activity is singleTask).
     */
    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        if (intent != null && intent.getBooleanExtra(EXTRA_AUTO_PLAY, false)) {
            setIntent(new Intent());
            if (!busy && ready() && GameFiles.storageAccessible(this)) {
                play();
                return;
            }
        }
        if (findViewById(R.id.pc_choose) != null) {
            offerLink(intent);
        }
    }

    /**
     * Android draws the page under the status bar, the navigation bar and a cut-out: the bar's colour runs under them,
     * as the launcher's bar fills the top of the screen, and the bar's and the page's contents keep clear of them.
     */
    private void clearOfSystemBars() {
        View bar = findViewById(R.id.bar);
        View page = findViewById(R.id.page);
        View panel = findViewById(R.id.panel);
        findViewById(android.R.id.content).setOnApplyWindowInsetsListener((view, insets) -> {
            Insets clear = insets.getInsets(WindowInsets.Type.systemBars() | WindowInsets.Type.displayCutout());
            bar.setPadding(clear.left, clear.top, clear.right, 0);
            page.setPadding(clear.left, 0, clear.right, clear.bottom);
            int width = view.getWidth() > 0 ? view.getWidth() : getResources().getDisplayMetrics().widthPixels;
            int available = width - clear.left - clear.right;
            if (available > dp(48) && panel != null) {
                int target = Math.min(available - dp(24), dp(860));
                ViewGroup.LayoutParams params = panel.getLayoutParams();
                if (params != null && params.width != target) {
                    params.width = target;
                    panel.setLayoutParams(params);
                }
            }
            return WindowInsets.CONSUMED;
        });
    }

    /**
     * Runs `then` once the player has answered whether the app may reach the local network, at once when it may.
     */
    private void askLocalNetwork(Runnable then) {
        if (LocalNetwork.allowed(this)) {
            then.run();
        } else if (afterAnswer == null) { // a second tap while Android asks changes nothing
            afterAnswer = then;
            LocalNetwork.ask(this, REQ_LOCAL_NETWORK);
        }
    }

    @Override
    public void onRequestPermissionsResult(int requestCode, String[] permissions, int[] results) {
        super.onRequestPermissionsResult(requestCode, permissions, results);
        if (requestCode != REQ_LOCAL_NETWORK) {
            return;
        }
        LocalNetwork.remember(this, results);
        if (afterAnswer != null) { // null in a page that Android made anew while it asked: it began from the start
            Runnable then = afterAnswer;
            afterAnswer = null;
            then.run();
        }
    }

    /**
     * Runs `take`, which reaches a computer on the local network, or says why it can't.
     */
    private void onLocalNetwork(Runnable take) {
        askLocalNetwork(() -> {
            if (LocalNetwork.allowed(this)) {
                take.run();
            } else {
                tell(getString(R.string.share_not_allowed));
            }
        });
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        if (findViewById(R.id.pc_choose) == null) {
            return; // Android made the page anew meanwhile, and with the files there it goes on into the game
        }
        Uri chosen = data != null ? data.getData() : null;
        if (requestCode == CHOSE_STORAGE) {
            if (busy || resultCode != RESULT_OK || chosen == null) {
                return;
            }
            File folder = GameFiles.resolveSharedFolder(chosen, Environment.getExternalStorageDirectory(),
                new File("/storage"));
            if (folder == null) {
                Toast.makeText(this, R.string.storage_bad_folder, Toast.LENGTH_LONG).show();
                return;
            }
            handleChosenStorageFolder(folder, true);
            return;
        }
        if (requestCode == CHOSE_QR) {
            if (busy || resultCode != RESULT_OK || data == null) {
                return;
            }
            if (!GameFiles.storageAccessible(this)) {
                tell(getString(R.string.storage_permission_needed));
                return;
            }
            String host = data.getStringExtra(QrScanActivity.EXTRA_HOST);
            int port = data.getIntExtra(QrScanActivity.EXTRA_PORT, PcShare.PORT);
            String pin = data.getStringExtra(QrScanActivity.EXTRA_PIN);
            if (host == null || host.isEmpty() || port <= 0 || pin == null || pin.length() != 6) {
                return;
            }
            if (!PcShare.isLocal(host)) {
                new AlertDialog.Builder(this)
                    .setTitle(R.string.share_title)
                    .setMessage(getString(R.string.share_not_local, host))
                    .setPositiveButton(android.R.string.ok, null)
                    .show();
                return;
            }
            boolean forVerify = qrForVerify;
            qrForVerify = false;
            if (forVerify) {
                verifyWithPc(host, port, pin);
            } else {
                receive(host, port, pin, PcShare.Unfinished.withMods(PcShare.Unfinished.get(this), host, pin, true));
            }
        }
    }

    private boolean probeWritable(File folder) {
        try {
            GameFiles.makeFolder(folder);
            File probe = new File(folder, ".scfa_write_check");
            try (FileOutputStream out = new FileOutputStream(probe)) {
                out.write(0);
            } finally {
                probe.delete();
            }
            return true;
        } catch (IOException | SecurityException e) {
            Toast.makeText(this, getString(R.string.storage_not_writable, folder.getPath()), Toast.LENGTH_LONG).show();
            return false;
        }
    }

    private void confirmOrApplyCustomStorage(File folder) {
        File currentHome = GameFiles.home(this);
        boolean sameFolder = currentHome != null && folder.getPath().equals(currentHome.getPath());
        if (!sameFolder
            && (GameFiles.ready(this, GameFiles.Kind.FA) || GameFiles.ready(this, GameFiles.Kind.FAF))) {
            new AlertDialog.Builder(this)
                .setTitle(R.string.storage_switch_title)
                .setMessage(getString(R.string.storage_switch_message, folder.getPath()))
                .setPositiveButton(R.string.storage_reset_confirm, (dialog, which) -> applyCustomStorage(folder))
                .setNegativeButton(android.R.string.cancel, null)
                .show();
            return;
        }
        applyCustomStorage(folder);
    }

    private void applyAndVerifyStorage(File folder) {
        if (!probeWritable(folder)) {
            return;
        }
        applyCustomStorage(folder);
        askComputer(true);
    }

    private void applyAndVerifyStorageWithSteam(File folder) {
        if (!probeWritable(folder)) {
            return;
        }
        applyCustomStorage(folder);
        if (signedInSteam == null) {
            pendingSteamVerify = true;
        }
        signInToSteam();
    }

    private void handleChosenStorageFolder(File folder, boolean promptVerifyIfFound) {
        if (!probeWritable(folder)) {
            return;
        }
        File currentHome = GameFiles.home(this);
        boolean sameFolder = currentHome != null && folder.getPath().equals(currentHome.getPath());
        if (promptVerifyIfFound && !sameFolder && GameFiles.inspectFolder(folder) == GameFiles.FolderState.HAS_GAME_FILES) {
            showFoundFilesDialog(folder, false, () -> confirmOrApplyCustomStorage(folder));
            return;
        }
        confirmOrApplyCustomStorage(folder);
    }

    private void showFoundFilesDialog(File folder, boolean showOther, Runnable onSkip) {
        String label = compactFolderLabel(folder.getPath());
        if (!GameFiles.hasFaFiles(folder)) {
            showFolderPromptDialog(
                R.string.storage_found_title,
                getString(R.string.storage_found_verify_pc_message, label),
                getString(R.string.storage_found_verify_button),
                null,
                getString(R.string.storage_found_skip),
                showOther,
                () -> applyAndVerifyStorage(folder),
                null,
                onSkip);
            return;
        }
        boolean preferSteam = signedInSteam != null;
        showFolderPromptDialog(
            R.string.storage_found_title,
            getString(R.string.storage_found_verify_message, label),
            getString(preferSteam ? R.string.storage_found_verify_steam_button : R.string.storage_found_verify_button),
            getString(preferSteam ? R.string.storage_found_verify_button : R.string.storage_found_verify_steam_button),
            getString(R.string.storage_found_skip),
            showOther,
            preferSteam ? () -> applyAndVerifyStorageWithSteam(folder) : () -> applyAndVerifyStorage(folder),
            preferSteam ? () -> applyAndVerifyStorage(folder) : () -> applyAndVerifyStorageWithSteam(folder),
            onSkip);
    }

    private void showLanguageDialog() {
        Dialog dialog = new Dialog(this, R.style.Setup_Dialog);
        dialog.setContentView(R.layout.dialog_language);
        applyDialogLook(dialog);
        Window window = dialog.getWindow();
        if (window != null) {
            int width = Math.min(getResources().getDisplayMetrics().widthPixels - dp(24), dp(520));
            window.setLayout(width, ViewGroup.LayoutParams.WRAP_CONTENT);
        }
        LinearLayout list = dialog.findViewById(R.id.lang_list);
        AppLanguage current = AppLanguage.current(this);
        AppLanguage[] languages = AppLanguage.values();
        for (int i = 0; i < languages.length; i += 2) {
            LinearLayout row = new LinearLayout(this);
            row.setOrientation(LinearLayout.HORIZONTAL);
            LinearLayout.LayoutParams rowParams = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            if (i + 2 < languages.length) {
                rowParams.bottomMargin = dp(6);
            }
            row.setLayoutParams(rowParams);

            for (int col = 0; col < 2; col++) {
                int idx = i + col;
                LinearLayout.LayoutParams cellParams = new LinearLayout.LayoutParams(
                    0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
                if (col == 0) {
                    cellParams.setMarginEnd(dp(4));
                } else {
                    cellParams.setMarginStart(dp(4));
                }
                if (idx >= languages.length) {
                    View spacer = new View(this);
                    spacer.setLayoutParams(cellParams);
                    row.addView(spacer);
                    continue;
                }
                AppLanguage lang = languages[idx];
                LinearLayout item = new LinearLayout(this);
                item.setOrientation(LinearLayout.HORIZONTAL);
                item.setGravity(android.view.Gravity.CENTER_VERTICAL);
                if (metalLook) {
                    item.setBackground(MetalFrameDrawable.pcItem(this));
                } else {
                    item.setBackgroundResource(R.drawable.pc_item);
                }
                item.setPadding(dp(12), dp(8), dp(12), dp(8));
                item.setClickable(true);
                item.setFocusable(true);
                item.setSelected(lang == current);
                item.setLayoutParams(cellParams);

                TextView name = new TextView(this);
                name.setText(lang.nativeName);
                name.setTextColor(getColor(R.color.text));
                name.setTextSize(13);
                name.setTypeface(Typeface.create("sans-serif-medium", Typeface.NORMAL));
                name.setSingleLine(true);
                name.setEllipsize(android.text.TextUtils.TruncateAt.END);
                name.setLayoutParams(new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
                item.addView(name);

                TextView code = new TextView(this);
                code.setText(lang.shortLabel);
                code.setTextColor(getColor(R.color.muted));
                code.setTextSize(11);
                LinearLayout.LayoutParams codeParams = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
                codeParams.setMarginStart(dp(8));
                code.setLayoutParams(codeParams);
                item.addView(code);

                item.setOnClickListener(view -> {
                    dialog.dismiss();
                    AppLanguage.chooseInSetup(this, lang);
                });
                row.addView(item);
            }
            list.addView(row);
        }
        dialog.findViewById(R.id.lang_dialog_cancel).setOnClickListener(view -> dialog.dismiss());
        applyDialogLook(dialog);
        dialog.show();
    }

    private void showStorageDialog() {
        Dialog dialog = new Dialog(this, R.style.Setup_Dialog);
        dialog.setContentView(R.layout.dialog_storage);
        applyDialogLook(dialog);
        Window window = dialog.getWindow();
        if (window != null) {
            int width = Math.min(getResources().getDisplayMetrics().widthPixels - dp(24), dp(540));
            window.setLayout(width, ViewGroup.LayoutParams.WRAP_CONTENT);
        }
        String custom = GameFiles.customHome(this);
        boolean hasAccess = GameFiles.hasAllFilesAccess();
        View optApp = dialog.findViewById(R.id.storage_opt_app);
        View optCustom = dialog.findViewById(R.id.storage_opt_custom);
        TextView customHint = dialog.findViewById(R.id.storage_opt_custom_hint);
        Button grantButton = dialog.findViewById(R.id.storage_dialog_grant);
        optApp.setSelected(custom == null);
        optCustom.setSelected(custom != null);
        if (custom != null) {
            String label = compactFolderLabel(custom);
            if (!hasAccess) {
                customHint.setText(label + " · " + getString(R.string.storage_permission_needed));
                customHint.setTextColor(getColor(R.color.bad));
                grantButton.setVisibility(View.VISIBLE);
                grantButton.setOnClickListener(view -> {
                    dialog.dismiss();
                    askAllFilesAccess(false);
                });
            } else {
                customHint.setText(label);
                customHint.setTextColor(getColor(R.color.good));
            }
        }
        optApp.setOnClickListener(view -> {
            dialog.dismiss();
            if (custom == null) {
                return;
            }
            if (GameFiles.ready(this, GameFiles.Kind.FA) || GameFiles.ready(this, GameFiles.Kind.FAF)) {
                new AlertDialog.Builder(this)
                    .setTitle(R.string.storage_reset_title)
                    .setMessage(R.string.storage_reset_message)
                    .setPositiveButton(R.string.storage_reset_confirm, (shown, which) -> resetStorageToAppFolder())
                    .setNegativeButton(android.R.string.cancel, null)
                    .show();
            } else {
                resetStorageToAppFolder();
            }
        });
        optCustom.setOnClickListener(view -> {
            dialog.dismiss();
            if (!GameFiles.hasAllFilesAccess()) {
                askAllFilesAccess(true);
            } else {
                openCustomStorageFlow();
            }
        });
        dialog.findViewById(R.id.storage_dialog_cancel).setOnClickListener(view -> dialog.dismiss());
        dialog.show();
    }

    private void showFolderPromptDialog(int titleRes, String message, String primaryLabel, String secondaryLabel,
                                        String skipLabel, boolean showOther, Runnable onPrimary, Runnable onSecondary,
                                        Runnable onSkip) {
        Dialog dialog = new Dialog(this, R.style.Setup_Dialog);
        dialog.setContentView(R.layout.dialog_storage_folder);
        applyDialogLook(dialog);
        Window window = dialog.getWindow();
        if (window != null) {
            int maxWidth = secondaryLabel != null ? dp(660) : dp(580);
            int width = Math.min(getResources().getDisplayMetrics().widthPixels - dp(24), maxWidth);
            window.setLayout(width, ViewGroup.LayoutParams.WRAP_CONTENT);
        }
        ((TextView) dialog.findViewById(R.id.folder_dialog_title)).setText(titleRes);
        ((TextView) dialog.findViewById(R.id.folder_dialog_message)).setText(message);
        Button primary = dialog.findViewById(R.id.folder_dialog_primary);
        primary.setText(primaryLabel);
        primary.setOnClickListener(view -> {
            dialog.dismiss();
            if (onPrimary != null) {
                onPrimary.run();
            }
        });
        Button secondary = dialog.findViewById(R.id.folder_dialog_secondary);
        if (secondaryLabel != null && onSecondary != null) {
            secondary.setText(secondaryLabel);
            secondary.setVisibility(View.VISIBLE);
            secondary.setOnClickListener(view -> {
                dialog.dismiss();
                onSecondary.run();
            });
        } else {
            secondary.setVisibility(View.GONE);
        }
        Button other = dialog.findViewById(R.id.folder_dialog_other);
        other.setVisibility(showOther ? View.VISIBLE : View.GONE);
        other.setOnClickListener(view -> {
            dialog.dismiss();
            openStorageTreePicker();
        });
        TextView skip = dialog.findViewById(R.id.folder_dialog_skip);
        if (skipLabel != null && onSkip != null) {
            skip.setText(skipLabel);
            skip.setVisibility(View.VISIBLE);
            skip.setOnClickListener(view -> {
                dialog.dismiss();
                onSkip.run();
            });
        } else {
            skip.setVisibility(View.GONE);
        }
        dialog.findViewById(R.id.folder_dialog_cancel).setOnClickListener(view -> dialog.dismiss());
        dialog.show();
    }

    private void openQrScanner() {
        if (busy) {
            return;
        }
        if (!GameFiles.storageAccessible(this)) {
            askAllFilesAccess(false);
            return;
        }
        onLocalNetwork(() -> startActivityForResult(new Intent(this, QrScanActivity.class), CHOSE_QR));
    }

    private void openStorageTreePicker() {
        Toast.makeText(this, R.string.storage_pick_hint, Toast.LENGTH_LONG).show();
        startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE), CHOSE_STORAGE);
    }

    private void openCustomStorageFlow() {
        File defaultScfa = new File(Environment.getExternalStorageDirectory(), "SCFA");
        if (defaultScfa.getPath().equals(GameFiles.customHome(this))) {
            openStorageTreePicker();
            return;
        }
        String label = compactFolderLabel(defaultScfa.getPath());
        GameFiles.FolderState state = GameFiles.inspectFolder(defaultScfa);
        if (state == GameFiles.FolderState.MISSING_OR_EMPTY) {
            showFolderPromptDialog(
                R.string.storage_create_title,
                getString(R.string.storage_create_message),
                getString(R.string.storage_create_button),
                null,
                null,
                true,
                () -> handleChosenStorageFolder(defaultScfa, false),
                null,
                null);
        } else if (state == GameFiles.FolderState.HAS_GAME_FILES) {
            showFoundFilesDialog(defaultScfa, true, () -> handleChosenStorageFolder(defaultScfa, false));
        } else {
            showFolderPromptDialog(
                R.string.storage_nonempty_title,
                getString(R.string.storage_nonempty_message, label),
                getString(R.string.storage_use_anyway),
                null,
                null,
                true,
                () -> handleChosenStorageFolder(defaultScfa, false),
                null,
                null);
        }
    }

    private void askAllFilesAccess(boolean pickAfter) {
        new AlertDialog.Builder(this)
            .setTitle(R.string.storage_permission_title)
            .setMessage(R.string.storage_permission_message)
            .setPositiveButton(R.string.storage_open_settings, (shown, which) -> {
                pendingStoragePick = pickAfter;
                try {
                    startActivity(new Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION,
                        Uri.parse("package:" + getPackageName())));
                } catch (ActivityNotFoundException e) {
                    try {
                        startActivity(new Intent(Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION));
                    } catch (ActivityNotFoundException fallback) {
                        pendingStoragePick = false;
                        Toast.makeText(this, R.string.storage_permission_needed, Toast.LENGTH_LONG).show();
                    }
                }
            })
            .setNegativeButton(android.R.string.cancel, (shown, which) -> pendingStoragePick = false)
            .setOnCancelListener(shown -> pendingStoragePick = false)
            .show();
    }

    private static String compactFolderLabel(String path) {
        String primary = Environment.getExternalStorageDirectory().getPath();
        if (path.equals(primary)) {
            return "/sdcard";
        }
        if (path.startsWith(primary + "/")) {
            return "/sdcard/" + path.substring(primary.length() + 1);
        }
        return path;
    }

    private void refreshStorageAndStatuses() {
        TextView pathView = findViewById(R.id.storage_path);
        if (pathView == null) {
            return;
        }
        String custom = GameFiles.customHome(this);
        Button changeButton = findViewById(R.id.storage_change);
        TextView noteView = findViewById(R.id.storage_note);
        changeButton.setVisibility(View.VISIBLE);
        if (custom == null) {
            pathView.setText(R.string.storage_app_folder);
            changeButton.setText(R.string.storage_change);
            noteView.setVisibility(View.GONE);
        } else if (GameFiles.hasAllFilesAccess()) {
            pathView.setText(compactFolderLabel(custom));
            changeButton.setText(R.string.storage_change);
            noteView.setVisibility(View.GONE);
        } else {
            pathView.setText(compactFolderLabel(custom));
            noteView.setText(R.string.storage_permission_needed);
            noteView.setTextColor(getColor(R.color.bad));
            noteView.setVisibility(View.VISIBLE);
            changeButton.setText(R.string.storage_grant_access);
        }
        lastStoragePath = custom;
        lastStorageAccessible = GameFiles.hasAllFilesAccess();
        storageStateInitialized = true;
        GameFiles.finishImports(this);
        refreshFreeSpace();
        installedFafVersion = GameFiles.ready(this, GameFiles.Kind.FAF) ? FafFiles.installedVersion(this) : 0;
        if (latestFafVersion <= 0) {
            latestFafVersion = getSharedPreferences(FAF_PREFS, MODE_PRIVATE).getInt(PREF_FAF_LATEST, 0);
        }
        findViewById(R.id.again).setVisibility(ready() ? View.VISIBLE : View.INVISIBLE);
        if (!busy) {
            for (GameFiles.Kind kind : GameFiles.Kind.values()) {
                sayState(kind);
            }
        }
        update();
        maybeCheckFafUpdate();
    }

    private void maybeCheckFafUpdate() {
        if (busy || checkingFafUpdate || !GameFiles.storageAccessible(this)
            || !GameFiles.ready(this, GameFiles.Kind.FAF)) {
            return;
        }
        SharedPreferences prefs = getSharedPreferences(FAF_PREFS, MODE_PRIVATE);
        long now = System.currentTimeMillis();
        long lastCheck = prefs.getLong(PREF_FAF_CHECK_MS, 0L);
        long ttl = prefs.getBoolean(PREF_FAF_CHECK_OK, false) ? FAF_CHECK_OK_TTL_MS : FAF_CHECK_FAIL_TTL_MS;
        if (lastCheck > 0 && now >= lastCheck && now - lastCheck < ttl) {
            return;
        }
        checkingFafUpdate = true;
        String appVersion = appVersionName();
        new Thread(() -> {
            int latest = 0;
            boolean ok = false;
            try {
                latest = new FafFiles(appVersion, fafCheckCancelled).newest();
                ok = latest > 0;
            } catch (IOException | RuntimeException e) {
                Log.i("scfa", "FAF update check skipped: " + e.getMessage());
            }
            if (fafCheckCancelled.get()) {
                return;
            }
            SharedPreferences.Editor editor = getSharedPreferences(FAF_PREFS, MODE_PRIVATE).edit()
                .putLong(PREF_FAF_CHECK_MS, System.currentTimeMillis())
                .putBoolean(PREF_FAF_CHECK_OK, ok);
            if (ok) {
                editor.putInt(PREF_FAF_LATEST, latest);
            }
            editor.apply();
            int resolved = latest;
            boolean succeeded = ok;
            runOnUiThread(() -> {
                checkingFafUpdate = false;
                if (isFinishing() || isDestroyed()) {
                    return;
                }
                if (succeeded) {
                    latestFafVersion = resolved;
                    update();
                }
            });
        }, "check faf version").start();
    }

    private String appVersionName() {
        try {
            return getPackageManager().getPackageInfo(getPackageName(), 0).versionName;
        } catch (PackageManager.NameNotFoundException e) {
            throw new IllegalStateException(e);
        }
    }

    /**
     * `kind`'s row says whether its files are there, and what the last verification of them found.
     */
    private void sayState(GameFiles.Kind kind) {
        if (kind == GameFiles.Kind.FA && GameFiles.hasUnfinishedFaRepair(this)) {
            say(kind, getText(R.string.fa_repair_unfinished), R.color.bad);
            return;
        }
        boolean ready = GameFiles.ready(this, kind);
        if (kind == GameFiles.Kind.FAF) {
            installedFafVersion = ready ? FafFiles.installedVersion(this) : 0;
        }
        GameFiles.LastVerify last = ready ? GameFiles.lastVerify(this) : null;
        int issues = last != null ? last.issues(kind) : GameFiles.LastVerify.UNKNOWN;
        CharSequence text;
        int color;
        if (issues == GameFiles.LastVerify.UNKNOWN) {
            text = getText(ready ? R.string.ready : hint(kind));
            color = ready ? R.color.good : R.color.muted;
        } else {
            long verifiedAt = last.timeMs(kind);
            String stamp = verifiedAt > 0
                ? new SimpleDateFormat("dd.MM HH:mm", Locale.getDefault()).format(new Date(verifiedAt))
                : "";
            if (issues == 0) {
                text = stamp.isEmpty() ? getText(R.string.ready) : getString(R.string.verify_last_ok, stamp);
                color = R.color.good;
            } else {
                text = getString(R.string.verify_last_issues, issues, stamp);
                color = R.color.bad;
            }
        }
        if (ready && kind == GameFiles.Kind.FAF && installedFafVersion > 0) {
            text = getString(R.string.faf_version_status, installedFafVersion, text);
        }
        say(kind, text, color);
    }

    private void refreshFreeSpace() {
        TextView freeView = findViewById(R.id.storage_free);
        if (freeView == null) {
            return;
        }
        long free = GameFiles.storageAccessible(this) ? GameFiles.availableBytes(GameFiles.home(this)) : -1L;
        if (free >= 0) {
            String size = Formatter.formatShortFileSize(this, free);
            boolean low = !ready() && free < ESTIMATED_GAME_BYTES;
            freeView.setText(getString(low ? R.string.storage_free_low : R.string.storage_free, size));
            freeView.setTextColor(getColor(low ? R.color.bad : R.color.muted));
            freeView.setVisibility(View.VISIBLE);
        } else {
            freeView.setVisibility(View.GONE);
        }
    }

    private static PcShare.Pc parseEndpoint(String raw) {
        String where = raw.trim();
        int colon = where.lastIndexOf(':');
        String host = colon >= 0 ? where.substring(0, colon) : where;
        int port = colon >= 0 ? PcShare.parsePort(where.substring(colon + 1)) : PcShare.PORT;
        if (host.isEmpty() || port <= 0 || host.contains("/")) {
            return null;
        }
        return new PcShare.Pc(host, host, port);
    }

    /**
     * FAF's newest game files from FAF's servers alone, for a phone that has Forged Alliance's and no computer near.
     * When FAF's files are already installed, verifies existing `.nx2` archives by CRC32 first so corrupted or missing
     * packages are repaired in place without needing a PC or a FAF sign-in.
     */
    private void download() {
        if (busy || !GameFiles.storageAccessible(this)) {
            return;
        }
        boolean verifyExisting = GameFiles.ready(this, GameFiles.Kind.FAF);
        run(GameFiles.Kind.FAF, R.string.downloading, R.string.download_failed, progress -> {
            Set<String> broken = new HashSet<>(GameFiles.brokenFiles(this));
            if (verifyExisting) {
                broken.addAll(FafFiles.damagedArchives(GameFiles.faf(this), cancelled));
                if (cancelled.get()) {
                    return GameFiles.Result.of(GameFiles.Result.Status.CANCELLED);
                }
            }
            GameFiles.Result result = fromFaf(null, broken, progress);
            if (verifyExisting && result.status == GameFiles.Result.Status.OK) {
                GameFiles.verified(this, GameFiles.Kind.FAF);
            }
            return result;
        }, null);
    }

    /**
     * FAF's newest game files, each package from the computer's share `pc` when it has FAF's (null: none).
     */
    private GameFiles.Result fromFaf(PcShare.Offer pc, Set<String> forcePaths, GameFiles.Progress progress) {
        FafFiles faf = new FafFiles(appVersionName(), cancelled);
        try {
            int knownLatest = latestFafVersion;
            int target = pc == null && knownLatest > 0
                && FafFiles.isUpdateAvailable(installedFafVersion, knownLatest)
                ? knownLatest : faf.newest();
            GameFiles.Result result = faf.download(this, target, pc, forcePaths, progress);
            if (result.status == GameFiles.Result.Status.OK && target > 0) {
                getSharedPreferences(FAF_PREFS, MODE_PRIVATE).edit()
                    .putInt(PREF_FAF_LATEST, Math.max(target, latestFafVersion))
                    .putLong(PREF_FAF_CHECK_MS, System.currentTimeMillis())
                    .putBoolean(PREF_FAF_CHECK_OK, true)
                    .apply();
                if (target > latestFafVersion) {
                    latestFafVersion = target;
                }
            }
            return result;
        } catch (PcShare.Cancelled e) {
            return GameFiles.Result.of(GameFiles.Result.Status.CANCELLED);
        } catch (IOException e) {
            return GameFiles.Result.failed(String.valueOf(e.getMessage()));
        }
    }

    /**
     * Forged Alliance's files with the player's own Steam account, then FAF's from FAF: no computer is needed.
     */
    private void signInToSteam() {
        if (busy || !GameFiles.storageAccessible(this)) {
            return;
        }
        if (signedInSteam != null) {
            boolean verifyOnly = GameFiles.ready(this, GameFiles.Kind.FA) || GameFiles.hasUnfinishedFaRepair(this);
            startSignedInSteamDownload(verifyOnly);
            return;
        }
        startActivity(new Intent(this, SteamSignInActivity.class));
    }

    private void startSignedInSteamDownload(boolean verifyOnly) {
        SteamDownload session = signedInSteam;
        if (session == null || busy) {
            return;
        }
        verifyingActive = verifyOnly;
        downloadFromSteam(session, verifyOnly);
    }

    private boolean isSteamInUse() {
        synchronized (steamLock) {
            return steamInUse;
        }
    }

    private void closeSteamSignIn() {
        detachSteamSignIn(true);
    }

    private void detachSteamSignIn(boolean clearPending) {
        SteamDownload toClose = null;
        synchronized (steamLock) {
            if (signedInSteam != null) {
                if (steamInUse) {
                    closeSteamWhenDone = true;
                } else {
                    toClose = signedInSteam;
                }
                signedInSteam = null;
                signedInAccount = "";
            }
        }
        if (toClose != null) {
            toClose.close();
        }
        if (clearPending) {
            SteamDownload.clearPending();
        }
    }

    private void downloadFromSteam(SteamDownload session, boolean verifyOnly) {
        int runId = session.beginRun();
        synchronized (steamLock) {
            steamInUse = true;
            closeSteamWhenDone = false;
        }
        steam = session;
        steamRunId = runId;
        boolean faf = !verifyOnly && wanted(GameFiles.Kind.FAF);
        String language = AppLanguage.current(this).steamName;
        AtomicBoolean meteredAgreed = new AtomicBoolean(false);
        GameFiles.Progress checking = throttledProgress(progress(GameFiles.Kind.FA), status(GameFiles.Kind.FA),
            R.string.verifying);
        GameFiles.SteamSize sizeCheck = (bytes, paid) -> {
            if (!paid || meteredAgreed.get()) {
                return true;
            }
            boolean ok = agreedToSize(bytes, true, verifyOnly);
            if (ok) {
                meteredAgreed.set(true);
            }
            return ok;
        };
        run(GameFiles.Kind.FA, verifyOnly ? R.string.verifying : R.string.downloading, WHOLE_REASON, progress -> {
            try {
                return verifyOnly
                    ? GameFiles.verifyFromSteam(this, session, language, this::metered, sizeCheck, checking,
                        progress, cancelled)
                    : GameFiles.fromSteam(this, session, language, this::metered, sizeCheck, checking,
                        progress, cancelled);
            } finally {
                boolean shouldClose;
                synchronized (steamLock) {
                    steamInUse = false;
                    shouldClose = closeSteamWhenDone;
                    closeSteamWhenDone = false;
                }
                if (shouldClose) {
                    session.close();
                }
            }
        }, faf ? this::download : null);
    }

    /**
     * Whether the network in use may cost by the amount, as mobile data does. Android says so of no network too.
     */
    private boolean metered() {
        ConnectivityManager networks = getSystemService(ConnectivityManager.class);
        return networks.getActiveNetwork() != null && networks.isActiveNetworkMetered();
    }

    private boolean agreedToSize(long bytes, boolean metered, boolean verifyOnly) {
        String size = Formatter.formatShortFileSize(this, bytes);
        int message = verifyOnly ? R.string.steam_verify_metered
            : (metered ? R.string.steam_size_metered : R.string.steam_size);
        int yes = verifyOnly ? R.string.verify_start_button : R.string.steam_start;
        return agreed(R.string.steam_title, getString(message, size), yes);
    }

    /**
     * Ends what the download from Steam waits for, on a thread of its own: closing the connection takes a moment.
     */
    private void stopSteam() {
        SteamDownload active = steam;
        int runId = steamRunId;
        if (active != null) {
            new Thread(() -> active.stop(runId), "stop steam").start();
        }
    }

    /**
     * Asks which computer to take the files from: the ones that share on this network, as they announce themselves,
     * or an address entered by hand; and the PIN the computer's screen shows. With a transfer that didn't end, its
     * computer is filled in: one tap goes on with it.
     */
    private void askComputer() {
        askComputer(false);
    }

    private void askComputer(boolean forVerify) {
        if (busy || !GameFiles.storageAccessible(this)) {
            return;
        }
        onLocalNetwork(() -> showComputers(forVerify));
    }

    private void showComputers(boolean forVerify) {
        Dialog dialog = new Dialog(this, R.style.Setup_Dialog);
        dialog.setContentView(R.layout.dialog_computer);
        applyDialogLook(dialog);
        Window window = dialog.getWindow();
        if (window != null) {
            int width = Math.min(getResources().getDisplayMetrics().widthPixels - dp(24), dp(740));
            window.setLayout(width, ViewGroup.LayoutParams.WRAP_CONTENT);
        }

        TextView title = dialog.findViewById(R.id.share_title);
        if (title != null) {
            title.setText(forVerify ? R.string.verify_pc_title : R.string.share_title);
        }

        TextView destination = dialog.findViewById(R.id.share_destination);
        String custom = GameFiles.customHome(this);
        destination.setText(getString(R.string.share_destination,
            custom != null ? custom : getString(R.string.storage_app_folder)));

        TextView looking = dialog.findViewById(R.id.share_looking);
        LinearLayout found = dialog.findViewById(R.id.share_found);
        View selectedBar = dialog.findViewById(R.id.share_selected_bar);
        TextView selectedName = dialog.findViewById(R.id.share_selected_name);
        View editIp = dialog.findViewById(R.id.share_edit_ip);
        View addressGroup = dialog.findViewById(R.id.share_address_group);
        EditText address = dialog.findViewById(R.id.share_address);
        EditText pin = dialog.findViewById(R.id.share_pin);
        TextView problem = dialog.findViewById(R.id.share_problem);
        Button cancel = dialog.findViewById(R.id.share_cancel);
        Button scanQr = dialog.findViewById(R.id.share_scan_qr);
        scanQr.setVisibility(hasCamera ? View.VISIBLE : View.GONE);
        scanQr.setOnClickListener(view -> {
            qrForVerify = forVerify;
            dialog.dismiss();
            openQrScanner();
        });
        Button takeMods = dialog.findViewById(R.id.share_take_mods);
        Button takeFiles = dialog.findViewById(R.id.share_take);
        takeFiles.setText(forVerify ? R.string.verify_start_button : R.string.share_take);

        PcShare.Unfinished unfinished = PcShare.Unfinished.get(this);
        if (unfinished != null) {
            address.setText(unfinished.host + ":" + unfinished.port);
            pin.setText(unfinished.pin);
        }
        boolean[] manualAddress = {unfinished != null};
        boolean[] manualMode = {unfinished != null};
        boolean[] settingAddress = {false};
        String[] autoFilled = {null};
        String[] selectedPcLabel = {null};
        Runnable syncAddressVisibility = () -> {
            if (!manualMode[0] && selectedPcLabel[0] != null) {
                selectedName.setText(getString(R.string.share_selected_pc, selectedPcLabel[0]));
                selectedBar.setVisibility(View.VISIBLE);
                addressGroup.setVisibility(View.GONE);
            } else {
                selectedBar.setVisibility(View.GONE);
                addressGroup.setVisibility(View.VISIBLE);
            }
        };
        Runnable updateTakeButtons = () -> {
            boolean valid = parseEndpoint(address.getText().toString()) != null && pin.getText().length() == 6;
            takeFiles.setEnabled(valid);
            takeMods.setEnabled(valid);
        };
        editIp.setOnClickListener(view -> {
            manualMode[0] = true;
            manualAddress[0] = true;
            syncAddressVisibility.run();
            address.requestFocus();
            address.setSelection(address.getText().length());
        });
        address.addTextChangedListener(new TextWatcher() {
            @Override
            public void beforeTextChanged(CharSequence s, int start, int count, int after) {}

            @Override
            public void onTextChanged(CharSequence s, int start, int before, int count) {}

            @Override
            public void afterTextChanged(Editable s) {
                if (!settingAddress[0]) {
                    manualAddress[0] = true;
                    highlightSelected(found, s.toString().trim());
                }
                problem.setVisibility(View.GONE);
                updateTakeButtons.run();
            }
        });
        pin.addTextChangedListener(new TextWatcher() {
            @Override
            public void beforeTextChanged(CharSequence s, int start, int count, int after) {}

            @Override
            public void onTextChanged(CharSequence s, int start, int before, int count) {}

            @Override
            public void afterTextChanged(Editable s) {
                problem.setVisibility(View.GONE);
                updateTakeButtons.run();
            }
        });

        if (!forVerify && ready()) {
            takeMods.setVisibility(View.VISIBLE);
        }
        PcShare.Finder finder = new PcShare.Finder(this, pcs -> runOnUiThread(() -> {
            if (!pcs.isEmpty()) {
                lastFoundPcs = pcs;
            }
            if (!dialog.isShowing() || isFinishing() || isDestroyed()) {
                return;
            }
            list(found, looking, pcs, address, pin, problem, manualAddress, manualMode, settingAddress, autoFilled,
                selectedPcLabel, syncAddressVisibility, updateTakeButtons);
        }));
        dialog.setOnDismissListener(shown -> finder.close());
        cancel.setOnClickListener(view -> {
            if (!forVerify) {
                PcShare.Unfinished.forget(this);
            }
            dialog.dismiss();
        });
        View.OnClickListener take = view -> {
            PcShare.Pc target = parseEndpoint(address.getText().toString());
            String code = pin.getText().toString();
            if (target == null) {
                problem.setText(R.string.share_bad_address);
                problem.setVisibility(View.VISIBLE);
            } else if (code.length() != 6) {
                problem.setText(R.string.share_bad_pin);
                problem.setVisibility(View.VISIBLE);
            } else {
                dialog.dismiss();
                if (forVerify) {
                    verifyWithPc(target.host, target.port, code);
                } else if (view == takeMods) {
                    receiveMods(target.host, target.port, code);
                } else {
                    // A stopped transfer goes on as it began: a link's without the mods it left there.
                    receive(target.host, target.port, code,
                        PcShare.Unfinished.withMods(unfinished, target.host, code, true));
                }
            }
        };
        takeFiles.setOnClickListener(take);
        takeMods.setOnClickListener(take);
        pin.setOnEditorActionListener((view, actionId, event) -> {
            if (actionId == EditorInfo.IME_ACTION_DONE) {
                take.onClick(takeFiles);
                return true;
            }
            return false;
        });
        syncAddressVisibility.run();
        updateTakeButtons.run();
        dialog.show();
    }

    /**
     * The computers found, a selectable row each that fills in its address and focuses the PIN input.
     */
    private void list(LinearLayout found, TextView looking, List<PcShare.Pc> pcs, EditText address, EditText pin,
                      TextView problem, boolean[] manualAddress, boolean[] manualMode, boolean[] settingAddress,
                      String[] autoFilled, String[] selectedPcLabel, Runnable syncAddressVisibility,
                      Runnable updateTakeButtons) {
        looking.setText(pcs.isEmpty() ? R.string.share_searching : R.string.share_tap_pc);
        String current = address.getText().toString().trim();
        PcShare.Pc only = pcs.size() == 1 ? pcs.get(0) : null;
        String endpoint = only != null ? only.host + ":" + only.port : "";
        // An address with a PIN entered for it stays, also when its computer goes and another is the only one left.
        if (only != null && !manualAddress[0] && (current.isEmpty() || current.equals(endpoint)
            || (current.equals(autoFilled[0]) && pin.getText().length() == 0))) {
            autoFilled[0] = endpoint;
            selectedPcLabel[0] = only.name;
            manualMode[0] = false;
            if (!current.equals(endpoint)) {
                settingAddress[0] = true;
                address.setText(endpoint);
                settingAddress[0] = false;
                current = endpoint;
                pin.requestFocus();
            }
            syncAddressVisibility.run();
            updateTakeButtons.run();
        } else if (selectedPcLabel[0] == null && !current.isEmpty()) {
            for (PcShare.Pc pc : pcs) {
                if (matchesEndpoint(pc, current)) {
                    selectedPcLabel[0] = pc.name;
                    manualMode[0] = false;
                    syncAddressVisibility.run();
                    break;
                }
            }
        }
        found.removeAllViews();
        for (int i = 0; i < pcs.size(); i++) {
            PcShare.Pc pc = pcs.get(i);
            String where = pc.host + ":" + pc.port;
            LinearLayout row = new LinearLayout(this);
            row.setOrientation(LinearLayout.VERTICAL);
            if (metalLook) {
                row.setBackground(MetalFrameDrawable.pcItem(this));
            } else {
                row.setBackgroundResource(R.drawable.pc_item);
            }
            row.setPadding(dp(12), dp(8), dp(12), dp(8));
            row.setClickable(true);
            row.setFocusable(true);
            row.setTag(pc);
            row.setSelected(matchesEndpoint(pc, current));

            LinearLayout.LayoutParams params = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            if (i + 1 < pcs.size()) {
                params.bottomMargin = dp(6);
            }
            row.setLayoutParams(params);

            TextView name = new TextView(this);
            name.setText(pc.name);
            name.setTextColor(getColor(R.color.text));
            name.setTextSize(13);
            name.setTypeface(Typeface.create("sans-serif-medium", Typeface.NORMAL));
            row.addView(name);

            TextView host = new TextView(this);
            host.setText(where);
            host.setTextColor(getColor(R.color.muted));
            host.setTextSize(11);
            host.setPadding(0, dp(2), 0, 0);
            row.addView(host);

            row.setOnClickListener(view -> {
                settingAddress[0] = true;
                address.setText(where);
                settingAddress[0] = false;
                manualAddress[0] = true;
                manualMode[0] = false;
                selectedPcLabel[0] = pc.name;
                syncAddressVisibility.run();
                highlightSelected(found, where);
                problem.setVisibility(View.GONE);
                updateTakeButtons.run();
                pin.requestFocus();
                pin.setSelection(pin.getText().length());
                pin.post(() -> {
                    InputMethodManager imm = getSystemService(InputMethodManager.class);
                    if (imm != null) {
                        imm.showSoftInput(pin, InputMethodManager.SHOW_IMPLICIT);
                    }
                });
            });
            found.addView(row);
        }
    }

    private static boolean matchesEndpoint(PcShare.Pc pc, String current) {
        String endpoint = pc.host + ":" + pc.port;
        return current.equals(endpoint) || (pc.port == PcShare.PORT && current.equals(pc.host));
    }

    private static void highlightSelected(LinearLayout found, String current) {
        for (int i = 0; i < found.getChildCount(); i++) {
            View child = found.getChildAt(i);
            Object tag = child.getTag();
            child.setSelected(tag instanceof PcShare.Pc && matchesEndpoint((PcShare.Pc) tag, current));
        }
    }

    /**
     * A link from a computer's share (scfare://share: its QR code's address leads here): takes the game files that
     * aren't on the phone yet at once, and only from an address on a local network. With all of them there it does
     * nothing, and with mods there it leaves the computer's out, so a link can't replace what the phone has: that takes
     * From computer on this page (receive). Opened again after its transfer stopped, it goes on as that began: the mods
     * there may be the ones it brought.
     */
    private void offerLink(Intent intent) {
        Uri link = intent != null && Intent.ACTION_VIEW.equals(intent.getAction()) ? intent.getData() : null;
        PcShare.Pc pc = PcShare.fromLink(link);
        if (pc == null || busy) {
            return;
        }
        setIntent(new Intent()); // once: not again when the page is made anew
        if (!GameFiles.storageAccessible(this)) {
            tell(getString(R.string.storage_permission_needed));
            return;
        }
        if (!PcShare.isLocal(pc.host)) {
            new AlertDialog.Builder(this)
                .setTitle(R.string.share_title)
                .setMessage(getString(R.string.share_not_local, pc.host))
                .setPositiveButton(android.R.string.ok, null)
                .show();
            return;
        }
        if (ready()) {
            Toast.makeText(this, R.string.share_have_all, Toast.LENGTH_LONG).show();
            return;
        }
        String given = link.getQueryParameter("pin");
        String pin = given != null ? given : "";
        onLocalNetwork(() -> receive(pc.host, pc.port, pin, PcShare.Unfinished.withMods(PcShare.Unfinished.get(this),
            pc.host, pin, !PhoneMods.any(GameFiles.home(this)))));
    }

    /**
     * Both kinds of game files from a computer's share, Forged Alliance's, then FAF's (FafFiles takes each package from
     * the computer that has FAF's newest): the kind that isn't on the phone yet, or both again when both are. The UI
     * mods come first: they are small, so they are in even when the transfer breaks off later. What can't be had of them
     * is said and holds up nothing else, unless the computer is gone. Without `withMods` they stay there, which is said.
     * The files the last verification found damaged come again too, also when their repair broke off.
     */
    private void receive(String host, int port, String pin, boolean withMods) {
        receive(host, port, pin, withMods, wanted(GameFiles.Kind.FA), wanted(GameFiles.Kind.FAF), null);
    }

    /**
     * Whether a transfer brings `kind`: it lacks files, or no kind does, so the player asks for both again.
     */
    private boolean wanted(GameFiles.Kind kind) {
        return ready() || !GameFiles.ready(this, kind) || hasIssues(kind);
    }

    /**
     * Whether files of `kind` that the last verification or import found missing or damaged are still to come.
     */
    private boolean hasIssues(GameFiles.Kind kind) {
        GameFiles.LastVerify last = GameFiles.lastVerify(this);
        return last != null && last.issues(kind) > 0;
    }

    /**
     * `verified`: the verification's session, for the repair it leads to; null asks the computer.
     */
    private void receive(String host, int port, String pin, boolean withMods, boolean fa, boolean faf,
                         PcShare.Offer verified) {
        if (busy) {
            return;
        }
        pcTransferActive = true;
        Set<String> broken = GameFiles.brokenFiles(this);
        AtomicReference<PcShare.Offer> offer = new AtomicReference<>();
        Job fafJob = progress -> fromFaf(offer.get(), broken, progress);
        Job first = progress -> {
            if (verified != null) {
                offer.set(verified);
                activeOffer = verified;
                GameFiles.forgetParts(GameFiles.home(this), broken);
            } else {
                GameFiles.Result asked = ask(host, port, pin, offer);
                if (asked != null) {
                    return asked;
                }
            }
            PcShare.Unfinished.keep(this, offer.get().host(), offer.get().port(), pin, withMods);
            long modsBytes = 0;
            int modsFiles = 0;
            if (withMods) {
                for (PcShare.Shared modFile : offer.get().mods()) {
                    modsBytes += Math.max(0L, modFile.size);
                    modsFiles++;
                }
            }
            GameFiles.ReceivePlan faPlan = fa ? GameFiles.planReceive(this, offer.get(), broken) : null;
            long faBytes = faPlan != null ? faPlan.totalBytes() : (fa ? -1L : 0L);
            int faFiles = faPlan != null ? faPlan.fileCount() : 0;
            long faLeft = faPlan == null ? 0L : GameFiles.toFetch(GameFiles.part(GameFiles.fa(this)),
                offer.get().name, faPlan.neededFiles);
            offer.get().setPlanned(modsBytes + faLeft, modsFiles + Math.max(0, faFiles));
            if (fa) {
                if (faBytes == 0) {
                    runOnUiThread(() -> say(GameFiles.Kind.FA, getString(R.string.plan_summary_up_to_date),
                        R.color.good));
                } else if (faBytes > 0 && faFiles > 0) {
                    int filesCount = faFiles;
                    String sizeText = Formatter.formatShortFileSize(this, faBytes);
                    runOnUiThread(() -> say(GameFiles.Kind.FA,
                        getString(R.string.plan_summary_download, filesCount, sizeText), R.color.muted));
                }
            }
            if (!withMods) {
                if (verified == null && offer.get().hasMods()) {
                    runOnUiThread(() -> tell(getString(R.string.share_mods_stay)));
                }
            } else if (!offer.get().mods().isEmpty()) {
                GameFiles.Result mods = GameFiles.receiveMods(this, offer.get(), (bytes, total) -> {}, cancelled);
                if (mods.status == GameFiles.Result.Status.CANCELLED || mods.status == GameFiles.Result.Status.GONE) {
                    return mods;
                }
                runOnUiThread(() -> sayLeftOut(mods));
            }
            if (!fa) {
                return fafJob.run(progress);
            }
            GameFiles.Result files = GameFiles.receive(this, offer.get(), faPlan, broken, progress, cancelled);
            if (files.status == GameFiles.Result.Status.OK && !files.reason.isEmpty()) {
                runOnUiThread(() -> tell(getString(R.string.share_files_left_out, files.reason)));
            }
            return files;
        };
        if (fa) {
            run(GameFiles.Kind.FA, R.string.receiving, R.string.receive_failed, first,
                faf ? () -> run(GameFiles.Kind.FAF, R.string.downloading, R.string.download_failed, fafJob, null)
                    : null);
        } else {
            run(GameFiles.Kind.FAF, R.string.downloading, R.string.download_failed, first, null);
        }
    }

    /**
     * The UI mods alone from a computer's share, for a phone that has the game files.
     */
    private void receiveMods(String host, int port, String pin) {
        if (busy) {
            return;
        }
        pcTransferActive = true;
        AtomicReference<GameFiles.Result> mods = new AtomicReference<>();
        run(GameFiles.Kind.FA, R.string.receiving, R.string.receive_failed, progress -> {
            AtomicReference<PcShare.Offer> offer = new AtomicReference<>();
            GameFiles.Result asked = ask(host, port, pin, offer);
            if (asked != null) {
                return asked;
            }
            if (offer.get().mods().isEmpty()) {
                return GameFiles.Result.failed(getString(R.string.share_no_mods));
            }
            if (!offer.get().hasMods()) {
                return GameFiles.Result.failed(getString(R.string.share_no_mod_on));
            }
            long modsBytes = 0;
            int modsFiles = 0;
            for (PcShare.Shared modFile : offer.get().mods()) {
                modsBytes += Math.max(0L, modFile.size);
                modsFiles++;
            }
            offer.get().setPlanned(modsBytes, modsFiles);
            if (modsBytes > 0 && modsFiles > 0) {
                int modsCount = modsFiles;
                String sizeText = Formatter.formatShortFileSize(this, modsBytes);
                runOnUiThread(() -> say(GameFiles.Kind.FA,
                    getString(R.string.plan_summary_download, modsCount, sizeText), R.color.muted));
            }
            mods.set(GameFiles.receiveMods(this, offer.get(), progress, cancelled));
            return mods.get();
        }, () -> {
            if (mods.get().reason.isEmpty()) {
                Toast.makeText(this, R.string.share_mods_in, Toast.LENGTH_LONG).show();
            } else {
                sayLeftOut(mods.get());
            }
        });
    }

    /**
     * Names the UI mods that `mods` (receiveMods) left out, if any, or says why none came.
     */
    private void sayLeftOut(GameFiles.Result mods) {
        if (!mods.reason.isEmpty()) {
            boolean some = mods.status == GameFiles.Result.Status.OK;
            tell(getString(some ? R.string.share_mods_left_out : R.string.share_mods_failed, mods.reason));
        }
    }

    /**
     * Says `message` until the player has read it, while the page shows.
     */
    private void tell(String message) {
        if (!isFinishing() && !isDestroyed()) {
            new AlertDialog.Builder(this).setMessage(message).setPositiveButton(android.R.string.ok, null).show();
        }
    }

    /**
     * What the computer gives for `pin` into `offer`; how it failed, or null when it didn't. When it doesn't answer (the
     * QR code can name an address of its VPN), another one that shares gets the PIN only once the player agreed: anyone
     * on the network can announce a computer, take any PIN and give files of their own.
     */
    private GameFiles.Result ask(String host, int port, String pin, AtomicReference<PcShare.Offer> offer) {
        try {
            PcShare.Offer prepared = PcShare.prepare(host, port, pin);
            offer.set(prepared);
            activeOffer = prepared;
            return null;
        } catch (PcShare.WrongPin e) {
            PcShare.Unfinished.forget(this);
            return GameFiles.Result.failed(getString(R.string.wrong_pin));
        } catch (PcShare.TooManyPins e) {
            PcShare.Unfinished.forget(this);
            return GameFiles.Result.failed(getString(R.string.too_many_pins));
        } catch (ConnectException | NoRouteToHostException | SocketTimeoutException e) {
            if (cancelled.get()) {
                return GameFiles.Result.of(GameFiles.Result.Status.CANCELLED);
            }
            if (PcShare.isLocal(host)) {
                List<PcShare.Pc> others = PcShare.others(lastFoundPcs, host, port, PcShare::isLocal);
                if (others.isEmpty()) {
                    List<PcShare.Pc> found = PcShare.discoverOnce(this, 2_500L, cancelled);
                    if (!found.isEmpty()) {
                        lastFoundPcs = found;
                    }
                    others = PcShare.others(found, host, port, PcShare::isLocal);
                }
                for (PcShare.Pc other : others) {
                    if (agreed(host + ":" + port, other)) {
                        return ask(other.host, other.port, pin, offer);
                    }
                }
            }
            if (cancelled.get()) {
                return GameFiles.Result.of(GameFiles.Result.Status.CANCELLED);
            }
            return GameFiles.Result.failed(getString(R.string.no_answer, host + ":" + port));
        } catch (IOException e) {
            if (cancelled.get()) {
                return GameFiles.Result.of(GameFiles.Result.Status.CANCELLED);
            }
            return GameFiles.Result.failed(String.valueOf(e.getMessage()));
        }
    }

    /**
     * Asks the player, on a job's thread, whether to take `other` for the computer at `missing`, and waits for it.
     */
    private boolean agreed(String missing, PcShare.Pc other) {
        return agreed(R.string.share_title,
            getString(R.string.share_other_pc, missing, other.name, other.host + ":" + other.port),
            R.string.share_use_other);
    }

    /**
     * Asks the player, on a job's thread, and waits for the answer: true for the button `yes`.
     */
    private boolean agreed(int title, String message, int yes) {
        CompletableFuture<Boolean> answer = new CompletableFuture<>();
        runOnUiThread(() -> {
            if (cancelled.get() || isFinishing() || isDestroyed()) {
                answer.complete(false);
                return;
            }
            question = new AlertDialog.Builder(this)
                .setTitle(title)
                .setMessage(message)
                .setPositiveButton(yes, (shown, which) -> answer.complete(true))
                .setNegativeButton(android.R.string.cancel, null)
                .setOnDismissListener(shown -> {
                    question = null;
                    answer.complete(false); // unless a button did already
                })
                .show();
        });
        return answer.join() && !cancelled.get();
    }

    private int dp(int units) {
        return Math.round(units * getResources().getDisplayMetrics().density);
    }

    /**
     * run's `failed` for a job whose reasons are whole sentences.
     */
    private static final int WHOLE_REASON = 0;

    private interface Job {
        GameFiles.Result run(GameFiles.Progress progress);
    }

    /**
     * Runs `job` on a thread of its own, its progress in `kind`'s row; `failed` says why it failed, `then` (or null)
     * runs once it went well.
     */
    private void run(GameFiles.Kind kind, int working, int failed, Job job, Runnable then) {
        ProgressBar bar = progress(kind);
        TextView status = status(kind);
        busy = true;
        cancelled.set(false);
        Button cancelBtn = findViewById(R.id.cancel_transfer);
        cancelBtn.setEnabled(true);
        cancelBtn.setText(R.string.cancel_transfer);
        // Not while the player is in Steam's app: Android shows no question over that, nor another one after it.
        if (!askedNotifications && !KeepRunning.inBackground()
            && checkSelfPermission(android.Manifest.permission.POST_NOTIFICATIONS)
                != PackageManager.PERMISSION_GRANTED) {
            askedNotifications = true;
            requestPermissions(new String[] {android.Manifest.permission.POST_NOTIFICATIONS}, REQ_NOTIFICATIONS);
        }
        bar.setIndeterminate(true); // until the job knows how much there is
        bar.setVisibility(ProgressBar.VISIBLE);
        String initialLabel = working != R.string.downloading ? getString(working, 0)
            : getString(kind == GameFiles.Kind.FAF ? R.string.checking_faf : R.string.steam_planning);
        say(kind, initialLabel, R.color.muted);
        KeepRunning.progress(this, initialLabel, -1);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        KeepRunning.need(this, KeepRunning.Need.WORK);
        update();

        new Thread(() -> {
            GameFiles.Progress progress = throttledProgress(bar, status, working);
            GameFiles.Result result;
            synchronized (GameFiles.IMPORT) {
                result = job.run(progress);
            }
            runOnUiThread(() -> done(kind, failed, result, then));
        }, "setup " + kind).start();
    }

    private GameFiles.Progress throttledProgress(ProgressBar bar, TextView status, int working) {
        long[] shown = {0};
        TransferStats stats = new TransferStats();
        return new GameFiles.Progress() {
            @Override
            public void copied(long bytes, long total) {
                copied(bytes, total, -1, -1);
            }

            @Override
            public void copied(long bytes, long total, int filesDone, int filesTotal) {
                long now = SystemClock.uptimeMillis();
                stats.record(now, bytes);
                boolean finishedFiles = filesTotal > 0 && filesDone >= filesTotal;
                boolean finishedBytes = total > 0 && bytes == total;
                if (now - shown[0] < 250 && !finishedBytes && !finishedFiles) {
                    return;
                }
                shown[0] = now;
                int permille = total > 0 ? (int) Math.min(1000, bytes * 1000 / total) : -1;
                double bps = stats.bytesPerSecond(now);
                long eta = stats.etaSeconds(now, bytes, total);
                String base = getString(working, permille >= 0 ? permille / 10 : 0);
                String details = TransferStats.formatProgress(bytes, total, bps, eta);
                String label = details.isEmpty() ? base : base + " \u00B7 " + details;
                runOnUiThread(() -> {
                    if (isFinishing() || isDestroyed() || !busy) {
                        return;
                    }
                    if (permille >= 0) {
                        bar.setIndeterminate(false);
                        bar.setProgress(permille);
                    }
                    status.setText(label);
                    KeepRunning.progress(SetupActivity.this, label, permille);
                });
            }
        };
    }

    private void done(GameFiles.Kind kind, int failed, GameFiles.Result result, Runnable then) {
        if (isFinishing() || isDestroyed()) {
            return; // stopped with the page (stopImport), and no other import after this one either
        }
        busy = false;
        SteamDownload finishedSteam = steam;
        steam = null;
        verifyingActive = false;
        if (finishedSteam != null && finishedSteam == signedInSteam && finishedSteam.sessionInvalid()) {
            closeSteamSignIn();
        }
        progress(kind).setVisibility(ProgressBar.GONE);
        switch (result.status) {
            case OK, CANCELLED -> sayState(kind);
            case NOT_GAME_FOLDER -> say(kind, getText(R.string.not_fa), R.color.bad);
            case ENCRYPTED -> say(kind, getText(R.string.encrypted), R.color.bad);
            case NO_ROOM -> say(kind, getString(R.string.no_room, Formatter.formatShortFileSize(this, result.bytes)),
                R.color.bad);
            case FAILED, GONE -> say(kind, failed == WHOLE_REASON ? result.reason : getString(failed, result.reason),
                R.color.bad);
        }
        findViewById(R.id.again).setVisibility(ready() ? View.VISIBLE : View.INVISIBLE);
        if (result.status == GameFiles.Result.Status.OK && then != null) {
            then.run();
        }
        update();
        if (!busy) {
            boolean fromPc = pcTransferActive;
            pcTransferActive = false;
            PcShare.Offer ended = activeOffer;
            activeOffer = null;
            if (ended != null) {
                if (result.status == GameFiles.Result.Status.OK) {
                    PcShare.notifyEndAsync(ended, true);
                } else if (result.status == GameFiles.Result.Status.CANCELLED) {
                    PcShare.notifyEndAsync(ended, false);
                }
            }
            refreshFreeSpace();
            getWindow().clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
            KeepRunning.need(this, KeepRunning.Need.NOTHING);
            // A folder, an archive or FAF's download alone leaves the computer's part to go on with.
            if (result.status == GameFiles.Result.Status.OK && ready() && (fromPc || !hasIssues(GameFiles.Kind.FA))) {
                PcShare.Unfinished.forget(this);
            }
            if (KeepRunning.inBackground() && result.status != GameFiles.Result.Status.CANCELLED) {
                if (result.status == GameFiles.Result.Status.OK) {
                    boolean allReady = ready();
                    KeepRunning.notifyTransferFinished(this, getString(R.string.transfer_done_title),
                        getString(allReady ? R.string.transfer_done_ready : R.string.transfer_done_part), allReady);
                } else {
                    KeepRunning.notifyTransferFinished(this, getString(R.string.transfer_failed_title),
                        status(kind).getText().toString(), false);
                }
            }
        }
    }

    /**
     * `kind`'s row says `text`, in the launcher's colour for how it stands (ready, a problem, or neither).
     */
    private void say(GameFiles.Kind kind, CharSequence text, int color) {
        TextView status = status(kind);
        status.setText(text);
        status.setTextColor(getColor(color));
        View dot = findViewById(kind == GameFiles.Kind.FA ? R.id.fa_dot : R.id.faf_dot);
        if (dot != null) {
            int dotColor = color == R.color.muted ? R.color.subtle : color;
            dot.setBackgroundTintList(ColorStateList.valueOf(getColor(dotColor)));
        }
    }

    @Override
    public void onConfigurationChanged(Configuration newConfig) {
        super.onConfigurationChanged(newConfig);
        String locales = newConfig.getLocales().toLanguageTags();
        if (!busy && !Objects.equals(appliedLocales, locales)) {
            recreatingForLocale = true;
            recreate();
        }
    }

    @Override
    protected void onSaveInstanceState(Bundle outState) {
        super.onSaveInstanceState(outState);
        outState.putBoolean(STATE_PENDING_STORAGE_PICK, pendingStoragePick);
        outState.putBoolean(STATE_PENDING_STEAM_VERIFY, pendingSteamVerify);
        outState.putBoolean(STATE_QR_FOR_VERIFY, qrForVerify);
        outState.putBoolean(STATE_STAY_ON_PAGE, stayOnPage);
    }

    private void resetStorageToAppFolder() {
        changeHome(null);
    }

    private void applyCustomStorage(File folder) {
        changeHome(folder.getPath());
    }

    /**
     * `path` null: the app's own folder.
     */
    private void changeHome(String path) {
        File old = GameFiles.home(this);
        GameFiles.setCustomHome(this, path);
        Context app = getApplicationContext();
        new Thread(() -> GameFiles.leaveHome(app, old), "leave home").start();
        GameFiles.clearLastVerify(this);
        PcShare.Unfinished.forget(this);
        refreshStorageAndStatuses();
    }

    @Override
    protected void onResume() {
        super.onResume();
        KeepRunning.entered(this);
        SteamDownload.Pending taken = SteamDownload.takePending();
        if (taken != null) {
            closeSteamSignIn();
            signedInSteam = taken.download();
            signedInAccount = taken.account();
            refreshStorageAndStatuses();
            if (pendingSteamVerify) {
                pendingSteamVerify = false;
                if (GameFiles.ready(this, GameFiles.Kind.FA) || GameFiles.hasUnfinishedFaRepair(this)) {
                    signInToSteam();
                }
            }
        } else if (!busy && !recreatingForLocale && SteamSignInActivity.hasActiveSignIn()) {
            startActivity(new Intent(this, SteamSignInActivity.class));
            return;
        } else {
            pendingSteamVerify = false;
        }
        if (pendingStoragePick) {
            pendingStoragePick = false;
            if (GameFiles.hasAllFilesAccess()) {
                openCustomStorageFlow();
            }
        }
        if (!busy && findViewById(R.id.storage_path) != null
            && (!storageStateInitialized
                || !Objects.equals(lastStoragePath, GameFiles.customHome(this))
                || lastStorageAccessible != GameFiles.hasAllFilesAccess())) {
            refreshStorageAndStatuses();
        }
    }

    @Override
    protected void onPause() {
        super.onPause();
        KeepRunning.left(this);
        if (isFinishing()) {
            stopImport(); // before another page looks which files are there: onDestroy may lag
        }
    }

    @Override
    protected void onDestroy() {
        fafCheckCancelled.set(true);
        boolean keepSignIn = !isFinishing() || recreatingForLocale || isChangingConfigurations();
        if (keepSignIn && !isSteamInUse()) {
            // Keep the live Steam sign-in across locale/config changes and non-finishing evictions ("Don't keep
            // activities"): onResume() reclaims it, and any running SteamSignInActivity stays untouched.
            if (signedInSteam != null) {
                SteamDownload.setPending(signedInSteam, signedInAccount);
                signedInSteam = null;
                signedInAccount = "";
            }
            stopImport();
        } else {
            stopImport();
            if (isFinishing()) {
                closeSteamSignIn();
                SteamSignInActivity.cancelActiveSignIn();
            } else {
                detachSteamSignIn(false);
            }
        }
        pages--;
        super.onDestroy();
    }

    private void verifyWithPc(String host, int port, String pin) {
        if (busy || !GameFiles.storageAccessible(this)) {
            return;
        }
        ProgressBar bar = progress(GameFiles.Kind.FA);
        TextView status = status(GameFiles.Kind.FA);
        try {
            busy = true;
            verifyingActive = true;
            cancelled.set(false);
            Button cancelBtn = findViewById(R.id.cancel_transfer);
            cancelBtn.setEnabled(true);
            cancelBtn.setText(R.string.cancel_transfer);
            bar.setIndeterminate(true);
            bar.setVisibility(ProgressBar.VISIBLE);
            String initialLabel = getString(R.string.verify_connecting);
            say(GameFiles.Kind.FA, initialLabel, R.color.muted);
            KeepRunning.progress(this, initialLabel, -1);
            getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
            KeepRunning.need(this, KeepRunning.Need.WORK);
            update();
        } catch (Throwable t) {
            Log.e("scfa", "verifyWithPc start failed", t);
            Logs.recordError(this, "verifyWithPc.start", t);
            finishVerifyUi(bar);
            refreshStorageAndStatuses();
            showVerifyError(t);
            return;
        }

        new Thread(() -> {
            AtomicReference<PcShare.Offer> offerRef = new AtomicReference<>();
            GameFiles.Result connectError = ask(host, port, pin, offerRef);
            if (connectError != null) {
                runOnUiThread(() -> {
                    if (isFinishing() || isDestroyed()) {
                        return;
                    }
                    finishVerifyUi(bar);
                    activeOffer = null;
                    refreshStorageAndStatuses();
                    if (connectError.status != GameFiles.Result.Status.CANCELLED) {
                        new AlertDialog.Builder(this)
                            .setTitle(R.string.verify_title)
                            .setMessage(getString(R.string.verify_connect_failed, connectError.reason))
                            .setPositiveButton(android.R.string.ok, null)
                            .show();
                    }
                });
                return;
            }
            PcShare.Offer offer = offerRef.get();
            GameFiles.VerifyResult result = null;
            Throwable failure = null;
            try {
                GameFiles.Progress progress = throttledProgress(bar, status, R.string.verifying);
                synchronized (GameFiles.IMPORT) {
                    result = GameFiles.verifyAgainstOffer(this, offer, progress, cancelled);
                }
            } catch (Throwable t) {
                Log.e("scfa", "verifyWithPc failed", t);
                Logs.recordError(this, "verifyWithPc", t);
                failure = t;
            }
            GameFiles.VerifyResult finalResult = result;
            Throwable finalFailure = failure;
            runOnUiThread(() -> {
                if (isFinishing() || isDestroyed()) {
                    if (activeOffer != null) {
                        activeOffer = null;
                        PcShare.notifyEndAsync(offer, false);
                    }
                    return;
                }
                finishVerifyUi(bar);
                activeOffer = null;
                if (finalFailure != null) {
                    PcShare.notifyEndAsync(offer, false);
                    refreshStorageAndStatuses();
                    showVerifyError(finalFailure);
                } else if (finalResult == null || finalResult.cancelled) {
                    PcShare.notifyEndAsync(offer, false);
                    refreshStorageAndStatuses();
                    Toast.makeText(this, R.string.verify_cancelled, Toast.LENGTH_SHORT).show();
                } else {
                    GameFiles.saveLastVerify(this, finalResult);
                    refreshStorageAndStatuses();
                    showVerifyResult(finalResult, offer, pin);
                }
            });
        }, "verify files").start();
    }

    private void finishVerifyUi(ProgressBar bar) {
        busy = false;
        verifyingActive = false;
        if (bar != null) {
            bar.setVisibility(ProgressBar.GONE);
        }
        getWindow().clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        KeepRunning.need(this, KeepRunning.Need.NOTHING);
    }

    private void showVerifyError(Throwable error) {
        String detail = error.getClass().getSimpleName()
            + (error.getMessage() != null && !error.getMessage().isEmpty() ? ": " + error.getMessage() : "");
        new AlertDialog.Builder(this)
            .setTitle(R.string.verify_title)
            .setMessage(getString(R.string.verify_failed, detail))
            .setPositiveButton(android.R.string.ok, null)
            .show();
    }

    private void showVerifyResult(GameFiles.VerifyResult result, PcShare.Offer offer, String pin) {
        if (result.isOk()) {
            PcShare.notifyEndAsync(offer, true);
            String checked = Formatter.formatShortFileSize(this, result.bytesChecked);
            String msg = getString(result.repairedFaPath ? R.string.verify_pc_ok_repaired : R.string.verify_pc_ok,
                result.filesChecked, result.archivesChecked, checked);
            new AlertDialog.Builder(this)
                .setTitle(R.string.verify_title)
                .setMessage(msg)
                .setPositiveButton(android.R.string.ok, null)
                .show();
            return;
        }
        StringBuilder message = new StringBuilder();
        int maxShown = 12;
        if (!result.brokenPaths.isEmpty()) {
            message.append(getString(R.string.verify_broken_header, result.brokenPaths.size()));
            appendItems(message, result.brokenPaths, maxShown);
        }
        if (!result.missingItems.isEmpty()) {
            if (message.length() > 0) {
                message.append("\n\n");
            }
            message.append(getString(R.string.verify_missing_header, result.missingItems.size()));
            appendItems(message, result.missingItems, maxShown);
        }
        message.append("\n\n").append(getString(R.string.verify_pc_repair_hint));

        String repairLabel = result.repairBytes > 0
            ? getString(R.string.verify_repair_button, Formatter.formatShortFileSize(this, result.repairBytes))
            : getString(R.string.verify_repair_button_plain);

        // The verdict stays until the files are in (GameFiles.imported): a repair that breaks off goes on by its list.
        boolean[] repairing = {false};
        new AlertDialog.Builder(this)
            .setTitle(R.string.verify_title)
            .setMessage(message.toString())
            .setPositiveButton(repairLabel, (shown, which) -> {
                repairing[0] = true;
                boolean repairFa = result.hasFaIssues();
                boolean repairFaf = result.hasFafIssues();
                if (!repairFa && !repairFaf) {
                    repairFa = true;
                    repairFaf = true;
                }
                receive(offer.host(), offer.port(), pin, false, repairFa, repairFaf, offer);
            })
            .setNegativeButton(android.R.string.cancel, (shown, which) -> {
                if (!repairing[0]) {
                    PcShare.notifyEndAsync(offer, false);
                }
            })
            .setOnCancelListener(shown -> {
                if (!repairing[0]) {
                    PcShare.notifyEndAsync(offer, false);
                }
            })
            .show();
    }

    private void appendItems(StringBuilder out, List<String> items, int maxShown) {
        int count = Math.min(items.size(), maxShown);
        for (int i = 0; i < count; i++) {
            out.append("\n• ").append(items.get(i));
        }
        if (items.size() > maxShown) {
            out.append("\n").append(getString(R.string.verify_more, items.size() - maxShown));
        }
    }

    /**
     * The page is gone for good, and its import with it: a copy or download goes on from where it was the next time.
     * KeepRunning hears of it here, not when the import's thread is done: another page's import may be under way then.
     */
    private void stopImport() {
        if (busy) {
            busy = false;
            pcTransferActive = false;
            verifyingActive = false;
            cancelled.set(true);
            stopSteam();
            if (question != null) {
                question.dismiss(); // the job's thread waits for its answer
            }
            PcShare.Offer ended = activeOffer;
            activeOffer = null;
            if (ended != null) {
                PcShare.notifyEndAsync(ended, false);
            }
            KeepRunning.need(this, KeepRunning.Need.NOTHING);
        }
    }

    private void stylePrimary(Button button, boolean primary) {
        int start = button.getPaddingStart();
        int top = button.getPaddingTop();
        int end = button.getPaddingEnd();
        int bottom = button.getPaddingBottom();
        if (metalLook) {
            button.setBackground(primary
                ? MetalFrameDrawable.primaryButton(this)
                : MetalFrameDrawable.secondaryButton(this));
        } else {
            button.setBackgroundResource(primary ? R.drawable.button_primary : R.drawable.button);
        }
        button.setPaddingRelative(start, top, end, bottom);
        button.setAllCaps(primary);
        button.setLetterSpacing(primary ? 0.1f : 0f);
        button.setTypeface(primary ? Typeface.create("sans-serif-medium", Typeface.NORMAL) : Typeface.DEFAULT);
    }

    private void styleGhostOrPrimary(Button button, boolean primary) {
        int start = button.getPaddingStart();
        int top = button.getPaddingTop();
        int end = button.getPaddingEnd();
        int bottom = button.getPaddingBottom();
        if (metalLook) {
            button.setBackground(primary
                ? MetalFrameDrawable.primaryButton(this)
                : MetalFrameDrawable.ghostButton(this));
            button.setTextColor(primary
                ? ColorStateList.valueOf(MetalFrameDrawable.TEXT)
                : getColorStateList(R.color.ghost_button_text));
        } else {
            button.setBackgroundResource(primary ? R.drawable.button_primary : R.drawable.button_ghost);
            button.setTextColor(getColorStateList(primary ? R.color.button_text : R.color.ghost_button_text));
        }
        button.setPaddingRelative(start, top, end, bottom);
        button.setAllCaps(primary);
        button.setLetterSpacing(primary ? 0.1f : 0f);
        button.setTypeface(primary ? Typeface.create("sans-serif-medium", Typeface.NORMAL) : Typeface.DEFAULT);
    }

    private void update() {
        boolean storageNeedsAccess = GameFiles.isCustomHome(this) && !GameFiles.hasAllFilesAccess();
        boolean canUseStorage = !busy && GameFiles.storageAccessible(this);
        boolean faInstalled = GameFiles.ready(this, GameFiles.Kind.FA);
        boolean faRepairUnfinished = GameFiles.hasUnfinishedFaRepair(this);
        boolean faPresent = faInstalled || faRepairUnfinished;
        boolean fafInstalled = GameFiles.ready(this, GameFiles.Kind.FAF);
        boolean isReady = faInstalled && fafInstalled;
        boolean steamReady = signedInSteam != null;
        boolean fafDownloadPrimary = !storageNeedsAccess && faInstalled && !fafInstalled;
        boolean steamPrimary = !storageNeedsAccess && !faInstalled && steamReady;
        boolean pcPrimary = !storageNeedsAccess && !isReady && !fafDownloadPrimary && !steamPrimary;
        boolean playPrimary = !storageNeedsAccess && isReady;

        Button pcChoose = findViewById(R.id.pc_choose);
        Button scanQr = findViewById(R.id.pc_scan_qr);
        Button play = findViewById(R.id.play);
        TextView pcHeading = findViewById(R.id.pc_heading);
        TextView pcHint = findViewById(R.id.pc_hint);
        pcChoose.setEnabled(canUseStorage);
        scanQr.setEnabled(canUseStorage);
        pcChoose.setText(isReady ? R.string.pc_mods_button : R.string.pc_pin_button);
        if (pcHeading != null) {
            pcHeading.setText(faPresent ? R.string.setup_maintenance_heading : R.string.setup_install_heading);
        }
        if (pcHint != null) {
            pcHint.setVisibility(faPresent ? View.GONE : View.VISIBLE);
        }
        stylePrimary(scanQr, pcPrimary && hasCamera);
        stylePrimary(pcChoose, pcPrimary && !hasCamera);
        stylePrimary(play, playPrimary);
        Button storageChange = findViewById(R.id.storage_change);
        storageChange.setEnabled(!busy);
        styleGhostOrPrimary(storageChange, storageNeedsAccess);
        findViewById(R.id.lang_toggle).setEnabled(!busy);
        Button verify = findViewById(R.id.verify_files);
        if (verify != null) {
            verify.setVisibility(faPresent ? View.VISIBLE : View.GONE);
            verify.setEnabled(canUseStorage);
        }
        Button faf = findViewById(R.id.faf_download);
        faf.setVisibility(!busy && faInstalled && !fafInstalled ? View.VISIBLE : View.GONE);
        faf.setEnabled(canUseStorage);
        faf.setText(R.string.faf_download);
        stylePrimary(faf, fafDownloadPrimary);
        Button fafInline = findViewById(R.id.faf_update_inline);
        if (fafInline != null) {
            boolean fafHasUpdate = FafFiles.isUpdateAvailable(installedFafVersion, latestFafVersion);
            boolean showFafUpdate = !busy && faPresent && fafInstalled;
            fafInline.setVisibility(showFafUpdate ? View.VISIBLE : View.GONE);
            fafInline.setEnabled(canUseStorage);
            if (showFafUpdate) {
                fafInline.setText(fafHasUpdate
                    ? getString(R.string.faf_update_to, latestFafVersion)
                    : getString(R.string.faf_update));
            }
        }
        TextView steamHeading = findViewById(R.id.steam_heading);
        if (steamHeading != null) {
            steamHeading.setText(faPresent ? R.string.verify_files : R.string.verify_via_steam);
        }
        TextView steamHint = findViewById(R.id.steam_hint);
        if (steamHint != null) {
            steamHint.setVisibility(!faPresent && !steamReady ? View.VISIBLE : View.GONE);
        }
        View steamAccountBar = findViewById(R.id.steam_account_bar);
        if (steamAccountBar != null) {
            steamAccountBar.setVisibility(steamReady ? View.VISIBLE : View.GONE);
            if (steamReady) {
                View spacer = findViewById(R.id.steam_account_spacer);
                if (spacer != null) {
                    spacer.setVisibility(faPresent ? View.VISIBLE : View.GONE);
                }
                TextView accountView = findViewById(R.id.steam_account);
                if (accountView != null) {
                    String label = signedInAccount.isEmpty()
                        ? getString(R.string.steam_signed_in_title) : signedInAccount;
                    accountView.setText(label);
                }
                View signOutView = findViewById(R.id.steam_sign_out);
                if (signOutView != null) {
                    signOutView.setEnabled(!busy);
                }
            }
        }
        Button steamDownload = findViewById(R.id.steam_download);
        steamDownload.setVisibility(View.VISIBLE);
        steamDownload.setEnabled(canUseStorage);
        stylePrimary(steamDownload, steamPrimary);
        if (faPresent) {
            steamDownload.setText(R.string.verify_via_steam);
        } else {
            steamDownload.setText(steamReady ? R.string.steam_start : R.string.steam_login_button);
        }
        TextView heading = findViewById(R.id.files_heading);
        if (heading != null) {
            if (busy && verifyingActive) {
                heading.setText(R.string.verifying_files_heading);
            } else if (busy && pcTransferActive) {
                heading.setText(R.string.transferring_from_pc);
            } else if (busy && steam != null) {
                heading.setText(R.string.steam_downloading);
            } else {
                heading.setText(R.string.required_files);
            }
        }
        View actionRow = findViewById(R.id.action_row);
        View cancel = findViewById(R.id.cancel_transfer);
        if (actionRow != null) {
            actionRow.setVisibility(busy ? View.GONE : View.VISIBLE);
        } else {
            play.setVisibility(busy ? View.GONE : View.VISIBLE);
        }
        play.setEnabled(canUseStorage && isReady);
        cancel.setVisibility(busy ? View.VISIBLE : View.GONE);
    }

    /**
     * Both kinds of game files are on the phone.
     */
    private boolean ready() {
        return GameFiles.ready(this, GameFiles.Kind.FA) && GameFiles.ready(this, GameFiles.Kind.FAF);
    }

    /**
     * Into the game. Until the player says no it asks about the local network, for games with players there.
     */
    private void play() {
        if (LocalNetwork.refused(this)) {
            startGame();
        } else {
            askLocalNetwork(this::startGame);
        }
    }

    /**
     * The engine's own files in place first, then the game's activity in this task.
     */
    private void startGame() {
        new Thread(() -> {
            try {
                GameFiles.prepareEngine(this);
            } catch (IOException | PackageManager.NameNotFoundException e) {
                throw new IllegalStateException("the engine's files couldn't be put in place", e);
            }
            GameFiles.repairFaPathIfNeeded(GameFiles.home(this));
            runOnUiThread(() -> {
                if (isFinishing() || isDestroyed()) {
                    return;
                }
                closeSteamSignIn();
                startActivity(new Intent(this, GameActivity.class));
                finish();
            });
            GameFiles.deleteParts(this);
        }, "engine files").start();
    }

    private int hint(GameFiles.Kind kind) {
        return kind == GameFiles.Kind.FA ? R.string.fa_hint : R.string.faf_hint;
    }

    private TextView status(GameFiles.Kind kind) {
        return findViewById(kind == GameFiles.Kind.FA ? R.id.fa_status : R.id.faf_status);
    }

    private ProgressBar progress(GameFiles.Kind kind) {
        return findViewById(kind == GameFiles.Kind.FA ? R.id.fa_progress : R.id.faf_progress);
    }
}
