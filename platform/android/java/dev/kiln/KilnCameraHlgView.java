package dev.kiln;

import android.content.Context;
import android.hardware.display.DisplayManager;
import android.os.Build;
import android.view.Display;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.View;

/** A Camera2 display target, never sampled through Kiln's eight-bit UI texture. */
public final class KilnCameraHlgView extends SurfaceView implements SurfaceHolder.Callback, DisplayManager.DisplayListener {
    private final DisplayManager displays;
    private long handle, generation;
    private int width, height, rotation;
    private boolean provided, processed;

    public KilnCameraHlgView(Context context) {
        super(context);
        displays = context.getSystemService(DisplayManager.class);
        getHolder().addCallback(this);
    }

    static boolean supported(View view) {
        Display display = view.getDisplay();
        if (Build.VERSION.SDK_INT < 33 || display == null || !display.isValid()) return false;
        for (int type : display.getHdrCapabilities().getSupportedHdrTypes())
            if (type == Display.HdrCapabilities.HDR_TYPE_HLG) return true;
        return false;
    }

    public void bindCamera(long camera, int w, int h, int degrees, boolean processed) {
        boolean changed = handle != camera || width != w || height != h || this.processed != processed;
        if (changed) {
            withdraw();
            handle = camera;
            width = w;
            height = h;
            this.processed = processed;
        }
        if (changed || rotation != degrees) {
            rotation = degrees;
            if (w > 0 && h > 0) getHolder().setFixedSize(bufferWidth(), bufferHeight());
            requestLayout();
        }
        provide();
    }

    // Camera-direct SurfaceView gets a camera transform. A processed view instead expects
    // an already-upright output buffer, with width and height swapped for quarter turns.
    float uprightAspect() {
        if (width <= 0 || height <= 0) return 0;
        return rotation % 180 == 0 ? (float) width / height : (float) height / width;
    }

    private int bufferWidth() { return processed && rotation % 180 != 0 ? height : width; }
    private int bufferHeight() { return processed && rotation % 180 != 0 ? width : height; }

    private void provide() {
        if (handle == 0 || !isAttachedToWindow()) return;
        if (!supported(this)) {
            KilnCameraSurfaceSession.nativeHlgSurface(handle, provided ? generation : 0, null, -1, -1, rotation, processed);
            withdraw();
            handle = 0;
            return;
        }
        var holder = getHolder();
        if (provided || !holder.getSurface().isValid() || holder.getSurfaceFrame().width() != bufferWidth() ||
            holder.getSurfaceFrame().height() != bufferHeight()) return;
        generation = KilnCameraSurfaceSession.nativeHlgSurface(handle, 0, holder.getSurface(), bufferWidth(), bufferHeight(), rotation, processed);
        provided = generation != 0;
    }

    private void withdraw() {
        if (provided) KilnCameraSurfaceSession.nativeHlgSurface(handle, generation, null, 0, 0, rotation, processed);
        provided = false;
    }

    public void releaseCamera() { withdraw(); handle = 0; }
    @Override public void surfaceCreated(SurfaceHolder holder) { provide(); }
    @Override public void surfaceChanged(SurfaceHolder holder, int format, int w, int h) {
        if (w != bufferWidth() || h != bufferHeight()) withdraw();
        else provide();
    }
    @Override public void surfaceDestroyed(SurfaceHolder holder) { withdraw(); }
    @Override protected void onAttachedToWindow() {
        super.onAttachedToWindow();
        if (displays != null) displays.registerDisplayListener(this, getHandler());
        provide();
    }
    @Override protected void onDetachedFromWindow() {
        if (displays != null) displays.unregisterDisplayListener(this);
        withdraw();
        super.onDetachedFromWindow();
    }
    @Override public void onDisplayChanged(int id) { provide(); }
    @Override public void onDisplayRemoved(int id) { provide(); }
    @Override public void onDisplayAdded(int id) { }
}
