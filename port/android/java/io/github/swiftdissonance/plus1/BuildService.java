// Makes the game file on the device, from the disc image in the app's folder: what the PC setups do with the same
// recompiler and compiler (port/cmake/zig-kit-build_game.sh --android). Only in the full app (tools/build_android.sh),
// which has both as programs among its libraries: the one place Android lets an app run them from. A service, so that it
// goes on with the screen off; stopped or killed, it goes on from the finished pieces the next time. MIT License.
package io.github.swiftdissonance.plus1;

import android.app.ActivityManager;
import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ServiceInfo;
import android.os.Build;
import android.os.IBinder;
import android.os.PowerManager;
import android.os.SystemClock;
import java.io.File;
import java.io.FileOutputStream;
import java.io.FileWriter;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.io.RandomAccessFile;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Date;
import java.util.List;
import java.util.Locale;

public class BuildService extends Service {
    private static final int PARTS = 96;             // small ones: none takes more than about 650 MB to compile
    private static final long MB = 1 << 20, SPARE = 600 * MB, DISK = 700 * MB;
    private static final String CHANNEL = "build", STOP = "stop";

    // what the start screen shows
    static volatile boolean running;
    static volatile int done;                        // of 1000
    static volatile String says = "";
    static volatile String result;                   // when it is over: null = it worked
    static volatile boolean over;                    // ... and nobody has looked yet

    static File program(Context c, String name) { return new File(c.getApplicationInfo().nativeLibraryDir, name); }
    static boolean able(Context c) { return program(c, "libzig.so").exists() && program(c, "librecomp.so").exists(); }
    static void start(Context c) { c.startForegroundService(new Intent(c, BuildService.class)); }
    static void stop(Context c) { c.startService(new Intent(c, BuildService.class).setAction(STOP)); }

    private final List<Process> kids = new ArrayList<>();
    private volatile boolean stopped;
    private PowerManager.WakeLock awake;
    private FileWriter log;
    private long t0;

    private static final class Problem extends Exception { Problem(String s) { super(s); } }

    @Override public IBinder onBind(Intent i) { return null; }

    @Override public int onStartCommand(Intent i, int flags, int id) {
        if (i != null && STOP.equals(i.getAction())) {
            halt();
            if (!running) stopSelf();
            return START_NOT_STICKY;
        }
        NotificationManager m = getSystemService(NotificationManager.class);
        m.createNotificationChannel(new NotificationChannel(CHANNEL, "Building the game", NotificationManager.IMPORTANCE_LOW));
        if (Build.VERSION.SDK_INT >= 29) startForeground(1, notice(), ServiceInfo.FOREGROUND_SERVICE_TYPE_DATA_SYNC);
        else startForeground(1, notice());
        if (running) return START_NOT_STICKY;
        running = true;
        over = false;
        stopped = false;
        result = null;
        tell(0, "Starting…");
        awake = getSystemService(PowerManager.class).newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "plus1:build");
        awake.acquire(3 * 60 * 60 * 1000L);
        new Thread(this::run, "build").start();
        return START_NOT_STICKY;
    }
    @Override public void onDestroy() { halt(); super.onDestroy(); }
    public void onTimeout(int id, int type) { halt(); }        // Android 15: six hours are enough

    private void halt() {
        stopped = true;
        synchronized (kids) { for (Process p : kids) p.destroyForcibly(); }
    }

    private Notification notice() {
        PendingIntent open = PendingIntent.getActivity(this, 0, new Intent(this, SetupActivity.class), PendingIntent.FLAG_IMMUTABLE);
        return new Notification.Builder(this, CHANNEL).setSmallIcon(android.R.drawable.stat_sys_download).setContentTitle("Building the game")
                .setContentText(says).setProgress(1000, done, done == 0).setOngoing(true).setOnlyAlertOnce(true).setContentIntent(open).build();
    }
    private void tell(int permille, String s) {
        done = permille;
        if (s.equals(says)) return;
        says = s;
        getSystemService(NotificationManager.class).notify(1, notice());
    }
    private void note(String s) {
        try {
            log.write(String.format(Locale.ROOT, "%6.1f s  %s\n", (SystemClock.elapsedRealtime() - t0) / 1000.0, s));
            log.flush();
        } catch (IOException e) { /* only the log */ }
    }

    private void run() {
        String wrong;
        t0 = SystemClock.elapsedRealtime();
        File logs = new File(GameActivity.outside(this), "logs");
        logs.mkdirs();
        try (FileWriter w = new FileWriter(new File(logs, "build_log.txt"))) {
            log = w;
            note(new Date() + ", " + Build.MANUFACTURER + " " + Build.MODEL + ", Android " + Build.VERSION.RELEASE + ", " + Build.SUPPORTED_ABIS[0]);
            try {
                make();
                wrong = null;
                note("done");
            } catch (Exception e) {
                wrong = stopped ? "The build was stopped. It goes on from there the next time."
                      : e instanceof Problem ? e.getMessage() : "The build did not work: " + e;
                note(wrong);
            }
        } catch (IOException e) { wrong = "The build log could not be written: " + e.getMessage(); }
        result = wrong;
        running = false;
        over = true;
        if (awake.isHeld()) awake.release();
        stopForeground(STOP_FOREGROUND_REMOVE);
        stopSelf();
    }

    // ---- the steps

    private void make() throws Exception {
        File dir = new File(getFilesDir(), "build"), gen = new File(dir, "gen"), obj = new File(dir, "obj"), cc = new File(dir, "cc");
        File eboot = new File(dir, "EBOOT.BIN"), stamp = new File(dir, "emitted.txt"), disc = new File(getFilesDir(), "disc.iso");
        String abi = new String(asset("abi.txt"), StandardCharsets.US_ASCII).trim();
        String want = abi + " " + disc.length() + " " + disc.lastModified() + " " + PARTS;
        boolean more = stamp.exists() && want.equals(new String(Files.readAllBytes(stamp.toPath()), StandardCharsets.US_ASCII));
        if (!more) drop(dir);
        for (File d : new File[] { gen, obj, cc }) if (!d.isDirectory() && !d.mkdirs()) throw new IOException("no folder " + d);
        if (!more && dir.getUsableSpace() < DISK) throw new Problem("Not enough free space: building needs " + DISK / MB + " MB for a while.");

        File[] old = obj.listFiles((d, n) -> !n.endsWith(".o"));       // what a stop left half done
        if (old != null) for (File f : old) f.delete();

        tell(5, "Getting ready…");
        for (String f : new String(asset("compiler/files.txt"), StandardCharsets.UTF_8).split("\n")) {
            File to = new File(cc, f);
            to.getParentFile().mkdirs();
            try (OutputStream o = new FileOutputStream(to)) { o.write(asset("compiler/" + f)); }
        }
        if (!more) {
            if (!Native.takeEboot(disc.getPath(), eboot.getPath())) throw new Problem("The disc image cannot be read. Choose it again.");
            tell(10, "Recompiling the game's program…");
            List<String> c = new ArrayList<>(Arrays.asList(program(this, "librecomp.so").getPath(), "emit", eboot.getPath(), gen.getPath(), "recomp"));
            for (String s : new String[] { "hooks", "fixes", "switches", "fps30", "siteload" }) { c.add("--" + s); c.add(cc + "/inputs/" + s + ".txt"); }
            c.addAll(Arrays.asList("--hook-all", "--parts", "" + PARTS));
            File out = new File(dir, "emit.txt");
            int r = call(c, out);
            eboot.delete();
            if (r != 0) { note(tail(out)); throw new Problem("The game's program could not be recompiled (" + r + "). Save the logs: they say more."); }
            try (OutputStream o = new FileOutputStream(stamp)) { o.write(want.getBytes(StandardCharsets.US_ASCII)); }
            note("recompiled");
        }
        compile(gen, obj, cc);
        tell(980, "Putting it together…");
        link(dir, obj, cc, abi);
        drop(dir);
    }

    private long weight(File f) { return f.getName().equals("recomp_funcs.c") ? f.length() / 3 : f.length(); }    // tables, most of it
    private long needs(File f) { return 110 * MB + weight(f) * 165; }
    private long free() {
        ActivityManager.MemoryInfo i = new ActivityManager.MemoryInfo();
        getSystemService(ActivityManager.class).getMemoryInfo(i);
        return i.availMem - i.threshold;
    }

    private void compile(File gen, File obj, File cc) throws Exception {
        File[] all = gen.listFiles((d, n) -> n.endsWith(".c"));
        if (all == null || all.length == 0) throw new IOException("nothing to compile");
        Arrays.sort(all, (a, b) -> Long.compare(weight(b), weight(a)));
        ArrayDeque<File> left = new ArrayDeque<>();
        long total = 0, had = 0;
        for (File f : all) { total += weight(f); if (object(obj, f).exists()) had += weight(f); else left.add(f); }
        int cores = Runtime.getRuntime().availableProcessors(), workers = Math.max(1, Math.min(8, cores - 1));
        note(all.length + " pieces, " + left.size() + " to do; " + cores + " cores, " + free() / MB + " MB of memory free");
        Pool p = new Pool(left, gen, obj, cc, total, had, free() - SPARE);
        for (int round = 0; ; round++) {
            Thread[] t = new Thread[round == 0 ? workers : 1];       // what Android stopped for want of memory: one at a time
            for (int i = 0; i < t.length; i++) { t[i] = new Thread(p); t[i].start(); }
            for (Thread x : t) x.join();
            if (stopped) throw new IOException("stopped");
            if (p.failed.isEmpty()) break;
            note(p.failed.size() + " pieces failed");
            if (round == 2) throw new Problem("Part of the game could not be compiled. This is most often too little free memory: close other apps, or restart the device, and build again. What is done is kept.");
            left.addAll(p.failed);
            p.failed.clear();
        }
        note("compiled");
    }
    private static File object(File obj, File c) { return new File(obj, c.getName().replace(".c", ".o")); }

    /** Takes pieces while there is memory for one more; one always runs. */
    private final class Pool implements Runnable {
        final ArrayDeque<File> left;
        final List<File> failed = new ArrayList<>();
        final File gen, obj, cc;
        final long total, had, room, began = SystemClock.elapsedRealtime();
        long made, used;
        int active;
        Pool(ArrayDeque<File> left, File gen, File obj, File cc, long total, long had, long room) {
            this.left = left; this.gen = gen; this.obj = obj; this.cc = cc; this.total = total; this.had = had; this.room = room;
        }
        @Override public void run() {
            for (;;) {
                File f;
                synchronized (this) {
                    while (!stopped && !left.isEmpty() && active > 0 && (used + needs(left.peek()) > room || free() < SPARE / 2))
                        try { wait(1000); } catch (InterruptedException e) { return; }
                    if (stopped || left.isEmpty()) return;
                    f = left.poll();
                    active++;
                    used += needs(f);
                    show();
                }
                boolean ok = false;
                try { ok = one(f); } catch (Exception e) { note(f.getName() + ": " + e); }
                synchronized (this) {
                    active--;
                    used -= needs(f);
                    if (ok) made += weight(f); else if (!stopped) failed.add(f);
                    show();
                    notifyAll();
                }
            }
        }
        boolean one(File f) throws Exception {
            File to = object(obj, f), part = new File(to.getPath() + ".part"), out = new File(to.getPath() + ".txt");
            List<String> c = new ArrayList<>();
            for (String a : lines(cc, "cc.txt")) c.add(a.replace("{cc}", cc.getPath()).replace("{gen}", gen.getPath()).replace("{in}", f.getPath()).replace("{out}", part.getPath()));
            int r = zig(c, out);
            if (r == 0 && part.length() > 0 && part.renameTo(to)) { out.delete(); return true; }
            if (!stopped) note(f.getName() + " failed (" + r + "), " + free() / MB + " MB free, " + active + " at once\n" + tail(out));
            part.delete();
            return false;
        }
        void show() {
            double at = (double) (had + made) / total;
            long s = (SystemClock.elapsedRealtime() - began) / 1000;
            String more = "";
            if (made > total / 20 && s > 15) {
                long m = Math.round(s * (double) (total - had - made) / made / 60);
                more = m < 1 ? "  ·  less than a minute left" : "  ·  about " + m + (m == 1 ? " minute left" : " minutes left");
            }
            tell(30 + (int) (at * 940), String.format(Locale.ROOT, "Compiling the game: %d%%%s", (int) (at * 100), more));
        }
    }

    private void link(File dir, File obj, File cc, String abi) throws Exception {
        File part = new File(dir, "game.plus1"), out = new File(dir, "link.txt"), to = new File(getFilesDir(), "game.plus1");
        List<String> c = new ArrayList<>();
        for (String a : lines(cc, "ld.txt"))
            if (a.equals("{objects}")) {
                File[] o = obj.listFiles((d, n) -> n.endsWith(".o"));
                Arrays.sort(o);
                for (File f : o) c.add(f.getPath());
            } else c.add(a.replace("{cc}", cc.getPath()).replace("{out}", part.getPath()));
        int r = zig(c, out);
        if (r != 0) { note(tail(out)); throw new Problem("The game file could not be put together (" + r + "). Save the logs: they say more."); }
        try (RandomAccessFile f = new RandomAccessFile(part, "rw")) {       // as port/cmake/GameAbi.cmake says
            f.seek(f.length());
            f.write(String.format(Locale.ROOT, "%-63s\n", "PLUS1GAME1 " + abi).getBytes(StandardCharsets.US_ASCII));
        }
        note("linked: " + part.length() / MB + " MB");
        part.setReadOnly();                          // Android wants that of code
        if (to.exists() && !to.delete()) throw new IOException("the old file could not be replaced");
        if (!part.renameTo(to)) throw new IOException("the file could not be put in place");
    }

    // ---- programs and files

    private volatile boolean guarded;                // Android refuses something the compiler does: port/android/guard.c
    private int zig(List<String> args, File out) throws Exception {
        String prog = program(this, "libzig.so").getPath(), guard = program(this, "libguard.so").getPath();
        for (;;) {
            boolean g = guarded;
            List<String> c = new ArrayList<>(g ? Arrays.asList(guard, prog) : Arrays.asList(prog));
            c.addAll(args);
            int r = call(c, out);
            if (g || r != 128 + 31 /* SIGSYS */) return r;
            if (!guarded) note("Android refuses a system call: with the guard");
            guarded = true;
        }
    }
    private int call(List<String> cmd, File out) throws Exception {
        ProcessBuilder b = new ProcessBuilder(cmd).directory(new File(getFilesDir(), "build")).redirectErrorStream(true).redirectOutput(out);
        b.environment().put("TMPDIR", getCacheDir().getPath());
        b.environment().put("HOME", getCacheDir().getPath());
        Process p;
        synchronized (kids) {
            if (stopped) throw new IOException("stopped");
            p = b.start();
            kids.add(p);
        }
        try { return p.waitFor(); } finally { synchronized (kids) { kids.remove(p); } p.destroy(); }
    }
    private static List<String> lines(File cc, String name) throws IOException { return Files.readAllLines(new File(cc, name).toPath()); }
    private byte[] asset(String name) throws IOException {
        try (InputStream in = getAssets().open(name)) {
            java.io.ByteArrayOutputStream o = new java.io.ByteArrayOutputStream();
            byte[] b = new byte[65536];
            for (int k; (k = in.read(b)) >= 0; ) o.write(b, 0, k);
            return o.toByteArray();
        }
    }
    private static String tail(File f) {
        try {
            byte[] b = Files.readAllBytes(f.toPath());
            return new String(b, Math.max(0, b.length - 2000), Math.min(2000, b.length), StandardCharsets.UTF_8);
        } catch (IOException e) { return ""; }
    }
    private static void drop(File f) {
        File[] in = f.listFiles();
        if (in != null) for (File x : in) drop(x);
        f.delete();
    }
}
