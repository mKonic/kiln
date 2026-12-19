package dev.kiln;

import android.content.Context;
import android.graphics.PixelFormat;
import android.os.Build;
import android.os.IBinder;
import android.view.AttachedSurfaceControl;
import android.view.Display;
import android.view.SurfaceControl;
import android.view.SurfaceControlViewHost;
import android.view.SurfaceControlViewHost.SurfacePackage;
import android.view.SurfaceView;

/**
 * Shows another window's content, a SurfacePackage, at an AndroidExternalSurface's element
 * (onChildSurfaceHost; ChildSurfaceHostController in Compose). A SurfaceView does it, for what only
 * the platform's own can: the package's focus and accessibility. Its holder in KilnInteropViews
 * places its surface.
 */
final class KilnChildSurface extends SurfaceView {
    private final KilnView owner;
    private final int id;
    private int zOrder = -1;
    private SurfacePackage current;
    // Before API 34 the SurfaceView can't let go of a package: an empty one takes its place.
    private SurfaceControlViewHost emptyHost;
    private SurfacePackage emptyPackage;

    KilnChildSurface(KilnView owner, int id) {
        super(owner.getContext());
        this.owner = owner;
        this.id = id;
        getHolder().setFormat(PixelFormat.TRANSLUCENT);   // no black behind the package
    }

    boolean isOnTop() { return zOrder == 2; }
    /** In kiln's surface: over the app's own buffer of the same z order, and under kiln's. */
    int layer() { return zOrder == 1 ? -1 : -3; }

    void configure(int zOrder, int fixedWidth, int fixedHeight) {
        if (this.zOrder != zOrder) {
            this.zOrder = zOrder;
            setZOrderOnTop(zOrder == 2);
            if (zOrder != 2) setZOrderMediaOverlay(zOrder == 1);
            owner.updateSurfaceMode();
        }
        if (fixedWidth > 0 && fixedHeight > 0) getHolder().setFixedSize(fixedWidth, fixedHeight);
        else getHolder().setSizeFromLayout();
    }

    @Override protected void onAttachedToWindow() {
        super.onAttachedToWindow();
        KilnNative.childSurfaceAttached(owner.windowId, id, true);
    }

    @Override protected void onDetachedFromWindow() {
        KilnNative.childSurfaceAttached(owner.windowId, id, false);
        releaseEmpty();
        super.onDetachedFromWindow();
    }

    @SuppressWarnings("deprecation") IBinder token() { return getHostToken(); }

    Display displayOrNull() { return isAttachedToWindow() ? getDisplay() : null; }

    Object transferToken() {
        if (Build.VERSION.SDK_INT < 35) return null;
        try {
            AttachedSurfaceControl root = getRootSurfaceControl();
            return root == null ? null : root.getInputTransferToken();
        } catch (IllegalStateException e) {
            return null;   // the window is going
        }
    }

    /** Shows `next` (null: nothing) and releases the one before. */
    void show(SurfacePackage next) {
        final SurfacePackage previous = current;
        if (previous == next) return;
        current = next;
        if (next == null) { clear(previous); return; }
        if (Build.VERSION.SDK_INT < 33) {
            // It only parents a new package once the one before has no surface: release an empty
            // one in between.
            releaseEmpty();
            if (previous != null) {
                showEmpty();
                releaseEmpty();
                previous.release();
            }
            setChildSurfacePackage(next);
        } else {
            setChildSurfacePackage(next);
            // It doesn't release the one before while it has no surface (in the background).
            if (previous != null) previous.release();
            releaseEmpty();
        }
    }

    private void clear(SurfacePackage p) {
        if (Build.VERSION.SDK_INT >= 34) {
            final SurfaceControl c = p.getSurfaceControl();   // null once released, whatever its annotation says
            final boolean valid = c != null && c.isValid();
            if (Build.VERSION.SDK_INT >= 36 && valid) { clearChildSurfacePackage(); return; }
            if (valid) new SurfaceControl.Transaction().reparent(c, null).apply();
        } else if (isAttachedToWindow()) {
            showEmpty();
        } else {
            releaseEmpty();
        }
        p.release();
    }

    private void showEmpty() {
        releaseEmpty();
        final Display display = getDisplay();
        if (display == null) return;
        final SurfaceControlViewHost host = new SurfaceControlViewHost(getContext(), display, token());
        final SurfacePackage p = host.getSurfacePackage();   // with no View set it takes no input
        if (p == null) { host.release(); return; }
        setChildSurfacePackage(p);
        emptyHost = host;
        emptyPackage = p;
    }

    private void releaseEmpty() {
        if (emptyPackage != null) emptyPackage.release();
        if (emptyHost != null) emptyHost.release();
        emptyPackage = null;
        emptyHost = null;
    }
}
