// The start screen: the two files from the PC, saves in and out, updates, and Play. MIT License.
package io.github.swiftdissonance.plus1;

import android.app.Activity;
import android.app.ActivityManager;
import android.app.AlertDialog;
import android.app.PendingIntent;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.content.pm.PackageInstaller;
import android.database.Cursor;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.provider.OpenableColumns;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowInsets;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.ScrollView;
import android.widget.TextView;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.io.RandomAccessFile;
import java.nio.charset.StandardCharsets;
import java.text.SimpleDateFormat;
import java.util.Date;
import java.util.Locale;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;
import java.util.zip.ZipOutputStream;

public class SetupActivity extends Activity {
    private static final int PICK_GAME = 1, PICK_DISC = 2, SAVE_OUT = 3, SAVE_IN = 4, LOGS_OUT = 5;
    private static final String SAVE = "NPJH50332", INSTALLED = "io.github.swiftdissonance.plus1.INSTALLED";
    private static final int WHITE = 0xFFFFFFFF, TEXT = 0xFFEAF4FF, DIM = 0xFFA3BBD6, GREEN = 0xFF6BE06B, AMBER = 0xFFFFC83C, RED = 0xFFFF6A62;

    private final Handler ui = new Handler(Looper.getMainLooper());
    private TextView gameSays, discSays, note;
    private ScrollView scroll;
    private Button buildButton, gameButton, discButton, play, saveOut, saveIn, logs;
    private ProgressBar bar;
    private boolean ready;                            // both files are there, and fit
    private boolean busy, full;                       // full: this app can build the game file itself (BuildService)
    private BroadcastReceiver installer;

    private File game() { return new File(getFilesDir(), "game.plus1"); }
    private File disc() { return new File(getFilesDir(), "disc.iso"); }
    private File outside() { return GameActivity.outside(this); }
    private File saves() { return new File(outside(), "GameData/ms/PSP/SAVEDATA/" + SAVE); }

    // ---- the screen

    private int dp(float v) { return Math.round(v * getResources().getDisplayMetrics().density); }
    private TextView text(ViewGroup in, String s, float size, int color, boolean bold) {
        TextView t = new TextView(this);
        t.setText(s);
        t.setTextSize(size);
        t.setTextColor(color);
        if (bold) t.setTypeface(t.getTypeface(), android.graphics.Typeface.BOLD);
        in.addView(t);
        return t;
    }
    private Button button(ViewGroup in, String s, Runnable go) {
        Button b = new Button(this);
        b.setText(s);
        b.setAllCaps(false);
        b.setTextSize(16);
        b.setTextColor(WHITE);
        b.setBackgroundResource(R.drawable.button);
        b.setOnClickListener(v -> go.run());
        LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        p.setMargins(0, dp(8), dp(10), 0);
        b.setPadding(dp(18), dp(8), dp(18), dp(8));
        in.addView(b, p);
        return b;
    }
    private LinearLayout panel(ViewGroup in, String title) {
        LinearLayout l = new LinearLayout(this);
        l.setOrientation(LinearLayout.VERTICAL);
        l.setBackgroundResource(R.drawable.panel);
        l.setPadding(dp(18), dp(12), dp(18), dp(14));
        LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        p.setMargins(0, dp(12), 0, 0);
        in.addView(l, p);
        text(l, title, 17, WHITE, true);
        return l;
    }
    private LinearLayout row(ViewGroup in) {
        LinearLayout l = new LinearLayout(this);
        in.addView(l);
        return l;
    }

    private String version() {
        try { return getPackageManager().getPackageInfo(getPackageName(), 0).versionName; } catch (Exception e) { return "?"; }
    }

    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        Native.app = getApplicationContext();
        scroll = new ScrollView(this);
        LinearLayout all = new LinearLayout(this);
        all.setOrientation(LinearLayout.VERTICAL);
        LinearLayout middle = new LinearLayout(this);
        middle.setGravity(Gravity.CENTER_HORIZONTAL);
        int wide = Math.min(getResources().getDisplayMetrics().widthPixels, dp(620));
        middle.addView(all, new LinearLayout.LayoutParams(wide, ViewGroup.LayoutParams.WRAP_CONTENT));
        scroll.addView(middle, new ViewGroup.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        scroll.setOnApplyWindowInsetsListener((v, in) -> {
            v.setPadding(in.getSystemWindowInsetLeft(), in.getSystemWindowInsetTop(), in.getSystemWindowInsetRight(), in.getSystemWindowInsetBottom());
            return in;
        });
        all.setPadding(dp(16), dp(14), dp(16), dp(24));
        text(all, "∞+1", 30, WHITE, true);
        text(all, "Phantasy Star Portable 2 Infinity, with RetroAchievements  ·  " + version(), 13, DIM, false);

        play = button(all, "Play", this::next);
        play.setTextSize(20);
        play.getLayoutParams().width = ViewGroup.LayoutParams.MATCH_PARENT;
        note = text(all, "", 14, AMBER, false);
        note.setPadding(0, dp(8), 0, 0);
        bar = new ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal);
        bar.setMax(1000);
        bar.setVisibility(View.GONE);
        all.addView(bar, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(18)));

        LinearLayout p = panel(all, "Your files");
        full = BuildService.able(this);
        text(p, full ? "Nothing of the game is in this app. Choose your own disc image, with the English patch, and this device builds the game from it: "
                + "once, for some minutes. Plug it in, and close other apps first."
                : "Both come from your own disc, and this app has neither. On your PC, run the setup of this version, tick "
                + "“Also make the game file for the Android app”, and copy the two files it names from the game's folder to this phone. "
                + "Without a PC, get the larger app, InfinityPlus1-Android-Full.apk: it makes the game file itself.", 14, DIM, false);
        if (full) discPart(p);
        gameSays = text(p, "", 15, TEXT, false);
        gameSays.setPadding(0, dp(12), 0, 0);
        LinearLayout g = row(p);
        if (full) buildButton = button(g, "Build again", this::build);
        gameButton = button(g, "", () -> pick(PICK_GAME));
        if (!full) discPart(p);

        p = panel(all, "Your save");
        text(p, "As a .zip, to take it to your PC and back. On the PC, unpack it and put the " + SAVE + " folder next to the game: it takes it in "
                + "when it is the newer one. The other way, zip that folder from GameData/ms/PSP/SAVEDATA.", 14, DIM, false);
        LinearLayout r = row(p);
        saveOut = button(r, "Export", () -> create(SAVE_OUT, "application/zip", "PSP2i save " + today() + ".zip"));
        saveIn = button(r, "Import", () -> pick(SAVE_IN));

        p = panel(all, "If something goes wrong");
        text(p, "The logs say what happened. They hold no password.", 14, DIM, false);
        logs = button(row(p), "Save the logs", () -> create(LOGS_OUT, "application/zip", "InfinityPlus1 logs " + today() + ".zip"));
        setContentView(scroll);
        play.requestFocus();
        look();
        handle(getIntent());
    }
    private void discPart(ViewGroup p) {
        discSays = text(p, "", 15, TEXT, false);
        discSays.setPadding(0, dp(12), 0, 0);
        discButton = button(p, "", () -> pick(PICK_DISC));
    }
    private static String today() { return new SimpleDateFormat("yyyy-MM-dd", Locale.ROOT).format(new Date()); }
    private static String size(long n) { return n >= 1 << 30 ? String.format(Locale.ROOT, "%.1f GB", n / 1073741824.0) : (n >> 20) + " MB"; }

    /** What is there, and what can be done. */
    private void look() {
        String g = game().exists() ? checkGame(game()) : "";
        boolean haveDisc = disc().exists();
        boolean building = BuildService.running;
        gameSays.setText(g == null ? "✓  Game file" : g.isEmpty() ? (full ? "2.  The game, built from it" : "1.  The game file: InfinityPlus1-Android.plus1") : (full ? "2.  " : "1.  ") + g);
        gameSays.setTextColor(g == null ? GREEN : g.isEmpty() ? TEXT : AMBER);
        gameButton.setText(full ? "Use one made on a PC" : g == null ? "Choose another" : "Choose the game file");
        if (full) {
            buildButton.setVisibility(g == null && !building ? View.VISIBLE : View.GONE);       // else it is the big one
            buildButton.setEnabled(!busy && haveDisc);
        }
        discSays.setText(haveDisc ? "✓  Disc image (" + size(disc().length()) + ")" : full ? "1.  Your English disc image (.iso)" : "2.  The disc image: the .iso in the game's folder on your PC");
        discSays.setTextColor(haveDisc ? GREEN : TEXT);
        discButton.setText(haveDisc ? "Choose another" : "Choose the disc image");
        boolean busy = this.busy || building;
        ready = !busy && g == null && haveDisc;
        play.setText(building ? "Stop building" : !full || (g == null && haveDisc) ? "Play" : haveDisc ? "Build the game" : "Choose your disc image");
        play.setEnabled(ready || building || (full && !busy));
        File[] s = saves().listFiles();
        saveOut.setEnabled(!busy && s != null && s.length > 0);
        for (Button b : new Button[] { gameButton, discButton, saveIn, logs }) b.setEnabled(!busy);
    }
    private void say(String s, int color) {
        note.setText(s);
        note.setTextColor(color);
        if (!s.isEmpty()) scroll.smoothScrollTo(0, 0);      // where it is
    }

    @Override protected void onResume() { super.onResume(); if (!busy) look(); ui.removeCallbacks(watch); watch.run(); }
    @Override protected void onPause() { super.onPause(); ui.removeCallbacks(watch); }
    @Override protected void onNewIntent(Intent i) { super.onNewIntent(i); handle(i); }
    private void handle(Intent i) {
        String apk = i.getStringExtra("install"), again = i.getStringExtra("play");
        i.removeExtra("install");
        i.removeExtra("play");
        if (apk != null) install(new File(apk));
        else if (again != null) ui.postDelayed(() -> playAgain(40), 300);
    }

    // ---- building the game here (the full app)

    private void build() {
        if (BuildService.running) { BuildService.stop(this); return; }
        if (busy) return;
        if (Build.VERSION.SDK_INT >= 33) requestPermissions(new String[] { "android.permission.POST_NOTIFICATIONS" }, 1);     // its progress; it works without
        BuildService.start(this);
        ui.removeCallbacks(watch);
        ui.postDelayed(watch, 300);
    }
    private boolean watched;
    private final Runnable watch = new Runnable() {
        @Override public void run() {
            boolean on = BuildService.running;
            if (on) {
                if (!watched) {
                    getWindow().addFlags(android.view.WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
                    bar.setVisibility(View.VISIBLE);
                    look();
                    say(BuildService.says, TEXT);
                }
                note.setText(BuildService.says);
                bar.setProgress(BuildService.done);
            } else {
                if (watched) { getWindow().clearFlags(android.view.WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON); bar.setVisibility(View.GONE); look(); }
                if (BuildService.over) {
                    BuildService.over = false;
                    look();
                    say(BuildService.result == null ? "The game is built. Have fun!" : BuildService.result, BuildService.result == null ? GREEN : AMBER);
                    play.requestFocus();
                }
            }
            watched = on;
            ui.postDelayed(this, 500);
        }
    };

    // ---- playing

    /** The big button: what comes next. */
    private void next() {
        look();
        if (BuildService.running || (full && !busy && !ready && disc().exists())) build();
        else if (full && !busy && !ready) pick(PICK_DISC);
        else play();
    }
    private void play() {
        look();
        if (!ready) return;
        say("", AMBER);
        startActivity(new Intent(this, GameActivity.class));
    }
    private void playAgain(int tries) {            // once the game's process is gone
        ActivityManager m = (ActivityManager) getSystemService(ACTIVITY_SERVICE);
        boolean there = false;
        if (m.getRunningAppProcesses() != null)
            for (ActivityManager.RunningAppProcessInfo p : m.getRunningAppProcesses()) there |= p.processName.endsWith(":game");
        if (there && tries > 0) ui.postDelayed(() -> playAgain(tries - 1), 150);
        else play();
    }

    // ---- files in and out

    private void pick(int what) {
        Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*");
        ask(i, what);
    }
    private void create(int what, String type, String name) {
        ask(new Intent(Intent.ACTION_CREATE_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType(type).putExtra(Intent.EXTRA_TITLE, name), what);
    }
    private void ask(Intent i, int what) {
        try { startActivityForResult(i, what); } catch (Exception e) { say("This phone has no file picker: " + e.getMessage(), RED); }
    }

    private interface Job { String run() throws Exception; }       // what to say, or null
    private void work(String doing, Job job) {
        busy = true;
        look();
        say(doing, TEXT);
        bar.setProgress(0);
        bar.setVisibility(View.VISIBLE);
        getWindow().addFlags(android.view.WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        new Thread(() -> {
            String s;
            int c = GREEN;
            try { s = job.run(); } catch (Exception e) { s = e instanceof Problem ? e.getMessage() : "That did not work: " + e; c = RED; }
            final String say = s;
            final int color = c;
            ui.post(() -> {
                busy = false;
                bar.setVisibility(View.GONE);
                getWindow().clearFlags(android.view.WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
                say(say == null ? "" : say, color);
                look();
            });
        }).start();
    }
    private static final class Problem extends Exception { Problem(String s) { super(s); } }

    @Override protected void onActivityResult(int what, int result, Intent data) {
        super.onActivityResult(what, result, data);
        final Uri u = result == RESULT_OK && data != null ? data.getData() : null;
        if (u == null || busy) return;
        switch (what) {
        case PICK_GAME: work("Copying the game file…", () -> { take(u, game(), this::checkGame, "This is not the phone's game file. It is called InfinityPlus1-Android.plus1."); return "The game file is in place."; }); break;
        case PICK_DISC: work("Copying the disc image…", () -> { take(u, disc(), f -> Native.checkDisc(f.getPath()), null); return full && !game().exists() ? "The disc image is in place. Now build the game." : "The disc image is in place. You can delete the one you chose."; }); break;
        case SAVE_OUT:  work("Exporting your save…", () -> { zip(u, saves(), SAVE + "/"); return "Your save is exported."; }); break;
        case SAVE_IN:   work("Importing the save…", () -> importSave(u)); break;
        case LOGS_OUT:  work("Saving the logs…", () -> { zip(u, new File(outside(), "logs"), "logs/"); return "The logs are saved."; }); break;
        default: break;
        }
    }

    private interface Check { String wrong(File f) throws Exception; }
    private long length(Uri u) {
        try (Cursor c = getContentResolver().query(u, new String[] { OpenableColumns.SIZE }, null, null, null)) {
            return c != null && c.moveToFirst() && !c.isNull(0) ? c.getLong(0) : -1;
        } catch (Exception e) { return -1; }
    }
    /** Copies, checks, and only then puts it in place of what was there. */
    private void take(Uri u, File to, Check check, String otherwise) throws Exception {
        long n = length(u), done = 0;
        File part = new File(to.getPath() + ".part");
        if (n > 0 && getFilesDir().getUsableSpace() < n + (64L << 20)) throw new Problem("There is not enough free space: it needs " + size(n) + " more.");
        try {
            try (InputStream in = getContentResolver().openInputStream(u); OutputStream out = new FileOutputStream(part)) {
                if (in == null) throw new IOException("the file could not be opened");
                byte[] b = new byte[1 << 20];
                for (int k; (k = in.read(b)) >= 0; ) {
                    out.write(b, 0, k);
                    done += k;
                    if (n > 0) { final int at = (int) (done * 1000 / n); ui.post(() -> bar.setProgress(at)); }
                }
            }
            String wrong = check.wrong(part);
            if (wrong != null) throw new Problem(wrong.isEmpty() ? otherwise : wrong);
            part.setReadOnly();                   // Android wants that of code
            if (to.exists() && !to.delete()) throw new IOException("the old file could not be replaced");
            if (!part.renameTo(to)) throw new IOException("the file could not be put in place");
        } finally {
            if (part.exists()) part.delete();
        }
    }

    /** null: it fits this app. "": not a game file at all. Its last 64 bytes say (port/cmake/GameAbi.cmake). */
    private String checkGame(File f) {
        try (RandomAccessFile r = new RandomAccessFile(f, "r"); InputStream a = getAssets().open("abi.txt")) {
            byte[] end = new byte[64], id = new byte[16];
            if (r.length() < 128) return "";
            r.seek(r.length() - 64);
            r.readFully(end);
            int n = a.read(id);
            String s = new String(end, StandardCharsets.US_ASCII).trim();
            if (!s.startsWith("PLUS1GAME1 ")) return "";
            if (n == 16 && s.substring(11).equals(new String(id, StandardCharsets.US_ASCII))) return null;
            return full ? "The game has to be built again for this version of the app." : "Your game file is from another version. Run the setup of " + version() + " on your PC again, and choose the new file.";
        } catch (IOException e) { return ""; }
    }

    private void zip(Uri u, File dir, String under) throws Exception {
        File[] files = dir.listFiles();
        if (files == null || files.length == 0) throw new Problem("There is nothing there yet.");
        try (OutputStream o = getContentResolver().openOutputStream(u); ZipOutputStream z = new ZipOutputStream(o)) {
            byte[] b = new byte[65536];
            for (File f : files) {
                if (!f.isFile()) continue;
                ZipEntry e = new ZipEntry(under + f.getName());
                e.setTime(f.lastModified());
                z.putNextEntry(e);
                try (InputStream in = new FileInputStream(f)) { for (int k; (k = in.read(b)) >= 0; ) z.write(b, 0, k); }
                z.closeEntry();
            }
        }
    }
    private static void drop(File dir) {
        File[] files = dir.listFiles();
        if (files != null) for (File f : files) f.delete();
        dir.delete();
    }
    private String importSave(Uri u) throws Exception {
        File to = saves(), part = new File(to.getParentFile(), SAVE + ".part");
        drop(part);
        if (!part.mkdirs()) throw new IOException("the folder could not be made");
        int n = 0;
        long all = 0;
        boolean sfo = false;
        try (ZipInputStream z = new ZipInputStream(getContentResolver().openInputStream(u))) {
            byte[] b = new byte[65536];
            for (ZipEntry e; (e = z.getNextEntry()) != null; ) {
                String[] p = e.getName().replace('\\', '/').split("/");
                if (e.isDirectory() || p.length == 0) continue;
                String name = p[p.length - 1];           // only files, only into the save's folder
                if (p.length > 1 && !p[p.length - 2].equals(SAVE)) continue;
                if (!name.matches("[A-Za-z0-9_][A-Za-z0-9_.-]{0,60}") || ++n > 64) continue;
                sfo |= name.equals("PARAM.SFO");
                File f = new File(part, name);
                try (OutputStream o = new FileOutputStream(f)) {
                    for (int k; (k = z.read(b)) >= 0; ) { all += k; if (all > 64L << 20) throw new Problem("That is too large to be a save."); o.write(b, 0, k); }
                }
                if (e.getTime() > 0) f.setLastModified(e.getTime());
            }
            if (!sfo) throw new Problem("There is no PSP2i save in that file. It has to be a .zip of the " + SAVE + " folder.");
            String was = "";
            if (to.exists()) {
                File keep = new File(outside(), "GameData/ms/PSP/SAVEDATA_BACKUP/" + new SimpleDateFormat("yyyy-MM-dd HH-mm-ss", Locale.ROOT).format(new Date()) + "/" + SAVE);
                keep.getParentFile().mkdirs();
                if (!to.renameTo(keep)) throw new IOException("the save that is there could not be backed up");
                was = " The one that was here is kept in SAVEDATA_BACKUP.";
            }
            if (!part.renameTo(to)) throw new IOException("the save could not be put in place");
            return "The save is imported." + was;
        } finally { drop(part); }
    }

    // ---- an update, downloaded and checked by the game (port/host/update.c)

    private void install(File apk) {
        if (!getPackageManager().canRequestPackageInstalls()) {
            new AlertDialog.Builder(this).setTitle("Install the update")
                .setMessage("Android needs your permission for this app to install its updates. Allow it on the next screen, then choose the update again in the game.")
                .setPositiveButton("Next", (d, w) -> startActivity(new Intent(android.provider.Settings.ACTION_MANAGE_UNKNOWN_APP_SOURCES, Uri.parse("package:" + getPackageName()))))
                .setNegativeButton("Not now", null).show();
            return;
        }
        if (installer == null) {
            installer = new BroadcastReceiver() {
                @Override public void onReceive(Context c, Intent i) {
                    int s = i.getIntExtra(PackageInstaller.EXTRA_STATUS, PackageInstaller.STATUS_FAILURE);
                    if (s == PackageInstaller.STATUS_PENDING_USER_ACTION) {
                        Intent ask = i.getParcelableExtra(Intent.EXTRA_INTENT);
                        if (ask != null) startActivity(ask);
                    } else if (s != PackageInstaller.STATUS_SUCCESS && s != PackageInstaller.STATUS_FAILURE_ABORTED)
                        say("The update was not installed: " + i.getStringExtra(PackageInstaller.EXTRA_STATUS_MESSAGE), RED);
                    else say("", TEXT);
                }
            };
            IntentFilter f = new IntentFilter(INSTALLED);
            if (Build.VERSION.SDK_INT >= 33) registerReceiver(installer, f, Context.RECEIVER_NOT_EXPORTED);
            else registerReceiver(installer, f);
        }
        work("Preparing the update…", () -> {
            PackageInstaller in = getPackageManager().getPackageInstaller();
            PackageInstaller.SessionParams p = new PackageInstaller.SessionParams(PackageInstaller.SessionParams.MODE_FULL_INSTALL);
            p.setAppPackageName(getPackageName());
            int id = in.createSession(p);
            try (PackageInstaller.Session s = in.openSession(id)) {
                try (OutputStream o = s.openWrite("app", 0, apk.length()); InputStream f = new FileInputStream(apk)) {
                    byte[] b = new byte[1 << 18];
                    for (int k; (k = f.read(b)) >= 0; ) o.write(b, 0, k);
                    s.fsync(o);
                }
                int flags = PendingIntent.FLAG_UPDATE_CURRENT | (Build.VERSION.SDK_INT >= 31 ? PendingIntent.FLAG_MUTABLE : 0);
                s.commit(PendingIntent.getBroadcast(this, id, new Intent(INSTALLED).setPackage(getPackageName()), flags).getIntentSender());
            }
            return null;
        });
    }
    @Override protected void onDestroy() {
        if (installer != null) unregisterReceiver(installer);
        super.onDestroy();
    }
}
