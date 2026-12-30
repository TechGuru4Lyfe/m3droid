package io.github.techguru4lyfe.m3droid;

import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.Rect;
import android.graphics.RectF;
import android.os.Handler;
import android.os.HandlerThread;
import android.util.SparseIntArray;
import android.view.Choreographer;
import android.view.HapticFeedbackConstants;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.view.inputmethod.BaseInputConnection;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputConnection;

/** Shows the guest screen, either edge to edge or inside one of the 2007 phone bodies. */
final class EmuView extends View implements Choreographer.FrameCallback {
    interface Host { void onPanel(); void onSized(int guestW, int guestH); }

    private static final int PANEL = -1, SCREEN = -2;
    private static final int[] BAR = {Keys.CALL, Keys.MENU, Keys.HOME, Keys.BACK, Keys.END, PANEL};
    private static final int[] PAD = {Keys.UP, Keys.LEFT, Keys.CENTER, Keys.RIGHT, Keys.DOWN};

    private final Host host;
    private final Paint px = new Paint(), line = new Paint(Paint.ANTI_ALIAS_FLAG), fill = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final RectF screen = new RectF();
    private final Rect src = new Rect();
    private final RectF[] bar = new RectF[BAR.length], pad = new RectF[PAD.length];
    private final SparseIntArray held = new SparseIntArray(); // pointer id -> key
    private final Handler typist;
    private final float dp;
    private Bitmap bmp;
    private Skin skin;
    private boolean showPad, running, booted;
    private int insetTop, insetBottom, guestW, guestH;
    private float skinScale, skinX, skinY;

    EmuView(Context c, Host host) {
        super(c);
        this.host = host;
        dp = getResources().getDisplayMetrics().density;
        setBackgroundColor(0xff000000);
        setFocusable(true);
        setFocusableInTouchMode(true);
        line.setStyle(Paint.Style.STROKE);
        line.setStrokeCap(Paint.Cap.ROUND);
        line.setStrokeJoin(Paint.Join.ROUND);
        HandlerThread t = new HandlerThread("typist");
        t.start();
        typist = new Handler(t.getLooper());
        for (int i = 0; i < bar.length; i++) bar[i] = new RectF();
        for (int i = 0; i < pad.length; i++) pad[i] = new RectF();
    }

    void setSkin(Skin s) { skin = s; guestW = guestH = 0; booted = false; bmp = null; place(); }
    void setInsets(int top, int bottom) { if (guestH == 0 || skin != null) { insetTop = top; insetBottom = bottom; place(); } }
    int getGuestW() { return guestW; }
    int getGuestH() { return guestH; }
    void setPad(boolean on) { showPad = on; invalidate(); }
    boolean padShown() { return showPad; }
    void setBooted(int w, int h) { bmp = Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888); src.set(0, 0, w, h); booted = true; Native.redraw(); invalidate(); }
    void setRunning(boolean r) { if (r && !running) { running = true; Choreographer.getInstance().postFrameCallback(this); } else if (!r) { running = false; releaseAll(); } }

    @Override public void doFrame(long t) {
        if (!running) return;
        if (bmp != null && Native.frame(bmp)) invalidate();
        Choreographer.getInstance().postFrameCallback(this);
    }

    @Override protected void onSizeChanged(int w, int h, int ow, int oh) { place(); }

    private void place() {
        int w = getWidth(), h = getHeight();
        if (w == 0 || h == 0) return;
        if (skin != null) {
            skinScale = Math.min(w / (float) skin.width, (h - insetTop - insetBottom - 44 * dp) / skin.height);
            skinX = (w - skin.width * skinScale) / 2;
            skinY = insetTop + (h - insetTop - insetBottom - 44 * dp - skin.height * skinScale) / 2;
            screen.set(skinX + skin.screenX * skinScale, skinY + skin.screenY * skinScale,
                    skinX + (skin.screenX + skin.screenW) * skinScale, skinY + (skin.screenY + skin.screenH) * skinScale);
            for (int i = 0; i < bar.length; i++) bar[i].setEmpty();
            float cy = h - insetBottom - 22 * dp;
            bar[bar.length - 1].set(w / 2f - 40 * dp, cy - 22 * dp, w / 2f + 40 * dp, cy + 22 * dp);
            if (guestW == 0) { guestW = skin.screenW; guestH = skin.screenH; host.onSized(guestW, guestH); }
        } else {
            float barH = 60 * dp, top = h - insetBottom - barH;
            for (int i = 0; i < bar.length; i++) bar[i].set(w * i / (float) bar.length, top, w * (i + 1) / (float) bar.length, top + barH);
            float scale = w / 320f;
            if (guestW == 0) {
                int gh = (int) ((top - insetTop) / scale) & ~1;
                guestW = 320;
                guestH = Math.max(320, Math.min(720, gh));
                host.onSized(guestW, guestH);
            }
            scale = Math.min(scale, (top - insetTop) / guestH);
            float x = (w - guestW * scale) / 2;
            screen.set(x, insetTop, x + guestW * scale, insetTop + guestH * scale);
        }
        float s = 54 * dp, cx = w / 2f, cy = screen.bottom - s * 1.6f - 70 * dp;
        float[][] o = {{0, -1}, {-1, 0}, {0, 0}, {1, 0}, {0, 1}};
        for (int i = 0; i < 5; i++) pad[i].set(cx + (o[i][0] - .5f) * s, cy + (o[i][1] - .5f) * s, cx + (o[i][0] + .5f) * s, cy + (o[i][1] + .5f) * s);
        invalidate();
    }

    private boolean isHeld(int key) { return held.indexOfValue(key) >= 0; }

    @Override protected void onDraw(Canvas c) {
        if (skin != null) {
            c.drawColor(skin.background.getPixel(1, 1) | 0xff000000);
            c.save();
            c.translate(skinX, skinY);
            c.scale(skinScale, skinScale);
            c.clipRect(0, 0, skin.width, skin.height);
            px.setFilterBitmap(true);
            c.drawBitmap(skin.background, 0, 0, px);
            for (Skin.Button b : skin.buttons) if (isHeld(b.key)) c.drawBitmap(b.img, b.x, b.y, px);
            c.restore();
        }
        if (bmp != null) {
            float k = screen.width() / src.width();
            px.setFilterBitmap(Math.abs(k - Math.round(k)) > .02f);
            c.drawBitmap(bmp, src, screen, px);
        }
        for (int i = 0; i < bar.length; i++) if (!bar[i].isEmpty()) icon(c, BAR[i], bar[i]);
        if (showPad && skin == null) for (int i = 0; i < 5; i++) {
            fill.setColor(isHeld(PAD[i]) ? 0xcc4d7fd6 : 0x99202428);
            c.drawRoundRect(pad[i].left + 2 * dp, pad[i].top + 2 * dp, pad[i].right - 2 * dp, pad[i].bottom - 2 * dp, 12 * dp, 12 * dp, fill);
            line.setColor(0xffffffff);
            line.setStrokeWidth(2.5f * dp);
            float x = pad[i].centerX(), y = pad[i].centerY(), a = 6 * dp;
            Path p = new Path();
            switch (PAD[i]) {
                case Keys.UP: p.moveTo(x - a, y + a / 2); p.lineTo(x, y - a / 2); p.lineTo(x + a, y + a / 2); break;
                case Keys.DOWN: p.moveTo(x - a, y - a / 2); p.lineTo(x, y + a / 2); p.lineTo(x + a, y - a / 2); break;
                case Keys.LEFT: p.moveTo(x + a / 2, y - a); p.lineTo(x - a / 2, y); p.lineTo(x + a / 2, y + a); break;
                case Keys.RIGHT: p.moveTo(x - a / 2, y - a); p.lineTo(x + a / 2, y); p.lineTo(x - a / 2, y + a); break;
                default: p.addCircle(x, y, a, Path.Direction.CW);
            }
            c.drawPath(p, line);
        }
    }

    private void icon(Canvas c, int key, RectF r) {
        float x = r.centerX(), y = r.centerY(), u = 10 * dp;
        if (isHeld(key)) { fill.setColor(0x33ffffff); c.drawCircle(x, y, 24 * dp, fill); }
        int col = key == Keys.CALL ? 0xff5fd068 : key == Keys.END ? 0xffff6159 : skin != null ? 0xff4a4e54 : 0xffd7dbe0;
        line.setColor(col);
        fill.setColor(col);
        line.setStrokeWidth(2.2f * dp);
        Path p = new Path();
        switch (key) {
            case Keys.CALL: case Keys.END:
                c.save();
                if (key == Keys.CALL) c.rotate(-130, x, y);
                line.setStrokeWidth(5 * dp);
                line.setStrokeCap(Paint.Cap.BUTT);
                float dy = key == Keys.CALL ? 2 * dp : 4 * dp;
                p.addArc(x - u, y - u * .55f + dy - 2 * dp, x + u, y + u * 1.1f + dy - 2 * dp, 195, 150);
                c.drawPath(p, line);
                line.setStrokeCap(Paint.Cap.ROUND);
                c.drawRoundRect(x - u * 1.25f, y - 1 * dp + dy, x - u * .5f, y + 5 * dp + dy, 2 * dp, 2 * dp, fill);
                c.drawRoundRect(x + u * .5f, y - 1 * dp + dy, x + u * 1.25f, y + 5 * dp + dy, 2 * dp, 2 * dp, fill);
                c.restore();
                return;
            case Keys.MENU: for (int i = -1; i <= 1; i++) { p.moveTo(x - u * .85f, y + i * u * .6f); p.lineTo(x + u * .85f, y + i * u * .6f); } break;
            case Keys.HOME: p.moveTo(x - u, y); p.lineTo(x, y - u * .9f); p.lineTo(x + u, y); p.moveTo(x - u * .7f, y - u * .1f); p.lineTo(x - u * .7f, y + u * .8f); p.lineTo(x + u * .7f, y + u * .8f); p.lineTo(x + u * .7f, y - u * .1f); break;
            case Keys.BACK: p.moveTo(x - u * .4f, y - u * .9f); p.lineTo(x - u, y - u * .3f); p.lineTo(x - u * .4f, y + u * .3f); p.moveTo(x - u, y - u * .3f); p.lineTo(x + u * .4f, y - u * .3f); p.cubicTo(x + u * 1.2f, y - u * .3f, x + u * 1.2f, y + u * .8f, x + u * .4f, y + u * .8f); p.lineTo(x - u * .2f, y + u * .8f); break;
            default: for (int i = -1; i <= 1; i++) c.drawCircle(skin == null ? x : x + i * u * .7f, skin == null ? y + i * u * .7f : y, 2 * dp, fill); return;
        }
        c.drawPath(p, line);
    }

    private int hit(float x, float y) {
        if (showPad && skin == null) for (int i = 0; i < 5; i++) if (pad[i].contains(x, y)) return PAD[i];
        for (int i = 0; i < bar.length; i++) if (bar[i].contains(x, y)) return BAR[i];
        if (screen.contains(x, y)) return SCREEN;
        if (skin != null) {
            float sx = (x - skinX) / skinScale, sy = (y - skinY) / skinScale;
            Skin.Button best = null;
            for (Skin.Button b : skin.buttons) if (sx >= b.x && sy >= b.y && sx < b.x + b.img.getWidth() && sy < b.y + b.img.getHeight()
                    && (best == null || b.img.getWidth() * b.img.getHeight() < best.img.getWidth() * best.img.getHeight())) best = b;
            if (best != null) return best.key;
        }
        return 0;
    }

    private void releaseAll() {
        for (int i = 0; i < held.size(); i++) up(held.valueAt(i), 0, 0);
        held.clear();
    }

    private void up(int k, float x, float y) {
        if (k == SCREEN) point(x, y, false);
        else if (k > 0) Native.key(k, false);
    }

    private void point(float x, float y, boolean down) {
        int gx = (int) ((x - screen.left) * guestW / screen.width()), gy = (int) ((y - screen.top) * guestH / screen.height());
        Native.touch(Math.max(0, Math.min(guestW - 1, gx)), Math.max(0, Math.min(guestH - 1, gy)), down);
    }

    @Override public boolean onTouchEvent(MotionEvent e) {
        if (!booted) return true;
        int i = e.getActionIndex(), id = e.getPointerId(i);
        switch (e.getActionMasked()) {
            case MotionEvent.ACTION_DOWN: case MotionEvent.ACTION_POINTER_DOWN: {
                int k = hit(e.getX(i), e.getY(i));
                if (k == 0 || k == SCREEN && isHeld(SCREEN)) break;
                held.put(id, k);
                if (k == SCREEN) point(e.getX(i), e.getY(i), true);
                else { performHapticFeedback(HapticFeedbackConstants.KEYBOARD_TAP); if (k > 0) Native.key(k, true); }
                invalidate();
                break;
            }
            case MotionEvent.ACTION_MOVE:
                for (int p = 0; p < e.getPointerCount(); p++) if (held.get(e.getPointerId(p)) == SCREEN) point(e.getX(p), e.getY(p), true);
                break;
            case MotionEvent.ACTION_UP: case MotionEvent.ACTION_POINTER_UP: {
                int k = held.get(id);
                held.delete(id);
                up(k, e.getX(i), e.getY(i));
                invalidate();
                if (k == PANEL) { performClick(); host.onPanel(); }
                break;
            }
            case MotionEvent.ACTION_CANCEL: releaseAll(); invalidate(); break;
        }
        return true;
    }

    @Override public boolean performClick() { return super.performClick(); }

    /* ---- typing ---- */
    void press(int code) {
        if (code == 0 || !booted) return;
        typist.post(() -> {
            int mod = code >> 16, k = code & 0xffff;
            try {
                if (mod != 0) { Native.key(mod, true); Thread.sleep(12); }
                Native.key(k, true);
                Thread.sleep(18);
                Native.key(k, false);
                if (mod != 0) Native.key(mod, false);
                Thread.sleep(12);
            } catch (InterruptedException ignored) { }
        });
    }

    private void type(CharSequence s) { for (int i = 0; i < s.length(); i++) press(Keys.forChar(s.charAt(i))); }

    @Override public boolean onCheckIsTextEditor() { return true; }

    @Override public InputConnection onCreateInputConnection(EditorInfo o) {
        o.inputType = EditorInfo.TYPE_CLASS_TEXT | EditorInfo.TYPE_TEXT_VARIATION_VISIBLE_PASSWORD | EditorInfo.TYPE_TEXT_FLAG_NO_SUGGESTIONS;
        o.imeOptions = EditorInfo.IME_FLAG_NO_EXTRACT_UI | EditorInfo.IME_FLAG_NO_FULLSCREEN | EditorInfo.IME_ACTION_NONE;
        return new BaseInputConnection(this, false) {
            private String comp = "";
            private void replace(String n) {
                int same = 0;
                while (same < comp.length() && same < n.length() && comp.charAt(same) == n.charAt(same)) same++;
                for (int i = same; i < comp.length(); i++) press(Keys.DEL);
                type(n.substring(same));
            }
            @Override public boolean commitText(CharSequence t, int p) { replace(t.toString()); comp = ""; return true; }
            @Override public boolean setComposingText(CharSequence t, int p) { replace(t.toString()); comp = t.toString(); return true; }
            @Override public boolean finishComposingText() { comp = ""; return true; }
            @Override public boolean deleteSurroundingText(int b, int a) { for (int i = 0; i < Math.min(b, 64); i++) press(Keys.DEL); return true; }
            @Override public boolean performEditorAction(int a) { press(Keys.ENTER); return true; }
        };
    }

    @Override public boolean onKeyDown(int code, KeyEvent e) {
        int k = 0;
        switch (code) {
            case KeyEvent.KEYCODE_DEL: k = Keys.DEL; break;
            case KeyEvent.KEYCODE_ENTER: k = Keys.ENTER; break;
            case KeyEvent.KEYCODE_DPAD_UP: k = Keys.UP; break;
            case KeyEvent.KEYCODE_DPAD_DOWN: k = Keys.DOWN; break;
            case KeyEvent.KEYCODE_DPAD_LEFT: k = Keys.LEFT; break;
            case KeyEvent.KEYCODE_DPAD_RIGHT: k = Keys.RIGHT; break;
            case KeyEvent.KEYCODE_DPAD_CENTER: k = Keys.CENTER; break;
            default: int c = e.getUnicodeChar(); if (c > 0 && c < 0x10000) k = Keys.forChar((char) c);
        }
        if (k == 0) return super.onKeyDown(code, e);
        press(k);
        return true;
    }
}
