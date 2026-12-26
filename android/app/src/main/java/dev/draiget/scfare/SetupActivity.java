package dev.draiget.scfare;

import android.app.Activity;
import android.app.AlertDialog;
import android.app.Dialog;
import android.content.ActivityNotFoundException;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.graphics.Insets;
import android.graphics.Typeface;
import android.net.Uri;
import android.os.Bundle;
import android.os.Environment;
import android.os.SystemClock;
import android.provider.Settings;
import android.text.Editable;
import android.text.TextWatcher;
import android.text.format.Formatter;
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
import java.util.List;
import java.util.Objects;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.concurrent.atomic.AtomicReference;

/**
 * The app's first page. On the first start it asks for the game files: Forged Alliance's, copied onto the phone from
 * its folder or unpacked from a zip, rar or 7z of it, and FAF's game files, downloaded from FAF (GameFiles, FafFiles);
 * or both from a computer on the same network that shares them (PcShare), chosen here or by the link its QR code opens,
 * with the UI mods that are on there.
 * Every start after that goes on into the game at once. The app icon's menu brings the page back (GameFilesActivity) to
 * import files again, as what a copy lacks only shows in the game.
 */
public class SetupActivity extends Activity {
    /** The action of an intent that asks for the page although the game files are there (GameFilesActivity). */
    static final String ACTION_GAME_FILES = "dev.draiget.scfare.GAME_FILES";

    /** The pickers' answers: Forged Alliance's folder, an archive of it, or a shared data folder. */
    private static final int CHOSE_FOLDER = 0;
    private static final int CHOSE_ARCHIVE = 1;
    private static final int CHOSE_STORAGE = 2;

    private final AtomicBoolean cancelled = new AtomicBoolean();
    private boolean busy;
    private boolean pendingStoragePick;
    private boolean reopenComputerAfterStoragePick;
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
        pages++;
        if (ReplayActivity.preparing() || GameActivity.runs()) {
            // A replay the FAF client started runs in the client's task, so the icon can't bring it back.
            Toast.makeText(this, R.string.game_runs, Toast.LENGTH_LONG).show();
            finish();
            return;
        }
        GameFiles.finishImports(this);
        boolean again = ready();
        if (again && !asksForPage(getIntent())) {
            play();
            return;
        }
        setContentView(R.layout.setup);
        clearOfSystemBars();
        button(GameFiles.Kind.FA).setOnClickListener(
            view -> startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE), CHOSE_FOLDER));
        // Any file: phones name archives' types in many ways, and libscfa_import says what it can't read.
        findViewById(R.id.fa_archive).setOnClickListener(view -> startActivityForResult(
            new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*"), CHOSE_ARCHIVE));
        button(GameFiles.Kind.FAF).setOnClickListener(view -> download());
        findViewById(R.id.pc_choose).setOnClickListener(view -> askComputer());
        findViewById(R.id.storage_choose).setOnClickListener(view -> {
            if (busy) {
                return;
            }
            if (GameFiles.isCustomHome(this) && !GameFiles.hasAllFilesAccess()) {
                askAllFilesAccess(false);
            } else {
                chooseStorageFolder();
            }
        });
        findViewById(R.id.storage_reset).setOnClickListener(view -> {
            if (busy) {
                return;
            }
            GameFiles.setCustomHome(this, null);
            PcShare.Unfinished.forget(this);
            refreshStorageAndStatuses();
        });
        findViewById(R.id.play).setOnClickListener(view -> {
            view.setEnabled(false); // once: a second tap would start the game again
            play();
        });
        refreshStorageAndStatuses();
        offerLink(getIntent());
        if (PcShare.Unfinished.get(this) != null && GameFiles.storageAccessible(this)) {
            askComputer(); // whether to go on with it
        }
    }

    /**
     * Whether `intent` asks for this page. From the recent apps, after the game has ended, Android starts the app with
     * the intent its task began with once more: that start goes into the game.
     */
    private static boolean asksForPage(Intent intent) {
        return ACTION_GAME_FILES.equals(intent.getAction())
            && (intent.getFlags() & Intent.FLAG_ACTIVITY_LAUNCHED_FROM_HISTORY) == 0;
    }

    /** A link from a computer's page while the page is open (the activity is singleTask). */
    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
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

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        Uri chosen = data != null ? data.getData() : null;
        if (requestCode == CHOSE_STORAGE) {
            if (busy || resultCode != RESULT_OK || chosen == null) {
                reopenComputerAfterStoragePick = false;
                return;
            }
            File folder = GameFiles.resolveSharedFolder(chosen, Environment.getExternalStorageDirectory(),
                new File("/storage"));
            if (folder == null) {
                Toast.makeText(this, R.string.storage_bad_folder, Toast.LENGTH_LONG).show();
                reopenComputerAfterStoragePick = false;
                return;
            }
            try {
                GameFiles.makeFolder(folder);
                File probe = new File(folder, ".scfa_write_check");
                try (FileOutputStream out = new FileOutputStream(probe)) {
                    out.write(0);
                } finally {
                    probe.delete();
                }
            } catch (IOException | SecurityException e) {
                Toast.makeText(this, getString(R.string.storage_not_writable, folder.getPath()), Toast.LENGTH_LONG)
                    .show();
                reopenComputerAfterStoragePick = false;
                return;
            }
            GameFiles.setCustomHome(this, folder.getPath());
            PcShare.Unfinished.forget(this);
            refreshStorageAndStatuses();
            if (reopenComputerAfterStoragePick) {
                reopenComputerAfterStoragePick = false;
                askComputer();
            }
            return;
        }
        // A second picker opened by a quick second tap answers while the first one's copy runs.
        if (busy || resultCode != RESULT_OK || chosen == null) {
            return;
        }
        if (requestCode == CHOSE_ARCHIVE) {
            run(GameFiles.Kind.FA, R.string.unpacking, R.string.unpack_failed,
                progress -> GameFiles.unpack(this, chosen, progress, cancelled), null);
        } else {
            run(GameFiles.Kind.FA, R.string.copying, R.string.copy_failed,
                progress -> GameFiles.copy(this, chosen, progress, cancelled), null);
        }
    }

    private void chooseStorageFolder() {
        if (GameFiles.hasAllFilesAccess()) {
            startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE), CHOSE_STORAGE);
        } else {
            askAllFilesAccess(true);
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
                    startActivity(new Intent(Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION));
                }
            })
            .setNegativeButton(android.R.string.cancel, (shown, which) -> {
                pendingStoragePick = false;
                reopenComputerAfterStoragePick = false;
            })
            .setOnCancelListener(shown -> {
                pendingStoragePick = false;
                reopenComputerAfterStoragePick = false;
            })
            .show();
    }

    private void refreshStorageAndStatuses() {
        TextView pathView = findViewById(R.id.storage_path);
        if (pathView == null) {
            return;
        }
        String custom = GameFiles.customHome(this);
        TextView noteView = findViewById(R.id.storage_note);
        Button chooseButton = findViewById(R.id.storage_choose);
        View resetButton = findViewById(R.id.storage_reset);
        if (custom == null) {
            pathView.setText(R.string.storage_app_folder);
            noteView.setText(R.string.storage_app_folder_hint);
            noteView.setTextColor(getColor(R.color.muted));
            chooseButton.setText(R.string.storage_choose);
            resetButton.setVisibility(View.GONE);
        } else if (GameFiles.hasAllFilesAccess()) {
            pathView.setText(custom);
            noteView.setText(R.string.storage_shared_hint);
            noteView.setTextColor(getColor(R.color.good));
            chooseButton.setText(R.string.storage_choose);
            resetButton.setVisibility(View.VISIBLE);
        } else {
            pathView.setText(custom);
            noteView.setText(R.string.storage_permission_needed);
            noteView.setTextColor(getColor(R.color.bad));
            chooseButton.setText(R.string.storage_grant_access);
            resetButton.setVisibility(View.VISIBLE);
        }
        lastStoragePath = custom;
        lastStorageAccessible = GameFiles.hasAllFilesAccess();
        storageStateInitialized = true;
        GameFiles.finishImports(this);
        findViewById(R.id.again).setVisibility(ready() ? View.VISIBLE : View.GONE);
        if (!busy) {
            for (GameFiles.Kind kind : GameFiles.Kind.values()) {
                boolean ready = GameFiles.ready(this, kind);
                say(kind, getText(ready ? R.string.ready : hint(kind)), ready ? R.color.good : R.color.muted);
            }
        }
        update();
    }

    /** FAF's newest game files, from FAF's servers. */
    private void download() {
        run(GameFiles.Kind.FAF, R.string.downloading, R.string.download_failed, progress -> fromFaf(null, progress),
            null);
    }

    /** FAF's newest game files, each package from the computer's share `pc` when it has FAF's (null: none). */
    private GameFiles.Result fromFaf(PcShare.Offer pc, GameFiles.Progress progress) {
        String version;
        try {
            version = getPackageManager().getPackageInfo(getPackageName(), 0).versionName;
        } catch (PackageManager.NameNotFoundException e) {
            throw new IllegalStateException(e);
        }
        FafFiles faf = new FafFiles(version, cancelled);
        try {
            return faf.download(this, faf.newest(), pc, progress);
        } catch (PcShare.Cancelled e) {
            return GameFiles.Result.of(GameFiles.Result.Status.CANCELLED);
        } catch (IOException e) {
            return GameFiles.Result.failed(String.valueOf(e.getMessage()));
        }
    }

    /**
     * Asks which computer to take the files from: the ones that share on this network, as they announce themselves,
     * or an address entered by hand; and the PIN the computer's screen shows. With a transfer that didn't end, its
     * computer is filled in: one tap goes on with it.
     */
    private void askComputer() {
        if (busy || !GameFiles.storageAccessible(this)) {
            return;
        }
        Dialog dialog = new Dialog(this, R.style.Setup_Dialog);
        dialog.setContentView(R.layout.dialog_computer);
        Window window = dialog.getWindow();
        if (window != null) {
            int width = Math.min(getResources().getDisplayMetrics().widthPixels - dp(24), dp(740));
            window.setLayout(width, ViewGroup.LayoutParams.WRAP_CONTENT);
        }

        TextView destination = dialog.findViewById(R.id.share_destination);
        String custom = GameFiles.customHome(this);
        destination.setText(getString(R.string.share_destination,
            custom != null ? custom : getString(R.string.storage_app_folder)));
        dialog.findViewById(R.id.share_change_storage).setOnClickListener(view -> {
            dialog.dismiss();
            reopenComputerAfterStoragePick = true;
            chooseStorageFolder();
        });

        TextView looking = dialog.findViewById(R.id.share_looking);
        LinearLayout found = dialog.findViewById(R.id.share_found);
        EditText address = dialog.findViewById(R.id.share_address);
        EditText pin = dialog.findViewById(R.id.share_pin);
        TextView problem = dialog.findViewById(R.id.share_problem);
        Button cancel = dialog.findViewById(R.id.share_cancel);
        Button takeMods = dialog.findViewById(R.id.share_take_mods);
        Button takeFiles = dialog.findViewById(R.id.share_take);

        PcShare.Unfinished unfinished = PcShare.Unfinished.get(this);
        if (unfinished != null) {
            address.setText(unfinished.host + ":" + unfinished.port);
            pin.setText(unfinished.pin);
        }
        boolean[] manualAddress = {unfinished != null};
        boolean[] settingAddress = {false};
        String[] autoFilled = {null};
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
            }
        });

        if (ready()) {
            takeMods.setVisibility(View.VISIBLE);
        }
        PcShare.Finder finder = new PcShare.Finder(this, pcs -> runOnUiThread(() -> {
            if (!dialog.isShowing() || isFinishing() || isDestroyed()) {
                return;
            }
            list(found, looking, pcs, address, pin, problem, manualAddress, settingAddress, autoFilled);
        }));
        dialog.setOnDismissListener(shown -> finder.close());
        cancel.setOnClickListener(view -> {
            PcShare.Unfinished.forget(this);
            dialog.dismiss();
        });
        View.OnClickListener take = view -> {
            String where = address.getText().toString().trim();
            int colon = where.lastIndexOf(':');
            String host = colon >= 0 ? where.substring(0, colon) : where;
            int port = colon >= 0 ? PcShare.parsePort(where.substring(colon + 1)) : PcShare.PORT;
            String code = pin.getText().toString();
            if (host.isEmpty() || port <= 0 || host.contains("/")) {
                problem.setText(R.string.share_bad_address);
                problem.setVisibility(View.VISIBLE);
            } else if (code.length() != 6) {
                problem.setText(R.string.share_bad_pin);
                problem.setVisibility(View.VISIBLE);
            } else {
                dialog.dismiss();
                if (view == takeMods) {
                    receiveMods(host, port, code);
                } else {
                    // A stopped transfer goes on as it began: a link's without the mods it left there.
                    receive(host, port, code, PcShare.Unfinished.withMods(unfinished, host, code, true));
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
        dialog.show();
    }

    /** The computers found, a selectable row each that fills in its address and focuses the PIN input. */
    private void list(LinearLayout found, TextView looking, List<PcShare.Pc> pcs, EditText address, EditText pin,
                      TextView problem, boolean[] manualAddress, boolean[] settingAddress, String[] autoFilled) {
        looking.setText(pcs.isEmpty() ? R.string.share_searching : R.string.share_tap_pc);
        String current = address.getText().toString().trim();
        if (!manualAddress[0] && (current.isEmpty() || current.equals(autoFilled[0])) && pcs.size() == 1) {
            PcShare.Pc only = pcs.get(0);
            String endpoint = only.host + ":" + only.port;
            autoFilled[0] = endpoint;
            if (!current.equals(endpoint)) {
                settingAddress[0] = true;
                address.setText(endpoint);
                settingAddress[0] = false;
                current = endpoint;
                pin.requestFocus();
            }
        }
        found.removeAllViews();
        for (int i = 0; i < pcs.size(); i++) {
            PcShare.Pc pc = pcs.get(i);
            String endpoint = pc.host + ":" + pc.port;
            LinearLayout row = new LinearLayout(this);
            row.setOrientation(LinearLayout.VERTICAL);
            row.setBackgroundResource(R.drawable.pc_item);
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
            host.setText(endpoint);
            host.setTextColor(getColor(R.color.muted));
            host.setTextSize(11);
            host.setPadding(0, dp(2), 0, 0);
            row.addView(host);

            row.setOnClickListener(view -> {
                settingAddress[0] = true;
                address.setText(endpoint);
                settingAddress[0] = false;
                manualAddress[0] = true;
                highlightSelected(found, endpoint);
                problem.setVisibility(View.GONE);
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
        receive(pc.host, pc.port, pin, PcShare.Unfinished.withMods(PcShare.Unfinished.get(this), pc.host, pin,
            !PhoneMods.any(GameFiles.home(this))));
    }

    /**
     * Both kinds of game files from a computer's share, Forged Alliance's, then FAF's (FafFiles takes each package from
     * the computer that has FAF's newest): the kind that isn't on the phone yet, or both again when both are. The UI
     * mods come first: they are small, so they are in even when the transfer breaks off later. What can't be had of them
     * is said and holds up nothing else, unless the computer is gone. Without `withMods` they stay there, which is said.
     */
    private void receive(String host, int port, String pin, boolean withMods) {
        if (busy) {
            return;
        }
        boolean again = ready();
        boolean fa = again || !GameFiles.ready(this, GameFiles.Kind.FA);
        boolean faf = again || !GameFiles.ready(this, GameFiles.Kind.FAF);
        AtomicReference<PcShare.Offer> offer = new AtomicReference<>();
        Job fafJob = progress -> fromFaf(offer.get(), progress);
        Job first = progress -> {
            GameFiles.Result asked = ask(host, port, pin, offer);
            if (asked != null) {
                return asked;
            }
            PcShare.Unfinished.keep(this, host, port, pin, withMods);
            if (!withMods) {
                if (offer.get().hasMods()) {
                    runOnUiThread(() -> tell(getString(R.string.share_mods_stay)));
                }
            } else if (!offer.get().mods().isEmpty()) {
                GameFiles.Result mods = GameFiles.receiveMods(this, offer.get(), (bytes, total) -> {}, cancelled);
                if (mods.status == GameFiles.Result.Status.CANCELLED || mods.status == GameFiles.Result.Status.GONE) {
                    return mods;
                }
                runOnUiThread(() -> sayLeftOut(mods));
            }
            return fa ? GameFiles.receive(this, offer.get(), progress, cancelled) : fafJob.run(progress);
        };
        if (fa) {
            run(GameFiles.Kind.FA, R.string.receiving, R.string.receive_failed, first,
                faf ? () -> run(GameFiles.Kind.FAF, R.string.downloading, R.string.download_failed, fafJob, null)
                    : null);
        } else {
            run(GameFiles.Kind.FAF, R.string.downloading, R.string.download_failed, first, null);
        }
    }

    /** The UI mods alone from a computer's share, for a phone that has the game files. */
    private void receiveMods(String host, int port, String pin) {
        if (busy) {
            return;
        }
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

    /** Names the UI mods that `mods` (receiveMods) left out, if any, or says why none came. */
    private void sayLeftOut(GameFiles.Result mods) {
        if (!mods.reason.isEmpty()) {
            boolean some = mods.status == GameFiles.Result.Status.OK;
            tell(getString(some ? R.string.share_mods_left_out : R.string.share_mods_failed, mods.reason));
        }
    }

    /** Says `message` until the player has read it, while the page shows. */
    private void tell(String message) {
        if (!isFinishing() && !isDestroyed()) {
            new AlertDialog.Builder(this).setMessage(message).setPositiveButton(android.R.string.ok, null).show();
        }
    }

    /** What the computer gives for `pin` into `offer`; how it failed, or null when it didn't. */
    private GameFiles.Result ask(String host, int port, String pin, AtomicReference<PcShare.Offer> offer) {
        try {
            offer.set(PcShare.prepare(host, port, pin));
            return null;
        } catch (PcShare.WrongPin e) {
            PcShare.Unfinished.forget(this);
            return GameFiles.Result.failed(getString(R.string.wrong_pin));
        } catch (PcShare.TooManyPins e) {
            PcShare.Unfinished.forget(this);
            return GameFiles.Result.failed(getString(R.string.too_many_pins));
        } catch (ConnectException | NoRouteToHostException | SocketTimeoutException e) {
            return GameFiles.Result.failed(getString(R.string.no_answer, host + ":" + port));
        } catch (IOException e) {
            return GameFiles.Result.failed(String.valueOf(e.getMessage()));
        }
    }

    private int dp(int units) {
        return Math.round(units * getResources().getDisplayMetrics().density);
    }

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
        bar.setIndeterminate(true); // until the job knows how much there is
        bar.setVisibility(ProgressBar.VISIBLE);
        say(kind, getString(working, 0), R.color.muted);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        KeepRunning.need(this, KeepRunning.Need.WORK);
        update();

        new Thread(() -> {
            long[] shown = {0};
            GameFiles.Progress progress = (bytes, total) -> {
                long now = SystemClock.uptimeMillis();
                if (total > 0 && (now - shown[0] >= 200 || bytes == total)) {
                    shown[0] = now;
                    int permille = (int) Math.min(1000, bytes * 1000 / total);
                    runOnUiThread(() -> {
                        bar.setIndeterminate(false);
                        bar.setProgress(permille);
                        status.setText(getString(working, permille / 10));
                    });
                }
            };
            GameFiles.Result result;
            synchronized (GameFiles.IMPORT) {
                result = job.run(progress);
            }
            runOnUiThread(() -> done(kind, failed, result, then));
        }, "setup " + kind).start();
    }

    private void done(GameFiles.Kind kind, int failed, GameFiles.Result result, Runnable then) {
        if (isFinishing() || isDestroyed()) {
            return; // stopped with the page (stopImport), and no other import after this one either
        }
        busy = false;
        getWindow().clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        KeepRunning.need(this, KeepRunning.Need.NOTHING);
        progress(kind).setVisibility(ProgressBar.INVISIBLE);
        switch (result.status) {
            case OK -> say(kind, getText(R.string.ready), R.color.good);
            case NOT_GAME_FOLDER -> say(kind, getText(R.string.not_fa), R.color.bad);
            case ENCRYPTED -> say(kind, getText(R.string.encrypted), R.color.bad);
            case NO_ROOM -> say(kind, getString(R.string.no_room, Formatter.formatShortFileSize(this, result.bytes)),
                R.color.bad);
            case FAILED, GONE -> say(kind, getString(failed, result.reason), R.color.bad);
            case CANCELLED -> say(kind, getText(hint(kind)), R.color.muted);
        }
        update();
        findViewById(R.id.again).setVisibility(ready() ? View.VISIBLE : View.GONE);
        if (result.status == GameFiles.Result.Status.OK) {
            if (then != null) {
                then.run();
            } else if (ready()) {
                PcShare.Unfinished.forget(this); // a folder or an archive alone leaves the computer's part to go on with
            }
        }
    }

    /** `kind`'s row says `text`, in the launcher's colour for how it stands (ready, a problem, or neither). */
    private void say(GameFiles.Kind kind, CharSequence text, int color) {
        TextView status = status(kind);
        status.setText(text);
        status.setTextColor(getColor(color));
    }

    @Override
    protected void onResume() {
        super.onResume();
        KeepRunning.entered(this);
        if (pendingStoragePick) {
            pendingStoragePick = false;
            if (GameFiles.hasAllFilesAccess()) {
                startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE), CHOSE_STORAGE);
            } else {
                reopenComputerAfterStoragePick = false;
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
        stopImport();
        pages--;
        super.onDestroy();
    }

    /**
     * The page is gone for good, and its import with it: a copy or download goes on from where it was the next time.
     * KeepRunning hears of it here, not when the import's thread is done: another page's import may be under way then.
     */
    private void stopImport() {
        if (busy) {
            busy = false;
            cancelled.set(true);
            KeepRunning.need(this, KeepRunning.Need.NOTHING);
        }
    }

    private void update() {
        boolean canUseStorage = !busy && GameFiles.storageAccessible(this);
        for (GameFiles.Kind kind : GameFiles.Kind.values()) {
            button(kind).setEnabled(canUseStorage);
        }
        findViewById(R.id.fa_archive).setEnabled(canUseStorage);
        findViewById(R.id.pc_choose).setEnabled(canUseStorage);
        findViewById(R.id.storage_choose).setEnabled(!busy);
        findViewById(R.id.storage_reset).setEnabled(!busy);
        findViewById(R.id.play).setEnabled(canUseStorage && ready());
    }

    /** Both kinds of game files are on the phone. */
    private boolean ready() {
        return GameFiles.ready(this, GameFiles.Kind.FA) && GameFiles.ready(this, GameFiles.Kind.FAF);
    }

    /** Into the game: the engine's own files in place first, then the game's activity in this task. */
    private void play() {
        new Thread(() -> {
            try {
                GameFiles.prepareEngine(this);
            } catch (IOException | PackageManager.NameNotFoundException e) {
                throw new IllegalStateException("the engine's files couldn't be put in place", e);
            }
            GameFiles.repairFaPathIfNeeded(GameFiles.home(this));
            runOnUiThread(() -> {
                startActivity(new Intent(this, GameActivity.class));
                finish();
            });
            GameFiles.deleteParts(this);
        }, "engine files").start();
    }

    private int hint(GameFiles.Kind kind) {
        return kind == GameFiles.Kind.FA ? R.string.fa_hint : R.string.faf_hint;
    }

    private Button button(GameFiles.Kind kind) {
        return findViewById(kind == GameFiles.Kind.FA ? R.id.fa_choose : R.id.faf_download);
    }

    private TextView status(GameFiles.Kind kind) {
        return findViewById(kind == GameFiles.Kind.FA ? R.id.fa_status : R.id.faf_status);
    }

    private ProgressBar progress(GameFiles.Kind kind) {
        return findViewById(kind == GameFiles.Kind.FA ? R.id.fa_progress : R.id.faf_progress);
    }
}
