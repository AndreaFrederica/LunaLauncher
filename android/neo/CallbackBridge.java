package org.lwjgl.glfw;

// JNI contract used by Amethyst's input_bridge_v3 in the Android VM.
public final class CallbackBridge {
    public static volatile boolean grabbed;
    public static volatile int windowWidth, windowHeight;
    public static volatile float dpi;
    public static String accessAndroidClipboard(int action, String data) { return ""; }
    public static volatile Runnable grabListener;
    public static void onGrabStateChanged(boolean grab) {
        grabbed = grab;
        Runnable listener = grabListener;
        if (listener != null) listener.run();
    }
    public static void onDirectInputEnable() {}
    public static float getAndroidDPI() { return dpi; }
    public static boolean notifyLauncher(int type, int[] data) { return false; }
    public static native java.nio.ByteBuffer nativeCreateGamepadButtonBuffer();
    public static native java.nio.ByteBuffer nativeCreateGamepadAxisBuffer();
    public static native boolean prepare(String directory);
    public static native void nativeSetUseInputStackQueue(boolean enabled);
    public static native boolean nativeSendChar(char key);
    public static native boolean nativeSendCharMods(char key, int mods);
    public static native void nativeSendKey(int key, int scan, int action, int mods);
    public static native void nativeSendCursorPos(float x, float y);
    public static native void nativeSendMouseButton(int button, int action, int mods);
    public static native void nativeSendScroll(double x, double y);
    public static native void nativeSendScreenSize(int width, int height);
}
