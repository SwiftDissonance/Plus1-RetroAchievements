// What the game's C side (port/host/android.c) and the app ask of each other. MIT License.
package io.github.swiftdissonance.plus1;

import android.content.Context;
import android.content.Intent;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.nio.charset.StandardCharsets;

final class Native {
    static { System.loadLibrary("plus1"); }
    static volatile Context app;

    static void load() { }

    /** Hands a part of an answer's body on; 0: no more is wanted. */
    static native int httpData(long ctx, byte[] data, int n);
    /** null: the game's English disc; else what is wrong with the file. */
    static native String checkDisc(String path);
    /** The game's program from the disc, into a file of its own. */
    static native boolean takeEboot(String disc, String to);

    /** One request, on the caller's thread. The HTTP status, or -1. Redirects only from https to https. */
    static int http(String url, String post, String type, String agent, long ctx) {
        HttpURLConnection c = null;
        try {
            URL u = new URL(url);
            for (int hop = 0; hop < 6; hop++) {
                if (!"https".equals(u.getProtocol())) return -1;
                c = (HttpURLConnection) u.openConnection();
                c.setInstanceFollowRedirects(false);
                c.setConnectTimeout(15000);
                c.setReadTimeout(30000);
                c.setRequestProperty("User-Agent", agent);
                if (post != null) {
                    byte[] b = post.getBytes(StandardCharsets.UTF_8);
                    c.setRequestMethod("POST");
                    c.setDoOutput(true);
                    c.setRequestProperty("Content-Type", type != null ? type : "application/x-www-form-urlencoded");
                    c.setFixedLengthStreamingMode(b.length);
                    try (OutputStream o = c.getOutputStream()) { o.write(b); }
                }
                int status = c.getResponseCode();
                String to = c.getHeaderField("Location");
                if (post == null && to != null && (status == 301 || status == 302 || status == 303 || status == 307 || status == 308)) {
                    c.disconnect();
                    u = new URL(u, to);
                    continue;
                }
                boolean whole = post != null || status == 200;      // the achievements' server says why in the body
                InputStream in = status >= 400 ? c.getErrorStream() : c.getInputStream();
                if (in != null) try {
                    byte[] b = new byte[65536];
                    for (int n; whole && (n = in.read(b)) >= 0; ) if (n > 0 && httpData(ctx, b, n) == 0) break;
                } finally { in.close(); }
                return status;
            }
            return -1;
        } catch (Exception e) {
            android.util.Log.w("plus1", "http: " + e);
            return -1;
        } finally {
            if (c != null) c.disconnect();
        }
    }

    private static boolean toSetup(String extra, String value) {
        Context c = app;
        if (c == null) return false;
        c.startActivity(new Intent(c, SetupActivity.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK).putExtra(extra, value));
        return true;
    }
    /** A downloaded and checked update: the start screen gives it to Android. */
    static boolean install(String apk) { return toSetup("install", apk); }
    static void restart() { toSetup("play", "again"); }
}
