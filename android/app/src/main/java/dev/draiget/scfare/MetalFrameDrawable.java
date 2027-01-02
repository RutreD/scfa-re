package dev.draiget.scfare;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.ColorFilter;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.PixelFormat;
import android.graphics.Rect;
import android.graphics.drawable.Drawable;
import android.graphics.drawable.StateListDrawable;
import android.view.View;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.EditText;
import android.widget.TextView;

/**
 * Draws chamfered (45-degree cut corners) Metal-look panels, buttons, rows, and inputs matching {@code look.lua}'s
 * {@code PanelLayers}: dark machined glass, dimmed light-tube rim, and an optional lit glow/wash.
 */
final class MetalFrameDrawable extends Drawable {
    static final int PAGE = 0xFF030608;
    static final int RAIL = 0xE004080A;
    static final int PANEL = 0xB304080A;
    static final int FIELD = 0xCC04080A;
    static final int RAISED = 0xBD04080A;
    static final int HOVER = 0x298ED3DE;
    static final int SELECTED = 0x338ED3DE;
    static final int LINE = 0x526A98A2;
    static final int LINE_STRONG = 0x9E6A98A2;
    static final int GLOW = 0xFF8ED3DE;
    static final int CORE = 0xC7F2FDFF;
    static final int WASH = 0x248ED3DE;
    static final int ACCENT_DEEP = 0x4D8ED3DE;
    static final int ACCENT_HOVER = 0x738ED3DE;
    static final int TEXT = 0xFFE9F1F3;

    private final float cutPx;
    private final float strokePx;
    private final float washPx;
    private final int fillColor;
    private final int lineColor;
    private final boolean lit;
    private final Paint fillPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint linePaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint glowPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint washPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Path path = new Path();

    MetalFrameDrawable(Context context, float cutDp, int fillColor, int lineColor, boolean lit) {
        float density = context.getResources().getDisplayMetrics().density;
        this.cutPx = cutDp * density;
        this.strokePx = Math.max(1f, density);
        this.washPx = 6f * density;
        this.fillColor = fillColor;
        this.lineColor = lineColor;
        this.lit = lit;

        fillPaint.setStyle(Paint.Style.FILL);
        fillPaint.setColor(fillColor);

        linePaint.setStyle(Paint.Style.STROKE);
        linePaint.setStrokeWidth(strokePx);
        linePaint.setColor(lit ? CORE : lineColor);

        glowPaint.setStyle(Paint.Style.STROKE);
        glowPaint.setStrokeWidth(strokePx * 3f);
        glowPaint.setColor(0x558ED3DE);

        washPaint.setStyle(Paint.Style.STROKE);
        washPaint.setStrokeWidth(washPx);
        washPaint.setColor(WASH);
    }

    static Drawable panel(Context context) {
        return new MetalFrameDrawable(context, 12f, PANEL, LINE_STRONG, true);
    }

    static Drawable row(Context context) {
        return new MetalFrameDrawable(context, 6f, FIELD, LINE, false);
    }

    static Drawable chip(Context context) {
        return new MetalFrameDrawable(context, 6f, PANEL, LINE, false);
    }

    static Drawable input(Context context) {
        StateListDrawable states = new StateListDrawable();
        states.addState(new int[]{android.R.attr.state_focused},
            new MetalFrameDrawable(context, 6f, FIELD, GLOW, true));
        states.addState(new int[]{},
            new MetalFrameDrawable(context, 6f, FIELD, LINE_STRONG, false));
        return states;
    }

    static Drawable pcItem(Context context) {
        StateListDrawable states = new StateListDrawable();
        states.addState(new int[]{android.R.attr.state_selected},
            new MetalFrameDrawable(context, 8f, SELECTED, GLOW, true));
        states.addState(new int[]{android.R.attr.state_pressed},
            new MetalFrameDrawable(context, 8f, HOVER, GLOW, true));
        states.addState(new int[]{},
            new MetalFrameDrawable(context, 8f, FIELD, LINE, false));
        return states;
    }

    static Drawable secondaryButton(Context context) {
        StateListDrawable states = new StateListDrawable();
        states.addState(new int[]{android.R.attr.state_pressed, android.R.attr.state_enabled},
            new MetalFrameDrawable(context, 7f, HOVER, GLOW, true));
        states.addState(new int[]{-android.R.attr.state_enabled},
            new MetalFrameDrawable(context, 7f, RAISED, LINE, false));
        states.addState(new int[]{},
            new MetalFrameDrawable(context, 7f, RAISED, LINE_STRONG, false));
        return states;
    }

    static Drawable primaryButton(Context context) {
        StateListDrawable states = new StateListDrawable();
        states.addState(new int[]{android.R.attr.state_pressed, android.R.attr.state_enabled},
            new MetalFrameDrawable(context, 7f, ACCENT_HOVER, GLOW, true));
        states.addState(new int[]{-android.R.attr.state_enabled},
            new MetalFrameDrawable(context, 7f, RAISED, LINE, false));
        states.addState(new int[]{},
            new MetalFrameDrawable(context, 7f, ACCENT_DEEP, GLOW, true));
        return states;
    }

    static Drawable ghostButton(Context context) {
        StateListDrawable states = new StateListDrawable();
        states.addState(new int[]{android.R.attr.state_pressed, android.R.attr.state_enabled},
            new MetalFrameDrawable(context, 5f, HOVER, LINE_STRONG, false));
        states.addState(new int[]{},
            new MetalFrameDrawable(context, 5f, 0x00000000, 0x00000000, false));
        return states;
    }

    /**
     * Styles panels, rows, chips, buttons, and inputs anywhere inside {@code root} with chamfered Metal drawables,
     * preserving every view's padding.
     */
    static void applyTree(Context context, View root) {
        if (context == null || root == null) {
            return;
        }
        walk(context, root);
    }

    private static void setKeepingPadding(View view, Drawable drawable) {
        int pl = view.getPaddingLeft();
        int pt = view.getPaddingTop();
        int pr = view.getPaddingRight();
        int pb = view.getPaddingBottom();
        view.setBackground(drawable);
        view.setPadding(pl, pt, pr, pb);
    }

    private static boolean isPrimaryButton(int id) {
        return id == R.id.play
            || id == R.id.steam_go
            || id == R.id.folder_dialog_primary
            || id == R.id.share_take;
    }

    private static boolean isGhostButton(int id) {
        return id == R.id.faf_update_inline
            || id == R.id.steam_sign_out
            || id == R.id.storage_change
            || id == R.id.verify_files
            || id == R.id.steam_use_qr
            || id == R.id.steam_back;
    }

    private static boolean isChip(int id) {
        return id == R.id.lang_toggle || id == R.id.steam_account_chip;
    }

    private static boolean isRow(int id) {
        return id == R.id.fa_file_row || id == R.id.faf_file_row;
    }

    private static boolean isPcItem(int id) {
        return id == R.id.storage_opt_app || id == R.id.storage_opt_custom;
    }

    private static boolean isPanel(int id) {
        return id == R.id.panel || id == R.id.steam_card;
    }

    private static void walk(Context context, View view) {
        int id = view.getId();
        if (isPanel(id)) {
            setKeepingPadding(view, panel(context));
        } else if (isRow(id)) {
            setKeepingPadding(view, row(context));
        } else if (isChip(id)) {
            setKeepingPadding(view, chip(context));
        } else if (isPcItem(id)) {
            setKeepingPadding(view, pcItem(context));
        } else if (view instanceof EditText) {
            setKeepingPadding(view, input(context));
        } else if (view instanceof Button) {
            if (isPrimaryButton(id)) {
                setKeepingPadding(view, primaryButton(context));
                ((TextView) view).setTextColor(TEXT);
            } else if (isGhostButton(id)) {
                setKeepingPadding(view, ghostButton(context));
            } else {
                setKeepingPadding(view, secondaryButton(context));
            }
        }

        if (view instanceof ViewGroup group) {
            for (int i = 0; i < group.getChildCount(); i++) {
                walk(context, group.getChildAt(i));
            }
        }
    }

    @Override
    protected void onBoundsChange(Rect bounds) {
        super.onBoundsChange(bounds);
        rebuildPath(bounds);
    }

    private void rebuildPath(Rect bounds) {
        float inset = strokePx * 0.5f;
        float l = bounds.left + inset;
        float t = bounds.top + inset;
        float r = bounds.right - inset;
        float b = bounds.bottom - inset;
        float c = Math.max(0f, Math.min(cutPx, Math.min(r - l, b - t) * 0.45f));
        path.reset();
        path.moveTo(l + c, t);
        path.lineTo(r - c, t);
        path.lineTo(r, t + c);
        path.lineTo(r, b - c);
        path.lineTo(r - c, b);
        path.lineTo(l + c, b);
        path.lineTo(l, b - c);
        path.lineTo(l, t + c);
        path.close();
    }

    @Override
    public void draw(Canvas canvas) {
        if (fillColor == 0 && lineColor == 0) {
            return;
        }
        if (path.isEmpty()) {
            rebuildPath(getBounds());
        }
        if (fillColor != 0) {
            canvas.drawPath(path, fillPaint);
        }
        if (lit) {
            canvas.save();
            canvas.clipPath(path);
            canvas.drawPath(path, washPaint);
            canvas.drawPath(path, glowPaint);
            canvas.restore();
        }
        if (lineColor != 0) {
            canvas.drawPath(path, linePaint);
        }
    }

    @Override
    public void setAlpha(int alpha) {
        fillPaint.setAlpha(alpha);
        linePaint.setAlpha(alpha);
        glowPaint.setAlpha(alpha);
        washPaint.setAlpha(alpha);
        invalidateSelf();
    }

    @Override
    public void setColorFilter(ColorFilter colorFilter) {
        fillPaint.setColorFilter(colorFilter);
        linePaint.setColorFilter(colorFilter);
        invalidateSelf();
    }

    @Override
    public int getOpacity() {
        return PixelFormat.TRANSLUCENT;
    }
}
