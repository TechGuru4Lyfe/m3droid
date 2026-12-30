package io.github.techguru4lyfe.m3droid;

import java.io.BufferedInputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.nio.file.Files;
import java.nio.file.StandardCopyOption;
import java.security.MessageDigest;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;

/** Downloads the m3-rc20a SDK from Google's server and unpacks the system images. */
final class Images {
    static final String URL = "https://dl.google.com/android/archives/android_sdk_windows_m3-rc20a.zip";
    static final String SHA256 = "6515b9409740abe6fee3b0f878b7d16122f1b71266331db282ea2faefcbeeb5e";
    static final long SIZE = 59556028;

    interface Progress { void at(int percent); }

    private Images() {}

    static boolean ready(File dir) { return new File(dir, "done").exists(); }

    static void install(File dir, File cache, Progress p) throws Exception {
        File zip = new File(cache, "m3.zip");
        for (int attempt = 0; ; attempt++) {
            try { download(zip, p); break; } catch (IOException e) { if (attempt == 2) throw e; Thread.sleep(1500); }
        }
        MessageDigest md = MessageDigest.getInstance("SHA-256");
        byte[] buf = new byte[1 << 16];
        try (InputStream in = new FileInputStream(zip)) { for (int n; (n = in.read(buf)) > 0; ) md.update(buf, 0, n); }
        StringBuilder hex = new StringBuilder();
        for (byte b : md.digest()) hex.append(String.format("%02x", b & 255));
        if (!hex.toString().equals(SHA256)) { zip.delete(); throw new IOException("SHA-256 mismatch"); }
        String root = "android_sdk_windows_m3-rc20a/tools/lib/images/";
        try (ZipInputStream in = new ZipInputStream(new BufferedInputStream(new FileInputStream(zip)))) {
            for (ZipEntry e; (e = in.getNextEntry()) != null; ) {
                String name = e.getName();
                if (e.isDirectory() || !name.startsWith(root)) continue;
                String rel = name.substring(root.length());
                if (rel.contains("..")) continue;
                File out = new File(dir, rel);
                out.getParentFile().mkdirs();
                try (OutputStream o = new FileOutputStream(out)) { for (int n; (n = in.read(buf)) > 0; ) o.write(buf, 0, n); }
            }
        }
        if (!new File(dir, "system.img").exists()) throw new IOException("system.img missing");
        new File(dir, "done").createNewFile();
        zip.delete();
    }

    private static void download(File zip, Progress p) throws IOException {
        long have = zip.length();
        if (have == SIZE) return;
        if (have > SIZE) { zip.delete(); have = 0; }
        HttpURLConnection c = (HttpURLConnection) new URL(URL).openConnection();
        c.setConnectTimeout(20000);
        c.setReadTimeout(30000);
        if (have > 0) c.setRequestProperty("Range", "bytes=" + have + "-");
        int code = c.getResponseCode();
        if (code != 200 && code != 206) throw new IOException("HTTP " + code);
        if (code == 200) have = 0;
        byte[] buf = new byte[1 << 16];
        try (InputStream in = c.getInputStream(); OutputStream o = new FileOutputStream(zip, have > 0)) {
            for (int n; (n = in.read(buf)) > 0; ) { o.write(buf, 0, n); have += n; p.at((int) (have * 100 / SIZE)); }
        }
        if (have != SIZE) throw new IOException("incomplete download");
    }

    static void freshUserdata(File dir, File data) throws IOException {
        Files.copy(new File(dir, "userdata.img").toPath(), data.toPath(), StandardCopyOption.REPLACE_EXISTING);
    }
}
