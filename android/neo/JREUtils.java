package net.kdt.pojavlaunch.utils;

import android.view.Surface;

public final class JREUtils {
    public static native void setupBridgeWindow(Surface surface);
    public static native void releaseBridgeWindow();
}
