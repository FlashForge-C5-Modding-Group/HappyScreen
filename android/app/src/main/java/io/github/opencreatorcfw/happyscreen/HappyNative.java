package io.github.opencreatorcfw.happyscreen;

import android.view.Surface;

/** JNI bridge to libhappyscreen.so (app/src/main/cpp/happy_android.cpp). */
final class HappyNative {
    static {
        System.loadLibrary("happyscreen");
    }

    private HappyNative() {}

    /** What the screen starts with; the files are described in happy_android.cpp. */
    static final class Start {
        final String filesDir, printerConfig, saved, host, thumbnails;
        final int port;

        Start(String filesDir, String printerConfig, String saved, String host, int port, String thumbnails) {
            this.filesDir = filesDir;
            this.printerConfig = printerConfig;
            this.saved = saved;
            this.host = host;
            this.port = port;
            this.thumbnails = thumbnails;
        }
    }

    /**
     * Hands the native side a surface to draw on. The first call starts
     * happyscreen for the given printer; later calls only swap the surface.
     */
    static native void surfaceChanged(Surface surface, int width, int height, String filesDir,
                                      String printerConfig, String saved, String host, int port,
                                      String thumbnails);

    static native void surfaceDestroyed();

    /** The native UI survives Activity recreation within the same process. */
    static native boolean isStarted();

    /** The display's current refresh rate; the UI redraws at up to this. */
    static native void setRefreshRate(float hz);

    static native void touch(int x, int y, boolean down);

    /** Who the native side asks to open the printer list (null when gone). */
    static native void setActivity(MainActivity activity);
}
