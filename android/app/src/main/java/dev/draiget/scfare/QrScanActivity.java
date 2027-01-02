package dev.draiget.scfare;

import android.Manifest;
import android.app.Activity;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.graphics.ImageFormat;
import android.graphics.Insets;
import android.graphics.Matrix;
import android.graphics.RectF;
import android.graphics.SurfaceTexture;
import android.hardware.camera2.CameraAccessException;
import android.hardware.camera2.CameraCaptureSession;
import android.hardware.camera2.CameraCharacteristics;
import android.hardware.camera2.CameraDevice;
import android.hardware.camera2.CameraManager;
import android.hardware.camera2.CaptureRequest;
import android.hardware.camera2.params.StreamConfigurationMap;
import android.hardware.display.DisplayManager;
import android.media.Image;
import android.media.ImageReader;
import android.os.Bundle;
import android.os.Handler;
import android.os.HandlerThread;
import android.os.Looper;
import android.os.SystemClock;
import android.util.Size;
import android.view.Display;
import android.view.Surface;
import android.view.TextureView;
import android.view.View;
import android.view.WindowInsets;
import android.view.WindowManager;
import android.widget.TextView;
import android.widget.Toast;

import com.google.zxing.BarcodeFormat;
import com.google.zxing.BinaryBitmap;
import com.google.zxing.DecodeHintType;
import com.google.zxing.PlanarYUVLuminanceSource;
import com.google.zxing.ReaderException;
import com.google.zxing.Result;
import com.google.zxing.common.GlobalHistogramBinarizer;
import com.google.zxing.common.HybridBinarizer;
import com.google.zxing.qrcode.QRCodeReader;

import java.nio.ByteBuffer;
import java.util.Arrays;
import java.util.Collections;
import java.util.EnumMap;
import java.util.Map;
import java.util.concurrent.atomic.AtomicBoolean;

/**
 * Lightweight in-app QR scanner backed by Camera2 and pure-Java ZXing (`com.google.zxing:core`). Returns the parsed
 * share endpoint and 6-digit PIN directly to SetupActivity so transfers never bounce through a browser or lose the
 * selected shared data folder.
 */
public class QrScanActivity extends Activity {
    static final String EXTRA_HOST = "host";
    static final String EXTRA_PORT = "port";
    static final String EXTRA_PIN = "pin";

    private static final int REQ_CAMERA = 1;
    private static final long DECODE_INTERVAL_MS = 150L;

    private final Object cameraLock = new Object();
    private final AtomicBoolean decoded = new AtomicBoolean();
    private final QRCodeReader qrReader = new QRCodeReader();
    private final Map<DecodeHintType, Object> decodeHints = createHints();

    private TextureView preview;
    private TextView hintView;
    private DisplayManager displayManager;
    private boolean displayListenerRegistered;

    private HandlerThread cameraThread;
    private Handler cameraHandler;
    private CameraDevice cameraDevice;
    private CameraCaptureSession captureSession;
    private Surface previewSurface;
    private ImageReader imageReader;
    private Size previewSize;
    private Size analysisSize;
    private String cameraId;
    private boolean closing;
    private boolean requestingPermission;
    private boolean useGlobalBinarizer;
    private long lastDecodeAt;
    private long lastMessageAt;
    private byte[] lumaBuffer;

    private final Runnable resetHint = () -> {
        if (hintView != null && !isFinishing() && !isDestroyed()) {
            hintView.setText(R.string.qr_scan_hint);
            hintView.setTextColor(getColor(R.color.muted));
        }
    };

    private final DisplayManager.DisplayListener displayListener = new DisplayManager.DisplayListener() {
        @Override
        public void onDisplayAdded(int displayId) {}

        @Override
        public void onDisplayRemoved(int displayId) {}

        @Override
        public void onDisplayChanged(int displayId) {
            if (preview != null && preview.isAvailable()) {
                configureTransform(preview.getWidth(), preview.getHeight());
            }
        }
    };

    private final TextureView.SurfaceTextureListener surfaceListener = new TextureView.SurfaceTextureListener() {
        @Override
        public void onSurfaceTextureAvailable(SurfaceTexture surface, int width, int height) {
            openCameraIfReady(width, height);
        }

        @Override
        public void onSurfaceTextureSizeChanged(SurfaceTexture surface, int width, int height) {
            configureTransform(width, height);
        }

        @Override
        public boolean onSurfaceTextureDestroyed(SurfaceTexture surface) {
            closeCamera();
            return true;
        }

        @Override
        public void onSurfaceTextureUpdated(SurfaceTexture surface) {}
    };

    private static Map<DecodeHintType, Object> createHints() {
        Map<DecodeHintType, Object> hints = new EnumMap<>(DecodeHintType.class);
        hints.put(DecodeHintType.POSSIBLE_FORMATS, Collections.singletonList(BarcodeFormat.QR_CODE));
        hints.put(DecodeHintType.CHARACTER_SET, "UTF-8");
        return hints;
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        setContentView(R.layout.activity_qr_scan);
        if (LauncherLook.isMetal(this)) {
            MetalFrameDrawable.applyTree(this, getWindow().getDecorView());
        }

        preview = findViewById(R.id.qr_preview);
        hintView = findViewById(R.id.qr_hint);
        displayManager = getSystemService(DisplayManager.class);
        findViewById(R.id.qr_cancel).setOnClickListener(view -> finish());
        clearOfSystemBars();
    }

    private void clearOfSystemBars() {
        View bar = findViewById(R.id.qr_bar);
        View viewport = findViewById(R.id.qr_viewport);
        int barLeft = bar.getPaddingLeft();
        int barTop = bar.getPaddingTop();
        int barRight = bar.getPaddingRight();
        int barBottom = bar.getPaddingBottom();
        int vpLeft = viewport.getPaddingLeft();
        int vpTop = viewport.getPaddingTop();
        int vpRight = viewport.getPaddingRight();
        int vpBottom = viewport.getPaddingBottom();
        findViewById(android.R.id.content).setOnApplyWindowInsetsListener((view, insets) -> {
            Insets clear = insets.getInsets(WindowInsets.Type.systemBars() | WindowInsets.Type.displayCutout());
            int side = Math.max(clear.left, clear.right);
            bar.setPadding(barLeft + clear.left, barTop + clear.top, barRight + clear.right, barBottom);
            viewport.setPadding(vpLeft + side, vpTop, vpRight + side, vpBottom + clear.bottom);
            return WindowInsets.CONSUMED;
        });
    }

    @Override
    protected void onResume() {
        super.onResume();
        if (decoded.get()) {
            return;
        }
        synchronized (cameraLock) {
            closing = false;
        }
        startCameraThread();
        if (displayManager != null && !displayListenerRegistered) {
            displayManager.registerDisplayListener(displayListener, null);
            displayListenerRegistered = true;
        }
        if (checkSelfPermission(Manifest.permission.CAMERA) != PackageManager.PERMISSION_GRANTED) {
            if (!requestingPermission) {
                requestingPermission = true;
                requestPermissions(new String[] {Manifest.permission.CAMERA}, REQ_CAMERA);
            }
            return;
        }
        if (preview.isAvailable()) {
            openCameraIfReady(preview.getWidth(), preview.getHeight());
        } else {
            preview.setSurfaceTextureListener(surfaceListener);
        }
    }

    @Override
    protected void onPause() {
        if (hintView != null) {
            hintView.removeCallbacks(resetHint);
        }
        if (displayManager != null && displayListenerRegistered) {
            displayManager.unregisterDisplayListener(displayListener);
            displayListenerRegistered = false;
        }
        closeCamera();
        stopCameraThread();
        super.onPause();
    }

    @Override
    public void onRequestPermissionsResult(int requestCode, String[] permissions, int[] grantResults) {
        super.onRequestPermissionsResult(requestCode, permissions, grantResults);
        if (requestCode != REQ_CAMERA) {
            return;
        }
        requestingPermission = false;
        if (grantResults.length > 0 && grantResults[0] == PackageManager.PERMISSION_GRANTED) {
            if (preview.isAvailable()) {
                openCameraIfReady(preview.getWidth(), preview.getHeight());
            } else {
                preview.setSurfaceTextureListener(surfaceListener);
            }
        } else {
            Toast.makeText(this, R.string.qr_camera_permission, Toast.LENGTH_LONG).show();
            finish();
        }
    }

    private void startCameraThread() {
        synchronized (cameraLock) {
            if (cameraThread != null) {
                return;
            }
            cameraThread = new HandlerThread("qr-camera");
            cameraThread.start();
            cameraHandler = new Handler(cameraThread.getLooper());
        }
    }

    private void stopCameraThread() {
        HandlerThread thread;
        synchronized (cameraLock) {
            thread = cameraThread;
            cameraThread = null;
            cameraHandler = null;
        }
        if (thread != null) {
            thread.quitSafely();
            try {
                thread.join(500);
            } catch (InterruptedException e) {
                Thread.currentThread().interrupt();
            }
        }
    }

    private void openCameraIfReady(int viewWidth, int viewHeight) {
        if (viewWidth <= 0 || viewHeight <= 0 || decoded.get()) {
            return;
        }
        if (checkSelfPermission(Manifest.permission.CAMERA) != PackageManager.PERMISSION_GRANTED) {
            return;
        }
        CameraManager manager = getSystemService(CameraManager.class);
        if (manager == null) {
            failCamera();
            return;
        }
        Handler handler;
        synchronized (cameraLock) {
            if (closing || cameraDevice != null) {
                return;
            }
            handler = cameraHandler;
        }
        if (handler == null) {
            return;
        }
        try {
            CameraCharacteristics chars = pickCamera(manager);
            if (chars == null || cameraId == null) {
                failCamera();
                return;
            }
            StreamConfigurationMap map = chars.get(CameraCharacteristics.SCALER_STREAM_CONFIGURATION_MAP);
            if (map == null) {
                failCamera();
                return;
            }
            Size[] previewSizes = map.getOutputSizes(SurfaceTexture.class);
            Size[] yuvSizes = map.getOutputSizes(ImageFormat.YUV_420_888);
            if (previewSizes == null || previewSizes.length == 0 || yuvSizes == null || yuvSizes.length == 0) {
                failCamera();
                return;
            }
            previewSize = choosePreviewSize(previewSizes, viewWidth, viewHeight);
            analysisSize = chooseAnalysisSize(yuvSizes);
            configureTransform(viewWidth, viewHeight);

            int[] afModes = chars.get(CameraCharacteristics.CONTROL_AF_AVAILABLE_MODES);
            boolean hasContinuousAf = false;
            if (afModes != null) {
                for (int mode : afModes) {
                    if (mode == CaptureRequest.CONTROL_AF_MODE_CONTINUOUS_PICTURE) {
                        hasContinuousAf = true;
                        break;
                    }
                }
            }
            boolean continuousAf = hasContinuousAf;

            synchronized (cameraLock) {
                if (closing || cameraDevice != null) {
                    return;
                }
                imageReader = ImageReader.newInstance(
                    analysisSize.getWidth(), analysisSize.getHeight(), ImageFormat.YUV_420_888, 2);
                imageReader.setOnImageAvailableListener(this::onImageAvailable, handler);
            }

            manager.openCamera(cameraId, new CameraDevice.StateCallback() {
                @Override
                public void onOpened(CameraDevice camera) {
                    synchronized (cameraLock) {
                        if (closing) {
                            camera.close();
                            return;
                        }
                        cameraDevice = camera;
                    }
                    startSession(camera, continuousAf);
                }

                @Override
                public void onDisconnected(CameraDevice camera) {
                    synchronized (cameraLock) {
                        if (cameraDevice == camera) {
                            cameraDevice = null;
                        }
                    }
                    camera.close();
                }

                @Override
                public void onError(CameraDevice camera, int error) {
                    synchronized (cameraLock) {
                        if (cameraDevice == camera) {
                            cameraDevice = null;
                        }
                    }
                    camera.close();
                    runOnUiThread(() -> failCamera());
                }
            }, handler);
        } catch (CameraAccessException | SecurityException | IllegalArgumentException e) {
            failCamera();
        }
    }

    private void startSession(CameraDevice camera, boolean continuousAf) {
        SurfaceTexture texture = preview.getSurfaceTexture();
        Handler handler;
        ImageReader reader;
        synchronized (cameraLock) {
            if (closing || cameraDevice != camera || imageReader == null) {
                return;
            }
            handler = cameraHandler;
            reader = imageReader;
        }
        if (texture == null || handler == null) {
            return;
        }
        texture.setDefaultBufferSize(previewSize.getWidth(), previewSize.getHeight());
        Surface newPreviewSurface = new Surface(texture);
        Surface oldPreviewSurface;
        synchronized (cameraLock) {
            if (closing || cameraDevice != camera || imageReader == null) {
                newPreviewSurface.release();
                return;
            }
            oldPreviewSurface = previewSurface;
            previewSurface = newPreviewSurface;
        }
        if (oldPreviewSurface != null) {
            oldPreviewSurface.release();
        }
        Surface analysisSurface = reader.getSurface();
        try {
            CaptureRequest.Builder builder = camera.createCaptureRequest(CameraDevice.TEMPLATE_PREVIEW);
            builder.addTarget(newPreviewSurface);
            builder.addTarget(analysisSurface);
            if (continuousAf) {
                builder.set(CaptureRequest.CONTROL_AF_MODE, CaptureRequest.CONTROL_AF_MODE_CONTINUOUS_PICTURE);
            }
            camera.createCaptureSession(Arrays.asList(newPreviewSurface, analysisSurface),
                new CameraCaptureSession.StateCallback() {
                    @Override
                    public void onConfigured(CameraCaptureSession session) {
                        synchronized (cameraLock) {
                            if (closing || cameraDevice != camera) {
                                session.close();
                                return;
                            }
                            captureSession = session;
                        }
                        try {
                            session.setRepeatingRequest(builder.build(), null, handler);
                        } catch (CameraAccessException | IllegalStateException e) {
                            runOnUiThread(() -> failCamera());
                        }
                    }

                    @Override
                    public void onConfigureFailed(CameraCaptureSession session) {
                        runOnUiThread(() -> failCamera());
                    }
                }, handler);
        } catch (CameraAccessException | IllegalStateException e) {
            runOnUiThread(this::failCamera);
        }
    }

    private void onImageAvailable(ImageReader reader) {
        synchronized (cameraLock) {
            if (closing || reader != imageReader) {
                return;
            }
        }
        Image image = reader.acquireLatestImage();
        if (image == null) {
            return;
        }
        try {
            if (decoded.get()) {
                return;
            }
            long now = SystemClock.uptimeMillis();
            if (now - lastDecodeAt < DECODE_INTERVAL_MS) {
                return;
            }
            lastDecodeAt = now;

            Image.Plane yPlane = image.getPlanes()[0];
            int width = image.getWidth();
            int height = image.getHeight();
            int rowStride = yPlane.getRowStride();
            int pixelStride = yPlane.getPixelStride();
            ByteBuffer buffer = yPlane.getBuffer();
            int needed = width * height;
            if (lumaBuffer == null || lumaBuffer.length != needed) {
                lumaBuffer = new byte[needed];
            }
            if (pixelStride == 1 && rowStride == width) {
                buffer.get(lumaBuffer, 0, needed);
            } else {
                int pos = buffer.position();
                for (int y = 0; y < height; y++) {
                    int rowOffset = pos + y * rowStride;
                    int dstOffset = y * width;
                    if (pixelStride == 1) {
                        buffer.position(rowOffset);
                        buffer.get(lumaBuffer, dstOffset, width);
                    } else {
                        for (int x = 0; x < width; x++) {
                            lumaBuffer[dstOffset + x] = buffer.get(rowOffset + x * pixelStride);
                        }
                    }
                }
            }

            PlanarYUVLuminanceSource source = new PlanarYUVLuminanceSource(
                lumaBuffer, width, height, 0, 0, width, height, false);
            useGlobalBinarizer = !useGlobalBinarizer;
            BinaryBitmap bitmap = new BinaryBitmap(
                useGlobalBinarizer ? new GlobalHistogramBinarizer(source) : new HybridBinarizer(source));
            Result result;
            try {
                result = qrReader.decode(bitmap, decodeHints);
            } catch (ReaderException e) {
                return;
            } finally {
                qrReader.reset();
            }
            handleQrText(result.getText());
        } catch (IllegalStateException e) {
            // ImageReader closed concurrently during pause.
        } finally {
            image.close();
        }
    }

    private void handleQrText(String text) {
        PcShare.QrTarget target = PcShare.parseQr(text);
        if (target == null) {
            showTransientHint(R.string.qr_not_scfa, R.color.bad);
            return;
        }
        if (target.apkOnly) {
            showTransientHint(R.string.qr_apk_only, R.color.bad);
            return;
        }
        if (decoded.compareAndSet(false, true)) {
            Intent data = new Intent()
                .putExtra(EXTRA_HOST, target.host)
                .putExtra(EXTRA_PORT, target.port)
                .putExtra(EXTRA_PIN, target.pin);
            runOnUiThread(() -> {
                setResult(RESULT_OK, data);
                finish();
            });
        }
    }

    private void showTransientHint(int textRes, int colorRes) {
        long now = SystemClock.uptimeMillis();
        if (now - lastMessageAt < 1_000L) {
            return;
        }
        lastMessageAt = now;
        runOnUiThread(() -> {
            if (!isFinishing() && !isDestroyed()) {
                hintView.removeCallbacks(resetHint);
                hintView.setText(textRes);
                hintView.setTextColor(getColor(colorRes));
                hintView.postDelayed(resetHint, 2_500L);
            }
        });
    }

    private void closeCamera() {
        CameraCaptureSession session;
        CameraDevice camera;
        Surface surface;
        ImageReader reader;
        Handler handler;
        synchronized (cameraLock) {
            closing = true;
            session = captureSession;
            captureSession = null;
            camera = cameraDevice;
            cameraDevice = null;
            surface = previewSurface;
            previewSurface = null;
            reader = imageReader;
            imageReader = null;
            handler = cameraHandler;
        }
        if (session != null) {
            session.close();
        }
        if (camera != null) {
            camera.close();
        }
        if (surface != null) {
            surface.release();
        }
        if (reader != null) {
            if (handler != null && handler.getLooper() != Looper.myLooper()) {
                handler.post(reader::close);
            } else {
                reader.close();
            }
        }
    }

    private CameraCharacteristics pickCamera(CameraManager manager) throws CameraAccessException {
        String firstId = null;
        CameraCharacteristics firstChars = null;
        for (String id : manager.getCameraIdList()) {
            CameraCharacteristics chars = manager.getCameraCharacteristics(id);
            Integer facing = chars.get(CameraCharacteristics.LENS_FACING);
            if (facing != null && facing == CameraCharacteristics.LENS_FACING_BACK) {
                cameraId = id;
                return chars;
            }
            if (firstId == null) {
                firstId = id;
                firstChars = chars;
            }
        }
        cameraId = firstId;
        return firstChars;
    }

    private static Size choosePreviewSize(Size[] sizes, int viewWidth, int viewHeight) {
        double targetRatio = (double) Math.max(viewWidth, viewHeight) / Math.max(1, Math.min(viewWidth, viewHeight));
        Size best = sizes[0];
        double bestScore = Double.MAX_VALUE;
        for (Size size : sizes) {
            int w = size.getWidth();
            int h = size.getHeight();
            if (w > 1920 || h > 1080) {
                continue;
            }
            double ratio = (double) Math.max(w, h) / Math.max(1, Math.min(w, h));
            double ratioDiff = Math.abs(ratio - targetRatio);
            int targetArea = Math.min(viewWidth * viewHeight, 1280 * 720);
            double areaPenalty = Math.abs((w * h) - targetArea) / (double) Math.max(1, targetArea);
            double score = ratioDiff * 10.0 + areaPenalty;
            if (score < bestScore) {
                bestScore = score;
                best = size;
            }
        }
        return best;
    }

    private static Size chooseAnalysisSize(Size[] sizes) {
        Size best = sizes[0];
        int bestScore = Integer.MAX_VALUE;
        for (Size size : sizes) {
            int w = size.getWidth();
            int h = size.getHeight();
            boolean preferred = w >= 640 && w <= 1280 && h >= 480;
            int score = Math.abs(w - 960) + (preferred ? 0 : 100_000);
            if (score < bestScore) {
                bestScore = score;
                best = size;
            }
        }
        return best;
    }

    private void configureTransform(int viewWidth, int viewHeight) {
        if (preview == null || previewSize == null || viewWidth <= 0 || viewHeight <= 0) {
            return;
        }
        Display display = getDisplay();
        int rotation = display != null ? display.getRotation() : Surface.ROTATION_90;
        Matrix matrix = new Matrix();
        RectF viewRect = new RectF(0, 0, viewWidth, viewHeight);
        RectF bufferRect = new RectF(0, 0, previewSize.getHeight(), previewSize.getWidth());
        float centerX = viewRect.centerX();
        float centerY = viewRect.centerY();
        if (rotation == Surface.ROTATION_90 || rotation == Surface.ROTATION_270) {
            bufferRect.offset(centerX - bufferRect.centerX(), centerY - bufferRect.centerY());
            matrix.setRectToRect(viewRect, bufferRect, Matrix.ScaleToFit.FILL);
            float scale = Math.max(
                (float) viewHeight / previewSize.getHeight(),
                (float) viewWidth / previewSize.getWidth());
            matrix.postScale(scale, scale, centerX, centerY);
            matrix.postRotate(90f * (rotation - 2), centerX, centerY);
        } else if (rotation == Surface.ROTATION_180) {
            matrix.postRotate(180f, centerX, centerY);
        }
        runOnUiThread(() -> preview.setTransform(matrix));
    }

    private void failCamera() {
        if (!isFinishing() && !isDestroyed()) {
            Toast.makeText(this, R.string.qr_no_camera, Toast.LENGTH_LONG).show();
            finish();
        }
    }
}
