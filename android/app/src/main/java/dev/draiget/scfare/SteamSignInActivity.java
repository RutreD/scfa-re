package dev.draiget.scfare;

import android.app.Activity;
import android.content.ActivityNotFoundException;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Context;
import android.content.Intent;
import android.graphics.Bitmap;
import android.graphics.Color;
import android.graphics.Insets;
import android.graphics.Rect;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.text.Editable;
import android.text.TextWatcher;
import android.util.Log;
import android.view.View;
import android.view.ViewGroup;
import android.view.Window;
import android.view.WindowInsets;
import android.view.WindowManager;
import android.view.autofill.AutofillManager;
import android.view.inputmethod.EditorInfo;
import android.widget.Button;
import android.widget.EditText;
import android.widget.ImageView;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import com.google.zxing.BarcodeFormat;
import com.google.zxing.EncodeHintType;
import com.google.zxing.WriterException;
import com.google.zxing.common.BitMatrix;
import com.google.zxing.qrcode.QRCodeWriter;

import java.nio.ByteBuffer;
import java.nio.CharBuffer;
import java.nio.charset.StandardCharsets;
import java.util.Arrays;
import java.util.Map;

/**
 * Full-screen portrait sign-in page for Steam (SteamSignIn). Kept separate from SetupActivity so the setup page stays
 * in landscape and never gets squished on return. The in-progress sign-in lives outside the activity (ActiveSignIn), so
 * returning via the launcher icon (which clears activities above singleTask SetupActivity) reopens this page on the
 * same waiting sign-in instead of dropping it. Credentials go to Steam alone and are never written to disk; Google
 * Autofill and password managers are enabled on the username and password fields.
 */
public final class SteamSignInActivity extends Activity {
    private static final String TAG = "scfa";
    private static final String STEAM_APP = "com.valvesoftware.android.steam.community";
    private static final int QR_DP = 132;

    private static final Object ACTIVE_LOCK = new Object();
    private static volatile Handler mainHandler;
    private static ActiveSignIn active;

    private static void onMain(Runnable action) {
        if (Looper.myLooper() == Looper.getMainLooper()) {
            action.run();
        } else {
            Handler handler = mainHandler;
            if (handler == null) {
                handler = new Handler(Looper.getMainLooper());
                mainHandler = handler;
            }
            handler.post(action);
        }
    }

    private record UiState(boolean qrMode, boolean qrWaiting, boolean qrScanned, String link, boolean confirming,
                           int guard, String guardHint, boolean asking, int problemText, boolean clearPassword) {}

    /**
     * In-progress Steam sign-in held outside the Activity lifecycle so returning through SetupActivity (singleTask)
     * resumes the waiting Steam Guard / QR session.
     */
    private static final class ActiveSignIn implements SteamSignIn.Page {
        private final Context appContext;
        private final SteamDownload steam;
        private final SteamSignIn signIn;
        private SteamSignInActivity attached;
        private boolean finished;
        private boolean cancelled;
        private boolean qrMode;
        private boolean qrWaiting;
        private boolean qrScanned;
        private String link;
        private boolean confirming;
        private int guard;
        private String guardHint = "";
        private boolean asking;
        private int problemText;

        ActiveSignIn(Context appContext) {
            this.appContext = appContext.getApplicationContext();
            this.steam = new SteamDownload();
            this.signIn = new SteamSignIn(steam, this, false);
            // Approving sign-in in Steam's app leaves this one, whose network Android cuts otherwise.
            KeepRunning.need(this.appContext, KeepRunning.Need.NETWORK);
            new Thread(() -> {
                boolean signedIn = false;
                try {
                    signedIn = signIn.run();
                } finally {
                    finishSession(signedIn);
                }
            }, "steam sign-in").start();
        }

        private UiState snapshot(boolean clearPassword) {
            return new UiState(qrMode, qrWaiting, qrScanned, link, confirming, guard, guardHint, asking, problemText,
                clearPassword);
        }

        UiState attach(SteamSignInActivity page) {
            synchronized (ACTIVE_LOCK) {
                attached = page;
                return snapshot(false);
            }
        }

        void detach(SteamSignInActivity page) {
            synchronized (ACTIVE_LOCK) {
                if (attached == page) {
                    attached = null;
                }
            }
        }

        void cancel() {
            boolean shouldStopKeepRunning;
            synchronized (ACTIVE_LOCK) {
                shouldStopKeepRunning = !cancelled && !finished && active == this;
                cancelled = true;
                finished = true;
                attached = null;
                if (active == this) {
                    active = null;
                }
            }
            if (shouldStopKeepRunning) {
                onMain(() -> {
                    if (!hasActiveSignIn()) {
                        KeepRunning.need(appContext, KeepRunning.Need.NOTHING);
                    }
                });
            }
            signIn.end();
        }

        void submitPassword(byte[] nameBytes, byte[] passwordBytes) {
            synchronized (ACTIVE_LOCK) {
                problemText = 0;
                asking = true;
            }
            signIn.password(nameBytes, passwordBytes);
            push(false);
        }

        void submitCode(String guardCode) {
            synchronized (ACTIVE_LOCK) {
                problemText = 0;
                asking = true;
            }
            signIn.code(guardCode);
            push(false);
        }

        void startQr() {
            synchronized (ACTIVE_LOCK) {
                qrMode = true;
                confirming = false;
                qrWaiting = true;
                qrScanned = false;
                problemText = 0;
                link = null;
            }
            signIn.newQr();
            push(false);
        }

        void backToPassword() {
            synchronized (ACTIVE_LOCK) {
                qrMode = false;
                qrWaiting = false;
                qrScanned = false;
                confirming = false;
                asking = false;
                link = null;
                problemText = 0;
            }
            signIn.cancelQr();
            push(false);
        }

        @Override
        public void qr(String shown) {
            synchronized (ACTIVE_LOCK) {
                link = shown;
                qrMode = true;
                qrWaiting = false;
                confirming = false;
                asking = false;
                if (shown == null) {
                    qrScanned = false;
                }
            }
            push(false);
        }

        @Override
        public void passwordForm() {
            synchronized (ACTIVE_LOCK) {
                qrMode = false;
                qrWaiting = false;
                qrScanned = false;
                confirming = false;
                asking = false;
                link = null;
            }
            push(false);
        }

        @Override
        public void qrScanned() {
            synchronized (ACTIVE_LOCK) {
                qrScanned = true;
            }
            push(false);
        }

        @Override
        public void confirm(int newGuard) {
            String hint = steam.guardHint();
            synchronized (ACTIVE_LOCK) {
                confirming = true;
                asking = false;
                link = null;
                problemText = 0;
                guard = newGuard;
                guardHint = hint != null ? hint : "";
            }
            push(false);
        }

        @Override
        public void problem(SteamDownload.Problem met) {
            Log.w(TAG, "signing in to Steam", steam.why());
            boolean clearPassword;
            synchronized (ACTIVE_LOCK) {
                asking = false;
                clearPassword = !confirming && met == SteamDownload.Problem.PASSWORD;
                if (met.text != 0) {
                    problemText = met.text;
                }
            }
            push(clearPassword);
        }

        private void push(boolean clearPassword) {
            SteamSignInActivity page;
            UiState state;
            synchronized (ACTIVE_LOCK) {
                if (finished || attached == null) {
                    return;
                }
                page = attached;
                state = snapshot(clearPassword);
            }
            page.deliver(state);
        }

        private void finishSession(boolean signedIn) {
            String account = signedIn ? steam.accountName() : "";
            SteamSignInActivity page;
            boolean wasCancelled;
            boolean handedOff = false;
            synchronized (ACTIVE_LOCK) {
                wasCancelled = cancelled;
                if (signedIn && !wasCancelled) {
                    // Publish pending result before clearing `active` so SetupActivity never sees a gap.
                    SteamDownload.setPending(steam, account);
                    handedOff = true;
                }
                finished = true;
                page = attached;
                attached = null;
                if (active == this) {
                    active = null;
                }
            }
            if (!handedOff) {
                // Closed only after signIn.run() exits, never while native code is active.
                steam.close();
            }
            if (wasCancelled) {
                return; // cancel() already handled KeepRunning; leave any newer sign-in alone.
            }
            String finalAccount = account;
            boolean finalHandedOff = handedOff;
            onMain(() -> {
                if (!hasActiveSignIn()) {
                    KeepRunning.need(appContext, KeepRunning.Need.NOTHING);
                }
                if (finalHandedOff && KeepRunning.inBackground()) {
                    KeepRunning.notifySteamSignedIn(appContext,
                        appContext.getString(R.string.steam_signed_in_title),
                        appContext.getString(R.string.steam_signed_in_text, finalAccount));
                }
                if (finalHandedOff && page != null) {
                    page.onSignInCompleted();
                }
            });
        }
    }

    static boolean hasActiveSignIn() {
        synchronized (ACTIVE_LOCK) {
            return active != null && !active.finished;
        }
    }

    static void cancelActiveSignIn() {
        ActiveSignIn toCancel;
        synchronized (ACTIVE_LOCK) {
            toCancel = active; // cancel() clears it, and lets go of the network only for the one that was active
        }
        if (toCancel != null) {
            toCancel.cancel();
        }
    }

    private static ActiveSignIn obtainActive(Context appContext) {
        synchronized (ACTIVE_LOCK) {
            if (active == null || active.finished) {
                active = new ActiveSignIn(appContext);
            }
            return active;
        }
    }

    private ActiveSignIn session;
    private EditText name;
    private EditText password;
    private EditText code;
    private Button go;
    private TextView problem;
    private String shownQrLink;
    private UiState uiState = new UiState(false, false, false, null, false, 0, "", false, 0, false);
    private boolean handedOff;
    private boolean cancelledByUser;
    private boolean autofillCommitted;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        if (SteamDownload.hasPending()) {
            finish(); // Steam accepted the sign-in while this page was being opened again: SetupActivity takes it
            return;
        }
        Window window = getWindow();
        if (window != null) {
            window.addFlags(WindowManager.LayoutParams.FLAG_SECURE);
            window.setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE
                | WindowManager.LayoutParams.SOFT_INPUT_STATE_HIDDEN);
        }
        try {
            session = obtainActive(getApplicationContext());
        } catch (UnsatisfiedLinkError e) {
            Toast.makeText(this, getString(R.string.download_failed, String.valueOf(e.getMessage())),
                Toast.LENGTH_LONG).show();
            finish();
            return;
        }
        setContentView(R.layout.dialog_steam);
        View backdrop = findViewById(R.id.steam_backdrop);
        View card = findViewById(R.id.steam_card);
        if (LauncherLook.isMetal(this)) {
            card.setBackground(MetalFrameDrawable.panel(this));
            View go = findViewById(R.id.steam_go);
            if (go != null) {
                go.setBackground(MetalFrameDrawable.primaryButton(this));
            }
            for (int id : new int[]{R.id.steam_cancel, R.id.steam_use_qr, R.id.steam_back,
                R.id.steam_new_code, R.id.steam_copy_link, R.id.steam_confirm_open}) {
                View v = findViewById(id);
                if (v != null) {
                    v.setBackground(MetalFrameDrawable.secondaryButton(this));
                }
            }
        }
        ViewGroup.LayoutParams cardParams = card.getLayoutParams();
        int shortSide = Math.min(getResources().getDisplayMetrics().widthPixels,
            getResources().getDisplayMetrics().heightPixels);
        cardParams.width = Math.min(shortSide - dp(32), dp(440));
        card.setLayoutParams(cardParams);
        ScrollView scroll = findViewById(R.id.steam_scroll);
        if (Build.VERSION.SDK_INT >= 30 && window != null) {
            window.setDecorFitsSystemWindows(false);
            backdrop.setOnApplyWindowInsetsListener((view, insets) -> {
                Insets bars = insets.getInsets(WindowInsets.Type.systemBars() | WindowInsets.Type.displayCutout());
                int imeBottom = insets.getInsets(WindowInsets.Type.ime()).bottom;
                int pad = dp(16);
                int bottom = Math.max(bars.bottom, imeBottom) + (imeBottom > 0 ? dp(10) : pad);
                view.setPadding(bars.left + pad, bars.top + pad, bars.right + pad, bottom);
                if (imeBottom > 0) {
                    View focused = getCurrentFocus();
                    if (focused != null) {
                        scroll.post(() -> focused.requestRectangleOnScreen(
                            new Rect(0, 0, focused.getWidth(), focused.getHeight()), false));
                    }
                }
                return insets;
            });
        }
        name = findViewById(R.id.steam_name);
        password = findViewById(R.id.steam_password);
        code = findViewById(R.id.steam_code);
        go = findViewById(R.id.steam_go);
        problem = findViewById(R.id.steam_problem);
        TextWatcher typed = new TextWatcher() {
            @Override
            public void beforeTextChanged(CharSequence s, int start, int count, int after) {}

            @Override
            public void onTextChanged(CharSequence s, int start, int before, int count) {}

            @Override
            public void afterTextChanged(Editable s) {
                updateButtons();
            }
        };
        for (EditText field : new EditText[] {name, password, code}) {
            field.addTextChangedListener(typed);
            field.setOnFocusChangeListener((view, hasFocus) -> {
                if (hasFocus) {
                    scroll.post(() -> view.requestRectangleOnScreen(
                        new Rect(0, 0, view.getWidth(), view.getHeight()), false));
                }
            });
        }
        password.setOnEditorActionListener((view, actionId, event) -> done(actionId));
        code.setOnEditorActionListener((view, actionId, event) -> done(actionId));
        go.setOnClickListener(view -> go());
        findViewById(R.id.steam_use_qr).setOnClickListener(view -> session.startQr());
        findViewById(R.id.steam_copy_link).setOnClickListener(view -> copyLink());
        findViewById(R.id.steam_confirm_open).setOnClickListener(view -> openSteamApp());
        findViewById(R.id.steam_new_code).setOnClickListener(view -> session.startQr());
        findViewById(R.id.steam_back).setOnClickListener(view -> session.backToPassword());
        findViewById(R.id.steam_cancel).setOnClickListener(view -> cancel());

        applyState(session.attach(this), null);
    }

    @Override
    protected void onResume() {
        super.onResume();
        KeepRunning.entered(this);
        if (handedOff || !hasActiveSignIn()) {
            finish();
        }
    }

    @Override
    protected void onPause() {
        super.onPause();
        KeepRunning.left(this);
    }

    @Override
    @SuppressWarnings("deprecation")
    public void onBackPressed() {
        cancel();
    }

    @Override
    protected void onDestroy() {
        if (session != null) {
            session.detach(this);
        }
        if (cancelledByUser) {
            if (session != null) {
                session.cancel();
            }
            cancelAutofill();
            forget();
        } else if (!handedOff) {
            // Transient destroy (e.g. launcher icon reopening singleTask SetupActivity): keep ActiveSignIn running.
            forget();
        }
        super.onDestroy();
    }

    private void cancel() {
        cancelledByUser = true;
        if (session != null) {
            session.cancel();
        }
        setResult(RESULT_CANCELED);
        finish();
    }

    private void onSignInCompleted() {
        if (handedOff || isFinishing() || isDestroyed()) {
            return;
        }
        handedOff = true;
        boolean saveCredentials = !uiState.qrMode() && !typed(name).isEmpty() && password.getText().length() > 0;
        if (saveCredentials) {
            // Commit right before finish() without clearing fields, so Android saves the real values.
            commitAutofill();
        } else {
            cancelAutofill();
            forget();
        }
        setResult(RESULT_OK);
        finish();
    }

    private void deliver(UiState state) {
        Bitmap qrBitmap = state.qrMode() && state.link() != null ? picture(state.link(), dp(QR_DP)) : null;
        runOnUiThread(() -> {
            if (!handedOff && !isFinishing() && !isDestroyed()) {
                applyState(state, qrBitmap);
            }
        });
    }

    private void applyState(UiState state, Bitmap preRenderedQr) {
        boolean enteredConfirm = state.confirming() && !uiState.confirming();
        uiState = state;
        if (state.clearPassword()) {
            password.setText("");
        }
        if (state.qrMode() && !state.confirming()) {
            ImageView image = findViewById(R.id.steam_qr);
            if (state.link() != null) {
                if (!state.link().equals(shownQrLink)) {
                    Bitmap qrBitmap = preRenderedQr != null ? preRenderedQr : picture(state.link(), dp(QR_DP));
                    image.setImageBitmap(qrBitmap);
                    shownQrLink = state.link();
                }
                image.setVisibility(View.VISIBLE);
            } else {
                shownQrLink = null;
                image.setImageBitmap(null);
                image.setVisibility(View.INVISIBLE);
            }
            findViewById(R.id.steam_qr_waiting).setVisibility(state.qrWaiting() ? View.VISIBLE : View.GONE);
            findViewById(R.id.steam_new_code).setVisibility(
                !state.qrWaiting() && state.link() == null ? View.VISIBLE : View.GONE);
            setQrHint(state.qrScanned() ? R.string.steam_qr_scanned : R.string.steam_qr_hint,
                state.qrScanned() ? R.color.good : R.color.muted);
        }
        if (state.confirming()) {
            String text = getString(how(state.guard()));
            boolean isMail = (state.guard() & (SteamDownload.GUARD_MAIL | SteamDownload.GUARD_MAIL_APPROVAL)) != 0;
            if (isMail && !state.guardHint().isEmpty()) {
                text += " (" + state.guardHint() + ")";
            }
            ((TextView) findViewById(R.id.steam_confirm_how)).setText(text);
            boolean wantsCode = (state.guard() & SteamDownload.GUARD_CODE) != 0;
            boolean usesApp = (state.guard() & SteamDownload.GUARD_APPROVAL) != 0
                || (wantsCode && (state.guard() & SteamDownload.GUARD_MAIL) == 0);
            findViewById(R.id.steam_confirm_open).setVisibility(usesApp ? View.VISIBLE : View.GONE);
            code.setVisibility(wantsCode ? View.VISIBLE : View.GONE);
            if (enteredConfirm) {
                code.setText("");
                if (wantsCode) {
                    code.requestFocus();
                }
            }
        }
        if (state.problemText() != 0) {
            say(state.problemText());
        } else {
            problem.setVisibility(View.GONE);
        }
        updateButtons();
    }

    private void setQrHint(int text, int color) {
        TextView hint = findViewById(R.id.steam_qr_hint);
        hint.setText(text);
        hint.setTextColor(getColor(color));
    }

    /**
     * What the player does for a sign-in with the GUARD_ bits `guard`.
     */
    static int how(int guard) {
        boolean app = (guard & SteamDownload.GUARD_APPROVAL) != 0;
        if ((guard & SteamDownload.GUARD_CODE) == 0) {
            return app ? R.string.steam_confirm_app : R.string.steam_confirm_other;
        }
        if ((guard & SteamDownload.GUARD_MAIL) != 0) {
            return R.string.steam_confirm_mail;
        }
        return app ? R.string.steam_confirm_app_or_code : R.string.steam_confirm_code;
    }

    private void say(int text) {
        problem.setText(text);
        problem.setVisibility(View.VISIBLE);
    }

    private void updateButtons() {
        boolean qrMode = uiState.qrMode();
        boolean confirming = uiState.confirming();
        show(R.id.steam_password_panel, !qrMode && !confirming);
        show(R.id.steam_qr_panel, qrMode && !confirming);
        show(R.id.steam_confirm, confirming);
        show(R.id.steam_use_qr, !qrMode && !confirming);
        show(R.id.steam_back, qrMode || confirming);
        go.setText(confirming ? R.string.steam_code_send : R.string.steam_sign_in);
        go.setVisibility(qrMode || (confirming && code.getVisibility() != View.VISIBLE) ? View.GONE : View.VISIBLE);
        go.setEnabled(!uiState.asking() && (confirming ? !typed(code).isEmpty()
            : !typed(name).isEmpty() && password.getText().length() > 0));
        findViewById(R.id.steam_copy_link).setEnabled(uiState.link() != null);
    }

    private void show(int view, boolean shown) {
        findViewById(view).setVisibility(shown ? View.VISIBLE : View.GONE);
    }

    private static String typed(EditText field) {
        return field.getText().toString().trim();
    }

    private boolean done(int actionId) {
        if (actionId != EditorInfo.IME_ACTION_DONE) {
            return false;
        }
        if (go.isEnabled()) {
            go();
        }
        return true;
    }

    private void go() {
        if (uiState.confirming()) {
            String guardCode = typed(code);
            code.setText("");
            session.submitCode(guardCode);
        } else {
            // Keep the password in the field until Steam accepts it so AutofillManager.commit() sees the real value.
            session.submitPassword(typed(name).getBytes(StandardCharsets.UTF_8), utf8(password.getText()));
        }
    }

    private void copyLink() {
        if (uiState.link() == null) {
            return;
        }
        ClipboardManager clipboard = getSystemService(ClipboardManager.class);
        if (clipboard != null) {
            clipboard.setPrimaryClip(ClipData.newPlainText("Steam QR", uiState.link()));
            Toast.makeText(this, R.string.steam_link_copied, Toast.LENGTH_SHORT).show();
        }
    }

    /**
     * Tells Android Autofill the credentials were accepted before the form is hidden or cleared.
     */
    private void commitAutofill() {
        if (autofillCommitted || typed(name).isEmpty() || password.getText().length() == 0) {
            return;
        }
        autofillCommitted = true;
        AutofillManager autofill = getSystemService(AutofillManager.class);
        if (autofill != null && autofill.isEnabled()) {
            autofill.commit();
        }
    }

    /**
     * Cancels the Autofill session so abandoned sign-ins are never offered for saving.
     */
    private void cancelAutofill() {
        if (autofillCommitted) {
            return;
        }
        AutofillManager autofill = getSystemService(AutofillManager.class);
        if (autofill != null && autofill.isEnabled()) {
            autofill.cancel();
        }
    }

    /**
     * Opens Steam's app normally (no s.team/q link) so the player can approve the prompt or read the Guard code.
     */
    private void openSteamApp() {
        Intent launch = getPackageManager().getLaunchIntentForPackage(STEAM_APP);
        if (launch == null) {
            say(R.string.steam_no_app);
            return;
        }
        try {
            startActivity(launch);
        } catch (ActivityNotFoundException none) {
            say(R.string.steam_no_app);
        }
    }

    /**
     * `text` as UTF-8, with no copy of it left behind.
     */
    static byte[] utf8(CharSequence text) {
        CharBuffer chars = CharBuffer.allocate(text.length());
        for (int i = 0; i < text.length(); i++) {
            chars.put(i, text.charAt(i));
        }
        ByteBuffer encoded = StandardCharsets.UTF_8.encode(chars);
        byte[] bytes = new byte[encoded.remaining()];
        encoded.get(bytes);
        Arrays.fill(encoded.array(), (byte) 0);
        Arrays.fill(chars.array(), '\0');
        return bytes;
    }

    private void forget() {
        for (EditText field : new EditText[] {name, password, code}) {
            if (field != null) {
                field.setText("");
            }
        }
    }

    /**
     * `text` as a QR code of `size` pixels, black on white with its quiet edge; null when it is too long for one.
     */
    private static Bitmap picture(String text, int size) {
        BitMatrix code;
        try {
            code = new QRCodeWriter().encode(text, BarcodeFormat.QR_CODE, size, size, Map.of(EncodeHintType.MARGIN, 4));
        } catch (WriterException e) {
            return null;
        }
        int width = code.getWidth();
        int[] pixels = new int[width * code.getHeight()];
        for (int i = 0; i < pixels.length; i++) {
            pixels[i] = code.get(i % width, i / width) ? Color.BLACK : Color.WHITE;
        }
        return Bitmap.createBitmap(pixels, width, code.getHeight(), Bitmap.Config.ARGB_8888);
    }

    private int dp(int units) {
        return Math.round(units * getResources().getDisplayMetrics().density);
    }
}
