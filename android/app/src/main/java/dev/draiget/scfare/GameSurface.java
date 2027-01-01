package dev.draiget.scfare;

import android.content.Context;
import android.util.Log;
import android.view.MotionEvent;
import android.view.Surface;
import android.view.SurfaceHolder;
import android.view.View;

import org.libsdl.app.SDLSurface;

/**
 * SDL's surface, which tells the engine's touch layer (src/platform/sdl/TouchSdl.h) two things SDL's touch events do not:
 * that a move's fingers have all arrived, as SDL gives each finger of a move as an event of its own, and that a lift is a
 * palm the system took back, which SDL gives as a plain lift.
 */
final class GameSurface extends SDLSurface {
    private static final String TAG = "scfa";
    // On the UI thread alone.
    private static boolean frameRateErrorTold;

    GameSurface(Context context) {
        super(context);
    }

    /**
     * Tells Android the frame rate the game keeps to, 0 for none. On the UI thread, as all of the surface's changes.
     */
    void wantFrameRate(float framesPerSecond) {
        tellFrameRate(getHolder(), framesPerSecond);
    }

    @Override
    public void surfaceCreated(SurfaceHolder holder) {
        super.surfaceCreated(holder);
        // A new surface knows of no rate: tell it the wanted one, 0 once the match is over.
        float framesPerSecond = getContext() instanceof GameActivity activity ? activity.wantedFrameRate() : 0.0f;
        tellFrameRate(holder, framesPerSecond);
    }

    private void tellFrameRate(SurfaceHolder holder, float framesPerSecond) {
        Surface surface = holder.getSurface();
        if (surface == null || !surface.isValid()) {
            return;
        }
        try {
            surface.setFrameRate(framesPerSecond, Surface.FRAME_RATE_COMPATIBILITY_DEFAULT);
        } catch (RuntimeException e) { // the rate is only a wish: no answer of Android to it ends the game
            if (!frameRateErrorTold) {
                frameRateErrorTold = true;
                Log.w(TAG, "couldn't tell Android a frame rate of " + framesPerSecond + " a second", e);
            }
        }
    }

    @Override
    public boolean onTouch(View view, MotionEvent event) {
        int action = event.getActionMasked();
        // Before SDL's lift, so the layer knows the lift for a palm when it comes.
        if (action == MotionEvent.ACTION_POINTER_UP && (event.getFlags() & MotionEvent.FLAG_CANCELED) != 0) {
            palm(event.getPointerId(event.getActionIndex()));
        }
        boolean taken = super.onTouch(view, event);
        if (action == MotionEvent.ACTION_MOVE) {
            moveDone();
        }
        return taken;
    }

    /**
     * The move's fingers are all in SDL's queue (WindowSdlPosix.cpp).
     */
    private static native void moveDone();

    /**
     * Android's pointer `pointerId` was a palm (WindowSdlPosix.cpp).
     */
    private static native void palm(int pointerId);
}
