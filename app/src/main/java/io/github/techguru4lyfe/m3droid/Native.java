package io.github.techguru4lyfe.m3droid;

import android.graphics.Bitmap;

final class Native {
    static { System.loadLibrary("m3droid"); }
    private Native() {}
    static native int boot(String dir, String userdata, int w, int h, int tzMinutes, int gatewayPort);
    static native void shutdown();
    static native void pause(boolean paused);
    static native void key(int linuxKey, boolean down);
    static native void touch(int x, int y, boolean down);
    static native void battery(int percent, boolean charging);
    static native void redraw();
    static native void call(String number);
    static native boolean frame(Bitmap b);
    static native int audio(short[] stereo, int frames);
    static native String event();
}
