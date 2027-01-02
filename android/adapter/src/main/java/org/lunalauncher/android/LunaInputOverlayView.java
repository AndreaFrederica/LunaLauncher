package org.lunalauncher.android;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.RectF;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.view.inputmethod.InputMethodManager;

/** Optional touch controls shared by the Qt host and the standalone probe. */
public final class LunaInputOverlayView extends View {
    private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final RectF[] keys = new RectF[6];
    private boolean enabled;
    private int pressedKey;
    private boolean mousePressed;
    private float lastMouseX;
    private float lastMouseY;

    private static native void nativeKeyEvent(int keyCode, boolean pressed);
    private static native void nativeMouseEvent(int button, boolean pressed, float dx, float dy);

    public LunaInputOverlayView(Context context) {
        super(context);
        setClickable(true);
        setFocusable(true);
        setFocusableInTouchMode(true);
        setWillNotDraw(false);
        setVisibility(INVISIBLE);
    }

    public void setEnabledState(boolean value) {
        enabled = value;
        setVisibility(value ? VISIBLE : INVISIBLE);
        invalidate();
    }

    public void reset() {
        if (pressedKey != 0) {
            nativeKeyEvent(pressedKey, false);
            pressedKey = 0;
        }
        if (mousePressed) {
            nativeMouseEvent(1, false, 0f, 0f);
            mousePressed = false;
        }
        lastMouseX = lastMouseY = 0f;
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

    @Override
    protected void onDraw(Canvas canvas) {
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

    @Override
    public boolean onTouchEvent(MotionEvent event) {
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
                    InputMethodManager manager = (InputMethodManager) getContext().getSystemService(Context.INPUT_METHOD_SERVICE);
                    if (manager != null)
                        manager.toggleSoftInput(InputMethodManager.SHOW_FORCED, InputMethodManager.HIDE_NOT_ALWAYS);
                } else if (inMousePad(x, y)) {
                    mousePressed = true;
                    nativeMouseEvent(1, true, 0f, 0f);
                    lastMouseX = x;
                    lastMouseY = y;
                } else {
                    // This view is laid out over the Qt surface. Let an
                    // ordinary tap fall through so Classic UI buttons and
                    // list rows remain clickable when the optional overlay
                    // is enabled.
                    return false;
                }
                return true;
            }
            case MotionEvent.ACTION_MOVE:
                if (mousePressed) {
                    nativeMouseEvent(0, false, x - lastMouseX, y - lastMouseY);
                    lastMouseX = x;
                    lastMouseY = y;
                } else if (pressedKey == 0) {
                    return false;
                }
                return true;
            case MotionEvent.ACTION_UP:
            case MotionEvent.ACTION_CANCEL:
                if (pressedKey == 0 && !mousePressed)
                    return false;
                reset();
                return true;
            default:
                return pressedKey != 0 || mousePressed;
        }
    }

    @Override
    protected void onFocusChanged(boolean gainFocus, int direction, android.graphics.Rect previousFocus) {
        if (!gainFocus)
            reset();
        super.onFocusChanged(gainFocus, direction, previousFocus);
    }
}
