package io.github.techguru4lyfe.m3droid;

import java.io.BufferedInputStream;
import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.HttpURLConnection;
import java.net.InetAddress;
import java.net.ServerSocket;
import java.net.Socket;
import java.net.URL;
import java.nio.charset.Charset;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Set;
import java.util.concurrent.ConcurrentHashMap;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/**
 * Stands in for the WAP proxy that m3 has built in (216.155.165.50:8080, long gone).
 * Fetches pages over modern HTTPS and hands them to the 2007 browser as plain HTTP.
 */
final class Gateway implements Runnable {
    interface ImageConverter { /** Returns JPEG/PNG bytes and sets type[0], or null to pass the original through. */ byte[] convert(byte[] in, String[] type); }

    private static final int MAX = 12 << 20;
    private final ServerSocket server;
    private final ImageConverter images;
    private final ExecutorService pool = Executors.newCachedThreadPool(r -> { Thread t = new Thread(r, "gateway"); t.setDaemon(true); return t; });
    private final Set<String> plain = ConcurrentHashMap.newKeySet();

    Gateway(ImageConverter images) throws IOException {
        this.images = images;
        server = new ServerSocket(0, 32, InetAddress.getByName("127.0.0.1"));
        Thread t = new Thread(this, "gateway-accept");
        t.setDaemon(true);
        t.start();
    }

    int port() { return server.getLocalPort(); }

    @Override public void run() {
        while (!server.isClosed()) {
            try { Socket s = server.accept(); pool.execute(() -> serve(s)); } catch (IOException e) { if (server.isClosed()) return; }
        }
    }

    private static String line(InputStream in) throws IOException {
        ByteArrayOutputStream b = new ByteArrayOutputStream();
        for (int c; (c = in.read()) >= 0 && c != '\n'; ) { if (c != '\r') b.write(c); if (b.size() > 16384) throw new IOException("line too long"); }
        return new String(b.toByteArray(), StandardCharsets.ISO_8859_1);
    }

    private static byte[] all(InputStream in, int max) throws IOException {
        ByteArrayOutputStream o = new ByteArrayOutputStream();
        if (in == null) return new byte[0];
        byte[] b = new byte[16384];
        for (int n; (n = in.read(b)) > 0 && o.size() < max; ) o.write(b, 0, n);
        return o.toByteArray();
    }

    private void serve(Socket s) {
        try (Socket sock = s) {
            sock.setSoTimeout(60000);
            InputStream in = new BufferedInputStream(sock.getInputStream());
            OutputStream out = sock.getOutputStream();
            String[] req = line(in).split(" ");
            if (req.length < 2) return;
            List<String[]> head = new ArrayList<>();
            String host = null;
            int len = 0;
            for (String l; !(l = line(in)).isEmpty(); ) {
                int c = l.indexOf(':');
                if (c < 1) continue;
                String k = l.substring(0, c).trim(), v = l.substring(c + 1).trim();
                if (k.equalsIgnoreCase("Host")) host = v;
                else if (k.equalsIgnoreCase("Content-Length")) len = Integer.parseInt(v);
                else if (!k.toLowerCase(Locale.ROOT).matches("connection|proxy-connection|keep-alive|accept-encoding|te|if-none-match|if-modified-since|expect")) head.add(new String[]{k, v});
            }
            if (req[0].equals("CONNECT")) { error(out, 501, "This 2007 browser cannot speak modern HTTPS. Open the address with http:// and the gateway upgrades it."); return; }
            String url = req[1].startsWith("/") ? "http://" + host + req[1] : req[1];
            if (!url.startsWith("http://")) { error(out, 400, "Bad address"); return; }
            byte[] body = null;
            if (len > 0) {
                if (len > MAX) { error(out, 413, "Too large"); return; }
                body = new byte[len];
                for (int o = 0; o < len; ) { int n = in.read(body, o, len - o); if (n < 0) return; o += n; }
            }
            try { fetch(req[0], url, head, body, out); } catch (Exception e) { error(out, 502, String.valueOf(e.getMessage())); }
        } catch (Exception ignored) { }
    }

    private HttpURLConnection open(String method, String url, List<String[]> head, byte[] body) throws IOException {
        HttpURLConnection c = (HttpURLConnection) new URL(url).openConnection();
        c.setInstanceFollowRedirects(false);
        c.setConnectTimeout(12000);
        c.setReadTimeout(30000);
        c.setUseCaches(false);
        c.setRequestMethod(method);
        for (String[] h : head) c.addRequestProperty(h[0], h[0].equalsIgnoreCase("Referer") ? h[1].replaceFirst("^http:", "https:") : h[1]);
        if (body != null) { c.setDoOutput(true); c.setFixedLengthStreamingMode(body.length); try (OutputStream o = c.getOutputStream()) { o.write(body); } }
        c.getResponseCode();
        return c;
    }

    private void fetch(String method, String url, List<String[]> head, byte[] body, OutputStream out) throws IOException {
        URL u = new URL(url);
        boolean upgraded = u.getPort() == -1 && !plain.contains(u.getHost());
        HttpURLConnection c;
        if (upgraded) {
            try { c = open(method, "https" + url.substring(4), head, body); }
            catch (IOException e) { plain.add(u.getHost()); upgraded = false; c = open(method, url, head, body); }
            String loc = c.getHeaderField("Location");
            if (loc != null && loc.equals(url)) { c.disconnect(); plain.add(u.getHost()); upgraded = false; c = open(method, url, head, body); }
        } else c = open(method, url, head, body);

        int code = c.getResponseCode();
        String type = c.getContentType() == null ? "" : c.getContentType(), low = type.toLowerCase(Locale.ROOT);
        byte[] data = method.equals("HEAD") ? new byte[0] : all(code >= 400 ? c.getErrorStream() : c.getInputStream(), MAX);
        if (low.contains("html")) { data = html(data, type, upgraded); type = "text/html; charset=utf-8"; }
        else if (low.contains("css")) data = new String(data, StandardCharsets.ISO_8859_1).replace("https://", "http://").getBytes(StandardCharsets.ISO_8859_1);
        else if (low.startsWith("image/") && images != null) { String[] t = {type}; byte[] d = images.convert(data, t); if (d != null) { data = d; type = t[0]; } }

        StringBuilder h = new StringBuilder("HTTP/1.1 " + code + " " + (c.getResponseMessage() == null ? "OK" : c.getResponseMessage()) + "\r\n");
        for (Map.Entry<String, List<String>> e : c.getHeaderFields().entrySet()) {
            String k = e.getKey();
            if (k == null) continue;
            switch (k.toLowerCase(Locale.ROOT)) {
                case "location": h.append("Location: ").append(e.getValue().get(0).replaceFirst("^https:", "http:")).append("\r\n"); break;
                case "set-cookie": for (String v : e.getValue()) h.append("Set-Cookie: ").append(v.replaceAll("(?i);\\s*(secure|partitioned|samesite=[a-z]+|httponly|priority=[a-z]+)", "")).append("\r\n"); break;
                case "cache-control": case "expires": case "date": case "last-modified": case "content-disposition": h.append(k).append(": ").append(e.getValue().get(0)).append("\r\n"); break;
                default:
            }
        }
        if (!type.isEmpty()) h.append("Content-Type: ").append(type).append("\r\n");
        h.append("Content-Length: ").append(data.length).append("\r\nConnection: close\r\nProxy-Connection: close\r\n\r\n");
        out.write(h.toString().getBytes(StandardCharsets.ISO_8859_1));
        out.write(data);
        out.flush();
    }

    private static final Pattern CHARSET = Pattern.compile("charset\\s*=\\s*[\"']?([\\w-]+)", Pattern.CASE_INSENSITIVE);

    static byte[] html(byte[] raw, String type, boolean stripScripts) {
        Charset cs = StandardCharsets.UTF_8;
        Matcher m = CHARSET.matcher(type);
        boolean f = m.find();
        if (!f) { m = CHARSET.matcher(new String(raw, 0, Math.min(raw.length, 2048), StandardCharsets.ISO_8859_1)); f = m.find(); }
        if (f) try { cs = Charset.forName(m.group(1)); } catch (Exception ignored) { }
        String s = new String(raw, cs);
        if (stripScripts) { // modern scripts only stall a 2007 engine
            s = s.replaceAll("(?is)<script\\b[^>]*>.*?</script\\s*>", "").replaceAll("(?i)</?noscript\\b[^>]*>", "");
            s = s.replaceAll("(?is)<svg\\b.*?</svg\\s*>", "").replaceAll("(?i)<link\\b[^>]*rel=[\"']?(preload|modulepreload|prefetch|preconnect|dns-prefetch|manifest)\\b[^>]*>", "");
        }
        s = s.replaceAll("(?i)<meta\\b[^>]*(charset|content-security-policy)[^>]*>", "").replace("https://", "http://");
        return s.getBytes(StandardCharsets.UTF_8);
    }

    private static void error(OutputStream out, int code, String msg) throws IOException {
        byte[] b = ("<html><head><title>m3droid</title></head><body><h3>Sayfa a\u00e7\u0131lamad\u0131 / Page not available</h3><p>" + msg.replace("<", "&lt;") + "</p></body></html>").getBytes(StandardCharsets.UTF_8);
        out.write(("HTTP/1.1 " + code + " Error\r\nContent-Type: text/html; charset=utf-8\r\nContent-Length: " + b.length + "\r\nConnection: close\r\n\r\n").getBytes(StandardCharsets.ISO_8859_1));
        out.write(b);
        out.flush();
    }
}
