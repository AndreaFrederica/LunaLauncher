package org.lunalauncher.android;

import android.app.Activity;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.net.Uri;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.RectF;
import android.os.Bundle;
import android.util.Log;
import android.text.InputType;
import android.view.Gravity;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.View;
import android.view.inputmethod.BaseInputConnection;
import android.view.inputmethod.CursorAnchorInfo;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.ExtractedText;
import android.view.inputmethod.ExtractedTextRequest;
import android.view.inputmethod.InputConnection;
import android.view.inputmethod.InputMethodManager;
import android.widget.FrameLayout;
import android.speech.tts.TextToSpeech;
import java.util.Locale;

/** Android host for the shared launcher/game Surface and platform input bridge. */
public final class LunaActivity extends Activity implements SurfaceHolder.Callback {
    private static final String PREFS = "luna_android";
    private static final String OVERLAY_ENABLED = "input_overlay_enabled";
    private static final String STORAGE_TREE_URI = "storage_tree_uri";
    private static final int REQUEST_STORAGE_TREE = 1001;

    private LunaSurfaceView surfaceView;
    private LunaOverlayView overlayView;
    private LunaImeView imeView;
    private SharedPreferences preferences;
    private TextToSpeech textToSpeech;

    static {
        System.loadLibrary("luna_android_bridge");
    }

    private static native void nativeSurfaceCreated(android.view.Surface surface);
    private static native void nativeSurfaceChanged(int width, int height);
    private static native String nativeGraphicsCapabilities();
    private static native void nativeSurfaceDestroyed();
    private native void nativeHostStart();
    private native void nativeHostStop();
    private native String nativeExecute(String operation, String parametersJson);
    private static native boolean nativeLoadRuntimeLibrary(String absolutePath);
    /** Poll one normalized event as a JSON object, or null when the queue is empty. */
    private static native String nativePollInputEvent();
    private static native int nativeLaunchJvm(String runtimeRoot, String[] args);
    private static native long nativeLaunchJvmAsync(String runtimeRoot, String[] args);
    private static native String nativePollJvm(long jobId);
    private static native String nativeReadJvm(long jobId, int channel);
    private static native void nativeTouchEvent(int action, float x, float y, float dx, float dy);
    private static native void nativeKeyEvent(int keyCode, boolean pressed);
    private static native void nativeMouseEvent(int button, boolean pressed, float dx, float dy);
    private static native void nativeGamepadEvent(int axis, float value);
    private static native void nativeTextEvent(String text);
    private static native void nativeConfigureStorage(String appDataPath, String treeUri);
    private static native void nativeConfigureRuntimeRoot(String runtimeRoot);

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        getWindow().setSoftInputMode(android.view.WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE);
        getWindow().clearFlags(android.view.WindowManager.LayoutParams.FLAG_NOT_TOUCHABLE
                | android.view.WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE);
        preferences = getSharedPreferences(PREFS, MODE_PRIVATE);

        FrameLayout root = new FrameLayout(this);
        root.setClickable(true);
        root.setFocusable(true);
        surfaceView = new LunaSurfaceView(this);
        surfaceView.getHolder().addCallback(this);
        root.addView(surfaceView, new FrameLayout.LayoutParams(-1, -1));

        overlayView = new LunaOverlayView(this);
        root.addView(overlayView, new FrameLayout.LayoutParams(-1, -1));

        imeView = new LunaImeView(this);
        FrameLayout.LayoutParams imeParams = new FrameLayout.LayoutParams(2, 2, Gravity.BOTTOM | Gravity.START);
        imeParams.leftMargin = 1;
        imeParams.bottomMargin = 1;
        imeView.setVisibility(View.INVISIBLE);
        root.addView(imeView, imeParams);
        setContentView(root);
        nativeHostStart();
        configureRuntimeRoot();
        Log.i("LunaLauncher", "graphics " + nativeGraphicsCapabilities());
        textToSpeech = new TextToSpeech(this, status -> {
            if (status == TextToSpeech.SUCCESS) textToSpeech.setLanguage(Locale.getDefault());
        });

        setInputOverlayEnabled(preferences.getBoolean(OVERLAY_ENABLED, false));
        configureStorage();
        if (getIntent().getBooleanExtra("probeRuntimeAssets", false))
            Log.i("LunaLauncher", "runtime-assets " + executeNative("runtime.assets", "{}"));
        if (getIntent().getBooleanExtra("probeJreAsync", false)) {
            final long jobId = launchJvmAsync(getIntent().getStringExtra("jreRoot"), new String[] { "java", "-version" });
            Log.i("LunaLauncher", "jre-async-start id=" + jobId);
            pollAsyncJvm(jobId, 0);
        }
        if (getIntent().getBooleanExtra("overlay", false))
            setInputOverlayEnabled(true);
        if (getIntent().getBooleanExtra("showKeyboard", false))
            showKeyboard();
        if (getIntent().getBooleanExtra("pickDirectory", false))
            requestStorageDirectory();
    }

    private void configureStorage() {
        java.io.File root = new java.io.File(getFilesDir(), "luna");
        if (!root.exists())
            root.mkdirs();
        nativeConfigureStorage(root.getAbsolutePath(), preferences.getString(STORAGE_TREE_URI, ""));
    }

    private void configureRuntimeRoot() {
        String status = RuntimeAssets.stageComponent(this, "jre");
        Log.i("LunaLauncher", "runtime-jre " + status);
        nativeConfigureRuntimeRoot(RuntimeAssets.runtimeRoot(this));
    }

    /** Request a user-selected tree and retain its permission across restarts. */
    public void requestStorageDirectory() {
        Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE);
        intent.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION
                | Intent.FLAG_GRANT_WRITE_URI_PERMISSION
                | Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION
                | Intent.FLAG_GRANT_PREFIX_URI_PERMISSION);
        startActivityForResult(intent, REQUEST_STORAGE_TREE);
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        if (requestCode != REQUEST_STORAGE_TREE || resultCode != RESULT_OK || data == null || data.getData() == null)
            return;
        Uri tree = data.getData();
        int flags = data.getFlags() & (Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_GRANT_WRITE_URI_PERMISSION);
        try {
            getContentResolver().takePersistableUriPermission(tree, flags);
        } catch (SecurityException ignored) {
            // Some providers do not offer persistable grants; the URI is still
            // useful for the current process and is reported to the native host.
        }
        preferences.edit().putString(STORAGE_TREE_URI, tree.toString()).apply();
        configureStorage();
    }

    @Override
    protected void onDestroy() {
        resetInputState();
        if (textToSpeech != null) {
            textToSpeech.stop();
            textToSpeech.shutdown();
            textToSpeech = null;
        }
        nativeHostStop();
        super.onDestroy();
    }

    /** Platform services consumed by the shared core and by both UI frontends. */
    public void setClipboardText(String value) {
        ClipboardManager manager = (ClipboardManager) getSystemService(CLIPBOARD_SERVICE);
        manager.setPrimaryClip(ClipData.newPlainText("Luna Launcher", value == null ? "" : value));
    }

    public String getClipboardText() {
        ClipboardManager manager = (ClipboardManager) getSystemService(CLIPBOARD_SERVICE);
        if (!manager.hasPrimaryClip() || manager.getPrimaryClip() == null) return "";
        CharSequence value = manager.getPrimaryClip().getItemAt(0).coerceToText(this);
        return value == null ? "" : value.toString();
    }

    public void speakText(String value) {
        if (textToSpeech != null && value != null && !value.isEmpty())
            textToSpeech.speak(value, TextToSpeech.QUEUE_FLUSH, null, "luna");
    }

    /** Shared core transport used by Classic UI, Neo UI, and game adapters. */
    public String executeNative(String operation, String parametersJson) {
        if ("runtime.assets".equals(operation))
            return RuntimeAssets.describe(this);
        if ("runtime.asset.stage".equals(operation)) {
            String component = "";
            String path = "";
            try {
                org.json.JSONObject parameters = new org.json.JSONObject(parametersJson == null ? "{}" : parametersJson);
                component = parameters.optString("component", "");
                path = parameters.optString("path", "");
            } catch (org.json.JSONException ignored) {
                // RuntimeAssets returns a structured error for invalid input.
            }
            return RuntimeAssets.stage(this, component, path);
        }
        if ("runtime.asset.stageComponent".equals(operation)) {
            String component = "";
            try {
                org.json.JSONObject parameters = new org.json.JSONObject(parametersJson == null ? "{}" : parametersJson);
                component = parameters.optString("component", "");
            } catch (org.json.JSONException ignored) {
                // RuntimeAssets returns a structured error for invalid input.
            }
            return RuntimeAssets.stageComponent(this, component);
        }
        if ("runtime.asset.stageComponents".equals(operation)) {
            String[] components = new String[0];
            try {
                org.json.JSONObject parameters = new org.json.JSONObject(parametersJson == null ? "{}" : parametersJson);
                org.json.JSONArray values = parameters.optJSONArray("components");
                if (values != null) {
                    components = new String[values.length()];
                    for (int i = 0; i < values.length(); i++)
                        components[i] = values.optString(i, "");
                }
            } catch (org.json.JSONException ignored) {
                // RuntimeAssets returns a structured error for invalid input.
            }
            return RuntimeAssets.stageAvailableComponents(this, components);
        }
        if ("runtime.asset.loadNative".equals(operation)) {
            String component = "";
            String path = "";
            try {
                org.json.JSONObject parameters = new org.json.JSONObject(parametersJson == null ? "{}" : parametersJson);
                component = parameters.optString("component", "");
                path = parameters.optString("path", "");
            } catch (org.json.JSONException ignored) {
                // RuntimeAssets returns a structured error for invalid input.
            }
            return RuntimeAssets.loadNative(this, component, path, LunaActivity::nativeLoadRuntimeLibrary);
        }
        return nativeExecute(operation, parametersJson == null ? "{}" : parametersJson);
    }

    /** Launch an Android-compatible JRE through the adapter's libjli shim. */
    public int launchJvm(String runtimeRoot, String[] args) {
        return nativeLaunchJvm(runtimeRoot, args == null ? new String[] { "java" } : args);
    }

    /** Start a JVM without blocking the Activity thread; poll the returned job id. */
    public long launchJvmAsync(String runtimeRoot, String[] args) {
        return nativeLaunchJvmAsync(runtimeRoot, args == null ? new String[] { "java" } : args);
    }

    /** Return a small JSON state object for an asynchronous JVM job. */
    public String pollJvm(long jobId) {
        return nativePollJvm(jobId);
    }

    /** Read one non-blocking JVM stdout (0) or stderr (1) chunk. */
    public String readJvm(long jobId, int channel) {
        return nativeReadJvm(jobId, channel);
    }

    private void pollAsyncJvm(final long jobId, final int attempt) {
        if (jobId == 0 || attempt >= 20)
            return;
        new android.os.Handler(getMainLooper()).postDelayed(() -> {
            String stdout = readJvm(jobId, 0);
            if (!stdout.isEmpty())
                Log.i("LunaLauncher", "jre-async-stdout " + stdout.trim());
            String stderr = readJvm(jobId, 1);
            if (!stderr.isEmpty())
                Log.i("LunaLauncher", "jre-async-stderr " + stderr.trim());
            String state = pollJvm(jobId);
            Log.i("LunaLauncher", "jre-async-poll " + state);
            if (!state.contains("\"state\":\"finished\""))
                pollAsyncJvm(jobId, attempt + 1);
        }, 100L);
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (!hasFocus) resetInputState();
    }

    private void resetInputState() {
        int[] keys = { KeyEvent.KEYCODE_W, KeyEvent.KEYCODE_A, KeyEvent.KEYCODE_S, KeyEvent.KEYCODE_D, KeyEvent.KEYCODE_SPACE };
        for (int key : keys) nativeKeyEvent(key, false);
        nativeMouseEvent(1, false, 0f, 0f);
        nativeMouseEvent(2, false, 0f, 0f);
    }

    public void setInputOverlayEnabled(boolean enabled) {
        if (overlayView == null)
            return;
        overlayView.setEnabledState(enabled);
        if (preferences != null)
            preferences.edit().putBoolean(OVERLAY_ENABLED, enabled).apply();
    }

    private void showKeyboard() {
        imeView.setVisibility(View.VISIBLE);
        imeView.requestFocus();
        InputMethodManager manager = (InputMethodManager) getSystemService(INPUT_METHOD_SERVICE);
        manager.showSoftInput(imeView, InputMethodManager.SHOW_IMPLICIT);
    }

    private void hideKeyboard() {
        InputMethodManager manager = (InputMethodManager) getSystemService(INPUT_METHOD_SERVICE);
        manager.hideSoftInputFromWindow(imeView.getWindowToken(), 0);
        imeView.clearFocus();
        imeView.setVisibility(View.INVISIBLE);
    }

    @Override
    public boolean dispatchKeyEvent(KeyEvent event) {
        if (event.getAction() == KeyEvent.ACTION_DOWN && event.getRepeatCount() > 0)
            return true;
        if (event.getAction() == KeyEvent.ACTION_DOWN || event.getAction() == KeyEvent.ACTION_UP) {
            nativeKeyEvent(event.getKeyCode(), event.getAction() == KeyEvent.ACTION_DOWN);
            return true;
        }
        return super.dispatchKeyEvent(event);
    }

    @Override public void surfaceCreated(SurfaceHolder holder) { nativeSurfaceCreated(holder.getSurface()); }
    @Override public void surfaceChanged(SurfaceHolder holder, int format, int width, int height) { nativeSurfaceChanged(width, height); }
    @Override public void surfaceDestroyed(SurfaceHolder holder) { nativeSurfaceDestroyed(); }

    private final class LunaSurfaceView extends SurfaceView {
        private float lastX;
        private float lastY;

        LunaSurfaceView(Context context) {
            super(context);
            setFocusable(true);
            setFocusableInTouchMode(true);
        }

        @Override public boolean onGenericMotionEvent(MotionEvent event) {
            if ((event.getSource() & InputDevice.SOURCE_MOUSE) != 0
                    && event.getActionMasked() == MotionEvent.ACTION_HOVER_MOVE) {
                nativeMouseEvent(0, false, event.getX(), event.getY());
                return true;
            }
            if ((event.getSource() & InputDevice.SOURCE_MOUSE) != 0
                    && (event.getActionMasked() == MotionEvent.ACTION_BUTTON_PRESS || event.getActionMasked() == MotionEvent.ACTION_BUTTON_RELEASE)) {
                boolean pressed = event.getActionMasked() == MotionEvent.ACTION_BUTTON_PRESS;
                int state = event.getButtonState();
                int button = (state & MotionEvent.BUTTON_PRIMARY) != 0 ? 1 : ((state & MotionEvent.BUTTON_SECONDARY) != 0 ? 2 : 3);
                nativeMouseEvent(button, pressed, 0f, 0f);
                if (pressed) requestPointerCapture(); else releasePointerCapture();
                return true;
            }
            if ((event.getSource() & InputDevice.SOURCE_CLASS_POINTER) != 0
                    && event.getActionMasked() == MotionEvent.ACTION_SCROLL) {
                nativeMouseEvent(0, false, event.getAxisValue(MotionEvent.AXIS_HSCROLL),
                        event.getAxisValue(MotionEvent.AXIS_VSCROLL));
                return true;
            }
            if ((event.getSource() & InputDevice.SOURCE_JOYSTICK) != 0
                    && event.getActionMasked() == MotionEvent.ACTION_MOVE) {
                int[] axes = { MotionEvent.AXIS_X, MotionEvent.AXIS_Y, MotionEvent.AXIS_Z,
                        MotionEvent.AXIS_RZ, MotionEvent.AXIS_HAT_X, MotionEvent.AXIS_HAT_Y };
                for (int axis : axes) {
                    float value = event.getAxisValue(axis);
                    if (Math.abs(value) > 0.01f) nativeGamepadEvent(axis, value);
                }
                return true;
            }
            return super.onGenericMotionEvent(event);
        }

        @Override public boolean onCapturedPointerEvent(MotionEvent event) {
            if (event.getActionMasked() == MotionEvent.ACTION_MOVE) {
                nativeMouseEvent(0, false, event.getAxisValue(MotionEvent.AXIS_RELATIVE_X),
                        event.getAxisValue(MotionEvent.AXIS_RELATIVE_Y));
                return true;
            }
            return super.onCapturedPointerEvent(event);
        }

        @Override public boolean onTouchEvent(MotionEvent event) {
            float x = event.getX();
            float y = event.getY();
            float dx = x - lastX;
            float dy = y - lastY;
            lastX = x;
            lastY = y;
            nativeTouchEvent(event.getActionMasked(), x, y, dx, dy);
            return true;
        }
    }

    /** Touch-friendly controls layered above the game Surface. */
    private final class LunaOverlayView extends View {
        private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final RectF[] keys = new RectF[6];
        private boolean enabled;
        private int pressedKey;
        private boolean mousePressed;
        private float lastMouseX;
        private float lastMouseY;

        LunaOverlayView(Context context) {
            super(context);
            setClickable(true);
            setFocusable(true);
            setFocusableInTouchMode(true);
            setWillNotDraw(false);
        }

        void setEnabledState(boolean value) {
            enabled = value;
            setVisibility(value ? View.VISIBLE : View.INVISIBLE);
            invalidate();
        }

        private void updateRects() {
            float size = Math.max(48f, Math.min(getWidth(), getHeight()) / 9f);
            float gap = size / 8f;
            float left = 20f;
            float bottom = getHeight() - 24f;
            for (int i = 0; i < keys.length; i++) {
                float x = left + (i % 3) * (size + gap);
                float y = bottom - ((i / 3) + 1) * (size + gap);
                keys[i] = new RectF(x, y, x + size, y + size);
            }
        }

        @Override protected void onDraw(Canvas canvas) {
            if (!enabled)
                return;
            updateRects();
            paint.setColor(Color.argb(155, 20, 24, 30));
            paint.setStyle(Paint.Style.FILL);
            String[] labels = { "W", "A", "S", "D", "SPACE", "⌨" };
            paint.setTextAlign(Paint.Align.CENTER);
            paint.setTextSize(Math.max(16f, getResources().getDisplayMetrics().density * 15f));
            for (int i = 0; i < keys.length; i++) {
                canvas.drawRoundRect(keys[i], 10f, 10f, paint);
                paint.setColor(Color.WHITE);
                canvas.drawText(labels[i], keys[i].centerX(), keys[i].centerY() - (paint.ascent() + paint.descent()) / 2f, paint);
                paint.setColor(Color.argb(155, 20, 24, 30));
            }
            paint.setColor(Color.argb(120, 25, 28, 36));
            canvas.drawRoundRect(new RectF(getWidth() - getWidth() / 3f, getHeight() / 2f,
                    getWidth() - 20f, getHeight() - 30f), 18f, 18f, paint);
            paint.setColor(Color.WHITE);
            paint.setTextSize(13f * getResources().getDisplayMetrics().density);
            canvas.drawText("MOUSE", getWidth() - getWidth() / 6f, getHeight() * .75f, paint);
        }

        private int keyAt(float x, float y) {
            for (int i = 0; i < keys.length; i++)
                if (keys[i].contains(x, y))
                    return i;
            return -1;
        }

        private boolean inMousePad(float x, float y) {
            return x > getWidth() - getWidth() / 3f && y > getHeight() / 2f;
        }

        private int keyCodeFor(int index) {
            switch (index) {
                case 0: return KeyEvent.KEYCODE_W;
                case 1: return KeyEvent.KEYCODE_A;
                case 2: return KeyEvent.KEYCODE_S;
                case 3: return KeyEvent.KEYCODE_D;
                case 4: return KeyEvent.KEYCODE_SPACE;
                default: return 0;
            }
        }

        @Override public boolean onTouchEvent(MotionEvent event) {
            if (!enabled)
                return false;
            updateRects();
            float x = event.getX();
            float y = event.getY();
            switch (event.getActionMasked()) {
                case MotionEvent.ACTION_DOWN: {
                    int index = keyAt(x, y);
                    if (index >= 0 && index < 5) {
                        pressedKey = keyCodeFor(index);
                        nativeKeyEvent(pressedKey, true);
                    } else if (index == 5) {
                        showKeyboard();
                    } else if (inMousePad(x, y)) {
                        mousePressed = true;
                        nativeMouseEvent(1, true, 0f, 0f);
                        lastMouseX = x;
                        lastMouseY = y;
                    }
                    return true;
                }
                case MotionEvent.ACTION_MOVE:
                    if (mousePressed) {
                        nativeMouseEvent(0, false, x - lastMouseX, y - lastMouseY);
                        lastMouseX = x;
                        lastMouseY = y;
                    }
                    return true;
                case MotionEvent.ACTION_UP:
                case MotionEvent.ACTION_CANCEL:
                    if (pressedKey != 0) {
                        nativeKeyEvent(pressedKey, false);
                        pressedKey = 0;
                    }
                    if (mousePressed) {
                        nativeMouseEvent(1, false, 0f, 0f);
                        mousePressed = false;
                    }
                    return true;
                default:
                    return true;
            }
        }
    }

    /** A tiny editor view that exposes Android InputConnection to the IME. */
    private final class LunaImeView extends View {
        private final StringBuilder text = new StringBuilder();
        private int selectionStart;
        private int selectionEnd;
        private int composingStart = -1;
        private int composingEnd = -1;

        LunaImeView(Context context) {
            super(context);
            setFocusableInTouchMode(true);
        }

        @Override public boolean onCheckIsTextEditor() { return true; }

        private void updateCursorAnchor() {
            InputMethodManager manager = (InputMethodManager) getSystemService(INPUT_METHOD_SERVICE);
            CursorAnchorInfo.Builder builder = new CursorAnchorInfo.Builder()
                    .setSelectionRange(selectionStart, selectionEnd)
                    .setInsertionMarkerLocation(0f, 0f, getHeight(), getHeight(), CursorAnchorInfo.FLAG_HAS_VISIBLE_REGION);
            if (composingStart >= 0 && composingEnd >= composingStart && composingEnd <= text.length())
                builder.setComposingText(composingStart, text.substring(composingStart, composingEnd));
            manager.updateCursorAnchorInfo(this, builder.build());
        }

        @Override public InputConnection onCreateInputConnection(EditorInfo outAttrs) {
            outAttrs.inputType = InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_MULTI_LINE;
            outAttrs.imeOptions = EditorInfo.IME_FLAG_NO_EXTRACT_UI;
            outAttrs.initialSelStart = selectionStart;
            outAttrs.initialSelEnd = selectionEnd;
            return new BaseInputConnection(this, false) {
                private int clamp(int value) {
                    return Math.max(0, Math.min(text.length(), value));
                }

                private void emitDelete(int count, boolean forward) {
                    int key = forward ? KeyEvent.KEYCODE_FORWARD_DEL : KeyEvent.KEYCODE_DEL;
                    for (int i = 0; i < count; i++) nativeKeyEvent(key, true);
                    for (int i = 0; i < count; i++) nativeKeyEvent(key, false);
                }

                private void replaceRange(int start, int end, String value) {
                    start = clamp(start); end = clamp(end);
                    if (end < start) { int swap = start; start = end; end = swap; }
                    int removed = end - start;
                    if (removed > 0) emitDelete(removed, false);
                    text.replace(start, end, value);
                    selectionStart = selectionEnd = start + value.length();
                    if (!value.isEmpty()) nativeTextEvent(value);
                    updateCursorAnchor();
                }

                private int rangeStart() { return composingStart >= 0 ? composingStart : Math.min(selectionStart, selectionEnd); }
                private int rangeEnd() { return composingStart >= 0 ? composingEnd : Math.max(selectionStart, selectionEnd); }
                private void clearComposing() { composingStart = composingEnd = -1; }

                @Override public boolean setComposingRegion(int start, int end) {
                    composingStart = clamp(Math.min(start, end));
                    composingEnd = clamp(Math.max(start, end));
                    updateCursorAnchor();
                    return true;
                }

                @Override public boolean commitText(CharSequence value, int newCursorPosition) {
                    String replacement = value == null ? "" : value.toString();
                    replaceRange(rangeStart(), rangeEnd(), replacement);
                    clearComposing();
                    return true;
                }

                @Override public boolean setComposingText(CharSequence value, int newCursorPosition) {
                    String replacement = value == null ? "" : value.toString();
                    int start = rangeStart();
                    replaceRange(start, rangeEnd(), replacement);
                    composingStart = start;
                    composingEnd = start + replacement.length();
                    return true;
                }

                @Override public boolean deleteSurroundingText(int beforeLength, int afterLength) {
                    int start = clamp(selectionStart - Math.max(0, beforeLength));
                    int end = clamp(selectionEnd + Math.max(0, afterLength));
                    replaceRange(start, end, "");
                    clearComposing();
                    return true;
                }

                @Override public boolean sendKeyEvent(KeyEvent event) {
                    nativeKeyEvent(event.getKeyCode(), event.getAction() == KeyEvent.ACTION_DOWN);
                    return true;
                }

                @Override public boolean setSelection(int start, int end) {
                    selectionStart = clamp(start);
                    selectionEnd = clamp(end);
                    updateCursorAnchor();
                    return true;
                }

                @Override public boolean requestCursorUpdates(int cursorUpdateMode) {
                    updateCursorAnchor();
                    return true;
                }

                @Override public boolean finishComposingText() {
                    clearComposing();
                    return true;
                }

                @Override public ExtractedText getExtractedText(ExtractedTextRequest request, int flags) {
                    ExtractedText result = new ExtractedText();
                    result.text = text.toString();
                    result.selectionStart = selectionStart;
                    result.selectionEnd = selectionEnd;
                    result.startOffset = 0;
                    return result;
                }

                @Override public boolean performEditorAction(int actionCode) {
                    hideKeyboard();
                    return true;
                }
            };
        }
    }
}
