package org.lunalauncher.android;

// JNI entry point shared with the adapter probe.
public final class LunaActivity {
    public static native int nativeLaunchJvm(String root, String[] args);
}
