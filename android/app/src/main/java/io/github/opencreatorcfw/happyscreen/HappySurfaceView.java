package io.github.opencreatorcfw.happyscreen;

import android.annotation.SuppressLint;
import android.content.Context;
import android.view.MotionEvent;
import android.view.SurfaceHolder;
import android.view.SurfaceView;

/** The full-screen surface happyscreen renders into. */
@SuppressLint("ViewConstructor")
public class HappySurfaceView extends SurfaceView implements SurfaceHolder.Callback {
    private static HappySurfaceView shown;  // whose surface the native side has
    private final HappyNative.Start start;

    public HappySurfaceView(Context context, HappyNative.Start start) {
        super(context);
        this.start = start;
        getHolder().addCallback(this);
    }

    @Override
    public void surfaceCreated(SurfaceHolder holder) {}

    @Override
    public void surfaceChanged(SurfaceHolder holder, int format, int width, int height) {
        if (getDisplay() != null) {
            HappyNative.setRefreshRate(getDisplay().getRefreshRate());
        }
        shown = this;
        HappyNative.surfaceChanged(holder.getSurface(), width, height,
                start.filesDir, start.printerConfig, start.saved, start.host, start.port, start.thumbnails);
    }

    @Override
    public void surfaceDestroyed(SurfaceHolder holder) {
        // Android can start the next activity before it is done with the last
        if (shown == this) {
            shown = null;
            HappyNative.surfaceDestroyed();
        }
    }

    @SuppressLint("ClickableViewAccessibility")
    @Override
    public boolean onTouchEvent(MotionEvent event) {
        int action = event.getActionMasked();
        boolean down = action != MotionEvent.ACTION_UP && action != MotionEvent.ACTION_CANCEL;
        // LVGL here is single touch: follow the first finger
        HappyNative.touch((int) event.getX(0), (int) event.getY(0), down);
        return true;
    }
}
