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

/**
 * Draws a chamfered (45-degree cut corners) Metal-look panel or button matching {@code look.lua}'s {@code PanelLayers}:
 * dark machined glass, dimmed light-tube rim, and an optional lit glow/wash.
 */
final class MetalFrameDrawable extends Drawable {
    static final int PAGE = 0xFF030608;
    static final int RAIL = 0xE004080A;
    static final int PANEL = 0xB304080A;
    static final int FIELD = 0xCC04080A;
    static final int RAISED = 0xBD04080A;
    static final int HOVER = 0x298ED3DE;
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
    private final int washColor;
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
        this.washColor = WASH;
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
        washPaint.setColor(washColor);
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
        if (path.isEmpty()) {
            rebuildPath(getBounds());
        }
        canvas.drawPath(path, fillPaint);
        if (lit) {
            canvas.save();
            canvas.clipPath(path);
            canvas.drawPath(path, washPaint);
            canvas.drawPath(path, glowPaint);
            canvas.restore();
        }
        canvas.drawPath(path, linePaint);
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
