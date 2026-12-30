package io.github.techguru4lyfe.m3droid;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.content.SharedPreferences;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Color;
import android.graphics.Insets;
import android.media.AudioAttributes;
import android.media.AudioFormat;
import android.media.AudioTrack;
import android.os.BatteryManager;
import android.os.Build;
import android.os.Bundle;
import android.text.InputType;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.view.Window;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.WindowManager;
import android.view.inputmethod.InputMethodManager;
import android.widget.Button;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.TextView;
import android.widget.Toast;
import android.window.OnBackInvokedDispatcher;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.IOException;
import java.util.TimeZone;

public final class MainActivity extends Activity implements EmuView.Host {
    private static final int FULL = 0, SOONER = 1, RED = 2;
    private static Gateway gateway;

    private File images, userdata;
    private SharedPreferences prefs;
    private FrameLayout root;
    private EmuView view;
    private volatile boolean resumed, up;
    private Thread sound;

    private final BroadcastReceiver battery = new BroadcastReceiver() {
        @Override public void onReceive(Context c, Intent i) {
            int l = i.getIntExtra(BatteryManager.EXTRA_LEVEL, 100), s = Math.max(1, i.getIntExtra(BatteryManager.EXTRA_SCALE, 100));
            if (up) Native.battery(l * 100 / s, i.getIntExtra(BatteryManager.EXTRA_PLUGGED, 0) != 0);
        }
    };

    @Override protected void onCreate(Bundle b) {
        super.onCreate(b);
        images = new File(getFilesDir(), "m3");
        userdata = new File(getFilesDir(), "userdata.img");
        prefs = getSharedPreferences("m3", MODE_PRIVATE);
        Window w = getWindow();
        w.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        if (Build.VERSION.SDK_INT >= 28) w.getAttributes().layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
        if (Build.VERSION.SDK_INT >= 30) w.setDecorFitsSystemWindows(false);
        w.setStatusBarColor(0);
        w.setNavigationBarColor(0);
        root = new FrameLayout(this);
        root.setBackgroundColor(Color.BLACK);
        setContentView(root);
        if (Build.VERSION.SDK_INT >= 33)
            getOnBackInvokedDispatcher().registerOnBackInvokedCallback(OnBackInvokedDispatcher.PRIORITY_DEFAULT, this::back);
        if (Images.ready(images)) showEmulator(); else showSetup();
    }

    private int dp(float v) { return Math.round(v * getResources().getDisplayMetrics().density); }

    private void back() { if (up) view.press(Keys.BACK); else finish(); }

    @SuppressWarnings("deprecation") @Override public void onBackPressed() { back(); }

    /* ---- first run ---- */
    private void showSetup() {
        LinearLayout l = new LinearLayout(this);
        l.setOrientation(LinearLayout.VERTICAL);
        l.setGravity(Gravity.CENTER_VERTICAL);
        l.setPadding(dp(28), dp(48), dp(28), dp(48));
        TextView title = new TextView(this);
        title.setText(R.string.setup_title);
        title.setTextSize(26);
        title.setTextColor(Color.WHITE);
        TextView text = new TextView(this);
        text.setText(R.string.setup_text);
        text.setTextSize(16);
        text.setLineSpacing(0, 1.25f);
        text.setTextColor(0xffc4c9cf);
        text.setPadding(0, dp(14), 0, dp(26));
        ProgressBar bar = new ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal);
        bar.setVisibility(View.INVISIBLE);
        TextView state = new TextView(this);
        state.setTextColor(0xffc4c9cf);
        state.setTextSize(14);
        state.setPadding(0, dp(8), 0, dp(18));
        Button go = new Button(this);
        go.setText(R.string.setup_go);
        go.setAllCaps(false);
        go.setOnClickListener(v -> {
            go.setEnabled(false);
            bar.setVisibility(View.VISIBLE);
            state.setText(getString(R.string.downloading, 0));
            new Thread(() -> {
                try {
                    int[] last = {-1};
                    Images.install(images, getCacheDir(), p -> {
                        if (p == last[0]) return;
                        last[0] = p;
                        runOnUiThread(() -> { bar.setProgress(p); state.setText(p >= 100 ? getString(R.string.unpacking) : getString(R.string.downloading, p)); });
                    });
                    runOnUiThread(() -> { if (!isDestroyed()) { root.removeAllViews(); showEmulator(); } });
                } catch (Exception e) {
                    runOnUiThread(() -> { state.setText(getString(R.string.failed, e.getMessage())); go.setEnabled(true); });
                }
            }, "setup").start();
        });
        for (View v : new View[]{title, text, bar, state, go}) l.addView(v, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        root.addView(l);
    }

    /* ---- emulator ---- */
    private void showEmulator() {
        hideBars();
        view = new EmuView(this, this);
        view.setPad(prefs.getBoolean("pad", false));
        applySkin();
        view.setOnApplyWindowInsetsListener((v, in) -> { readInsets(in); return in; });
        // wait for the first insets so the guest height fits around the camera cutout
        root.addView(view);
        view.requestApplyInsets();
        view.requestFocus();
        registerReceiver(battery, new IntentFilter(Intent.ACTION_BATTERY_CHANGED));
        if (resumed) view.setRunning(true);
    }

    @SuppressWarnings("deprecation") private void readInsets(WindowInsets in) {
        int top = 0, bottom = 0;
        if (Build.VERSION.SDK_INT >= 30) {
            Insets c = in.getInsetsIgnoringVisibility(WindowInsets.Type.displayCutout());
            top = c.top;
            bottom = Math.max(c.bottom, in.getInsetsIgnoringVisibility(WindowInsets.Type.mandatorySystemGestures()).bottom / 2);
        } else if (Build.VERSION.SDK_INT >= 28 && in.getDisplayCutout() != null) top = in.getDisplayCutout().getSafeInsetTop();
        view.setInsets(top, bottom);
    }

    private void applySkin() {
        Skin s = null;
        try {
            int m = prefs.getInt("look", FULL);
            if (m == SOONER) s = Skin.load(new File(images, "skins/QVGA-L"), 0);
            else if (m == RED) s = Skin.load(new File(images, "skins/HVGA-P"), 452);
        } catch (IOException | RuntimeException e) { Toast.makeText(this, String.valueOf(e.getMessage()), Toast.LENGTH_LONG).show(); }
        view.setSkin(s);
    }

    @Override public void onSized(int w, int h) { view.post(() -> boot(view.getGuestW(), view.getGuestH())); }

    private void boot(int w, int h) {
        if (up || w == 0) return;
        try {
            if (gateway == null) gateway = new Gateway(MainActivity::convert);
            if (!userdata.exists() || userdata.length() < 1000) Images.freshUserdata(images, userdata);
        } catch (IOException e) { Toast.makeText(this, e.getMessage(), Toast.LENGTH_LONG).show(); }
        int tz = TimeZone.getDefault().getOffset(System.currentTimeMillis()) / 60000;
        int r = Native.boot(images.getPath(), userdata.getPath(), w, h, tz, gateway == null ? 0 : gateway.port());
        if (r != 0) { Toast.makeText(this, getString(R.string.failed, "boot " + r), Toast.LENGTH_LONG).show(); return; }
        up = true;
        view.setBooted(w, h);
        Native.pause(!resumed);
        Intent i = registerReceiver(null, new IntentFilter(Intent.ACTION_BATTERY_CHANGED));
        if (i != null) battery.onReceive(this, i);
        startSound();
        if (!prefs.getBoolean("hint", false)) { prefs.edit().putBoolean("hint", true).apply(); Toast.makeText(this, R.string.hint, Toast.LENGTH_LONG).show(); }
    }

    private void stopGuest() { up = false; Native.pause(false); Native.shutdown(); }

    private void restart() { stopGuest(); applySkin(); }

    /** 2007 WebKit reads JPEG, PNG and GIF; everything else is converted, and big pictures shrink. */
    static byte[] convert(byte[] in, String[] type) {
        BitmapFactory.Options o = new BitmapFactory.Options();
        o.inJustDecodeBounds = true;
        BitmapFactory.decodeByteArray(in, 0, in.length, o);
        if (o.outWidth <= 0) return null;
        boolean ok = "image/jpeg".equals(o.outMimeType) || "image/png".equals(o.outMimeType) || "image/gif".equals(o.outMimeType);
        if (ok && o.outWidth <= 800 && o.outHeight <= 1600) return null;
        o.inJustDecodeBounds = false;
        o.inSampleSize = 1;
        while (o.outWidth / o.inSampleSize > 800 || o.outHeight / o.inSampleSize > 1600) o.inSampleSize *= 2;
        Bitmap b = BitmapFactory.decodeByteArray(in, 0, in.length, o);
        if (b == null) return null;
        ByteArrayOutputStream out = new ByteArrayOutputStream();
        boolean alpha = b.hasAlpha();
        b.compress(alpha ? Bitmap.CompressFormat.PNG : Bitmap.CompressFormat.JPEG, 80, out);
        type[0] = alpha ? "image/png" : "image/jpeg";
        return out.toByteArray();
    }

    private void startSound() {
        if (sound != null && sound.isAlive()) return;
        sound = new Thread(() -> {
            int min = AudioTrack.getMinBufferSize(44100, AudioFormat.CHANNEL_OUT_STEREO, AudioFormat.ENCODING_PCM_16BIT);
            AudioTrack t = new AudioTrack.Builder()
                    .setAudioAttributes(new AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_MEDIA).build())
                    .setAudioFormat(new AudioFormat.Builder().setSampleRate(44100).setChannelMask(AudioFormat.CHANNEL_OUT_STEREO).setEncoding(AudioFormat.ENCODING_PCM_16BIT).build())
                    .setBufferSizeInBytes(Math.max(min, 16384)).build();
            short[] b = new short[1024];
            int silent = 1000;
            boolean playing = false;
            try {
                while (up) {
                    int n = resumed ? Native.audio(b, 512) : 0;
                    if (n > 0) silent = 0; else silent++;
                    if (silent < 40) { if (!playing) { t.play(); playing = true; } t.write(b, 0, 1024); }
                    else { if (playing) { t.pause(); t.flush(); playing = false; } Thread.sleep(15); }
                    if (silent % 32 == 31) {
                        String ev = Native.event();
                        if (ev != null && ev.startsWith("CALL|")) runOnUiThread(() -> Toast.makeText(this, getString(R.string.fake_call, ev.substring(5)), Toast.LENGTH_SHORT).show());
                    }
                }
            } catch (InterruptedException ignored) { } finally { t.release(); }
        }, "sound");
        sound.start();
    }

    /* ---- panel ---- */
    @Override public void onPanel() {
        String[] items = {getString(R.string.p_keyboard), getString(view.padShown() ? R.string.p_pad_off : R.string.p_pad_on), getString(R.string.p_look),
                getString(R.string.p_call), getString(R.string.p_restart), getString(R.string.p_wipe), getString(R.string.p_about)};
        new AlertDialog.Builder(this).setItems(items, (d, i) -> {
            switch (i) {
                case 0: view.requestFocus(); view.postDelayed(() -> getSystemService(InputMethodManager.class).showSoftInput(view, 0), 150); break;
                case 1: view.setPad(!view.padShown()); prefs.edit().putBoolean("pad", view.padShown()).apply(); break;
                case 2: look(); break;
                case 3: call(); break;
                case 4: restart(); break;
                case 5: new AlertDialog.Builder(this).setMessage(R.string.wipe_ask).setNegativeButton(android.R.string.cancel, null)
                        .setPositiveButton(R.string.p_wipe, (x, y) -> { stopGuest(); userdata.delete(); new File(userdata.getPath() + ".sd").delete(); applySkin(); }).show(); break;
                default: new AlertDialog.Builder(this).setTitle("m3droid " + version()).setMessage(R.string.about).setPositiveButton(android.R.string.ok, null).show();
            }
        }).show();
    }

    private String version() { try { return getPackageManager().getPackageInfo(getPackageName(), 0).versionName; } catch (Exception e) { return ""; } }

    private void look() {
        new AlertDialog.Builder(this).setTitle(R.string.p_look).setSingleChoiceItems(R.array.looks, prefs.getInt("look", FULL), (d, i) -> {
            d.dismiss();
            prefs.edit().putInt("look", i).commit();
            restart();
        }).show();
    }

    private void call() {
        EditText t = new EditText(this);
        t.setInputType(InputType.TYPE_CLASS_PHONE);
        t.setText("5551234");
        new AlertDialog.Builder(this).setTitle(R.string.call_from).setView(t).setNegativeButton(android.R.string.cancel, null)
                .setPositiveButton(R.string.call_go, (d, i) -> Native.call(t.getText().toString().replaceAll("[^0-9+]", ""))).show();
    }

    /* ---- lifecycle ---- */
    @SuppressWarnings("deprecation") private void hideBars() {
        if (Build.VERSION.SDK_INT >= 30) {
            WindowInsetsController c = getWindow().getInsetsController();
            if (c != null) { c.hide(WindowInsets.Type.systemBars()); c.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE); }
        } else getWindow().getDecorView().setSystemUiVisibility(View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY | View.SYSTEM_UI_FLAG_FULLSCREEN | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                | View.SYSTEM_UI_FLAG_LAYOUT_STABLE | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION);
    }

    @Override public void onWindowFocusChanged(boolean f) { super.onWindowFocusChanged(f); if (f && view != null) hideBars(); }
    @Override protected void onResume() { super.onResume(); resumed = true; if (up) Native.pause(false); if (view != null) view.setRunning(true); }
    @Override protected void onPause() { super.onPause(); resumed = false; if (view != null) view.setRunning(false); if (up) Native.pause(true); }
    @Override protected void onDestroy() { super.onDestroy(); if (view != null) unregisterReceiver(battery); if (up) stopGuest(); }
}
