package com.jailbreakrecomp.game;

import android.app.Activity;
import android.content.Intent;
import android.graphics.Color;
import android.graphics.Typeface;
import android.net.Uri;
import android.os.Bundle;
import android.view.Gravity;
import android.view.View;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.TextView;
import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.io.RandomAccessFile;
import java.nio.charset.StandardCharsets;
import java.security.MessageDigest;

/**
 * First run on the phone (PROGRESS-android.md). The app holds the game's code, built from the
 * player's own disc, but not the disc: the player picks their game (.bin) here once. It is copied
 * into the app's folder, the game's program file is read out of it and checked against the one
 * this app was built from, and the settings are written with phone defaults. After that the
 * launcher icon goes straight to the game.
 */
public class SetupActivity extends Activity {
    private static final int PICK = 1;
    private TextView message;
    private Button button;

    static File dataDir(Activity a) {
        File d = a.getExternalFilesDir(null);
        return d != null ? d : a.getFilesDir();
    }

    /** Ready = set up by this version of the app (a new build may change the program file). */
    static boolean ready(Activity a) {
        File d = dataDir(a);
        String want = asset(a, "setup/expected-exe.sha256");
        String have = read(new File(d, "inputs/SLUS_010.53.sha256"));
        return new File(d, "game.toml").isFile() && new File(d, "game-disc.bin").isFile()
            && new File(d, "inputs/SLUS_010.53").isFile() && (want == null || want.trim().equals(have == null ? "" : have.trim()));
    }

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        if (ready(this)) { play(); return; }
        LinearLayout box = new LinearLayout(this);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setGravity(Gravity.CENTER);
        box.setBackgroundColor(Color.rgb(12, 12, 14));
        int pad = (int) (24 * getResources().getDisplayMetrics().density);
        box.setPadding(pad, pad, pad, pad);
        TextView title = new TextView(this);
        title.setText("JAILBREAK RECOMP");
        title.setTextColor(Color.rgb(235, 190, 60));
        title.setTypeface(Typeface.DEFAULT_BOLD);
        title.setTextSize(30);
        title.setGravity(Gravity.CENTER);
        message = new TextView(this);
        message.setTextColor(Color.rgb(220, 220, 220));
        message.setTextSize(16);
        message.setGravity(Gravity.CENTER);
        message.setPadding(0, pad / 2, 0, pad / 2);
        message.setText("Pick your Road Rash: Jailbreak disc image (the .bin file) on this phone.\n"
            + "It's copied into the app once (about 600 MB). After that, the app starts the game.");
        button = new Button(this);
        button.setText("Find your game (.bin)");
        button.setOnClickListener(v -> pick());
        box.addView(title);
        box.addView(message);
        box.addView(button);
        setContentView(box);
    }

    private void pick() {
        Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        i.addCategory(Intent.CATEGORY_OPENABLE);
        i.setType("*/*");
        startActivityForResult(i, PICK);
    }

    @Override
    protected void onActivityResult(int req, int res, Intent data) {
        super.onActivityResult(req, res, data);
        if (req != PICK || res != RESULT_OK || data == null || data.getData() == null) return;
        final Uri uri = data.getData();
        button.setEnabled(false);
        button.setVisibility(View.GONE);
        new Thread(() -> {
            String err = install(uri);
            runOnUiThread(() -> {
                if (err == null) { play(); return; }
                message.setText(err);
                button.setText("Pick another file");
                button.setVisibility(View.VISIBLE);
                button.setEnabled(true);
            });
        }, "rr-setup").start();
    }

    private void say(String s) { runOnUiThread(() -> message.setText(s)); }

    private void play() {
        startActivity(new Intent(this, JailbreakActivity.class));
        finish();
    }

    /** Copy the disc, read the program file out of it, check it, write the settings. */
    private String install(Uri uri) {
        File d = dataDir(this);
        File disc = new File(d, "game-disc.bin"), part = new File(d, "game-disc.bin.part");
        try {
            long total = -1;
            try (android.content.res.AssetFileDescriptor fd = getContentResolver().openAssetFileDescriptor(uri, "r")) {
                if (fd != null) total = fd.getLength();
            } catch (Exception ignored) { }
            try (InputStream in = getContentResolver().openInputStream(uri); OutputStream out = new FileOutputStream(part)) {
                if (in == null) return "Couldn't open that file. Pick your game's .bin file.";
                byte[] buf = new byte[1 << 20];
                long done = 0, shown = 0;
                for (int n; (n = in.read(buf)) > 0; ) {
                    out.write(buf, 0, n);
                    done += n;
                    if (done - shown > (16 << 20)) {
                        shown = done;
                        say(total > 0 ? "Copying your game... " + (done * 100 / total) + "%" : "Copying your game... " + (done >> 20) + " MB");
                    }
                }
            }
            say("Checking your game...");
            byte[] exe = readFile(part, "SLUS_010.53;1");
            if (exe == null) { part.delete(); return "That file isn't the Road Rash: Jailbreak disc (USA, SLUS-01053). Pick the game's .bin file."; }
            String sum = sha256(exe);
            String want = asset(this, "setup/expected-exe.sha256");
            if (want != null && !want.trim().equalsIgnoreCase(sum)) {
                part.delete();
                return "This is a different copy of the game from the one this app was built from. "
                    + "Pick the same disc image you built the app with.";
            }
            if (disc.exists()) disc.delete();
            if (!part.renameTo(disc)) return "Couldn't save the game in the app's folder (is the phone full?).";
            new File(d, "inputs").mkdirs();
            try (OutputStream o = new FileOutputStream(new File(d, "inputs/SLUS_010.53"))) { o.write(exe); }
            write(new File(d, "installed-disc.cue"), "FILE \"game-disc.bin\" BINARY\n  TRACK 01 MODE2/2352\n    INDEX 01 00:00:00\n");
            String toml = asset(this, "setup/game.toml");
            write(new File(d, "game.toml"), toml.replace("@DATA@", d.getAbsolutePath()));
            // Settings: phone defaults, kept if the player already has their own (a reinstall).
            for (String f : new String[] { "launcher.ini", "runtime/config.ini", "runtime/input.ini", "runtime/keybinds.ini",
                                           "runtime/rider-options.ini", "runtime/settings.toml", "runtime/bios/openbios.bin",
                                           "runtime/bios/OpenBIOS.LICENSE" }) {
                File t = new File(d, f);
                if (t.exists() && !f.startsWith("runtime/bios/")) continue;
                t.getParentFile().mkdirs();
                copyAsset("setup/" + f, t);
            }
            new File(d, "saves").mkdirs();
            write(new File(d, "inputs/SLUS_010.53.sha256"), sum + "\n");
            return null;
        } catch (Exception e) {
            part.delete();
            return "Setup stopped: " + e.getMessage() + "\nIs there 1 GB free on the phone?";
        }
    }

    /* ---- ISO 9660 on a MODE2/2352 image: 2048 data bytes at offset 24 of each sector ---- */
    private static byte[] sector(RandomAccessFile f, long lba) throws Exception {
        byte[] s = new byte[2048];
        f.seek(lba * 2352 + 24);
        f.readFully(s);
        return s;
    }
    private static int le32(byte[] b, int o) {
        return (b[o] & 0xFF) | (b[o + 1] & 0xFF) << 8 | (b[o + 2] & 0xFF) << 16 | (b[o + 3] & 0xFF) << 24;
    }
    /** A file in the root directory, or null. */
    static byte[] readFile(File image, String name) {
        try (RandomAccessFile f = new RandomAccessFile(image, "r")) {
            if (f.length() < 17 * 2352) return null;
            byte[] pvd = sector(f, 16);
            if (pvd[0] != 1 || pvd[1] != 'C' || pvd[2] != 'D' || pvd[3] != '0') return null;
            int rootLba = le32(pvd, 156 + 2), rootLen = le32(pvd, 156 + 10);
            for (int off = 0; off < rootLen; off += 2048) {
                byte[] dir = sector(f, rootLba + off / 2048);
                for (int p = 0; p < 2048; ) {
                    int len = dir[p] & 0xFF;
                    if (len == 0) break;
                    int nl = dir[p + 32] & 0xFF;
                    String n = new String(dir, p + 33, nl, StandardCharsets.US_ASCII);
                    if (n.equalsIgnoreCase(name)) {
                        int lba = le32(dir, p + 2), size = le32(dir, p + 10);
                        if (size <= 0 || size > (8 << 20)) return null;
                        byte[] out = new byte[size];
                        for (int k = 0; k < size; k += 2048) {
                            byte[] s = sector(f, lba + k / 2048);
                            System.arraycopy(s, 0, out, k, Math.min(2048, size - k));
                        }
                        return out;
                    }
                    p += len;
                }
            }
        } catch (Exception e) { return null; }
        return null;
    }

    static String sha256(byte[] b) throws Exception {
        byte[] h = MessageDigest.getInstance("SHA-256").digest(b);
        StringBuilder s = new StringBuilder();
        for (byte x : h) s.append(String.format("%02x", x & 0xFF));
        return s.toString();
    }
    static String asset(Activity a, String name) {
        try (InputStream in = a.getAssets().open(name)) {
            return new String(in.readAllBytes(), StandardCharsets.UTF_8);
        } catch (Exception e) { return null; }
    }
    private void copyAsset(String name, File to) throws Exception {
        try (InputStream in = getAssets().open(name); OutputStream out = new FileOutputStream(to)) {
            byte[] buf = new byte[65536];
            for (int n; (n = in.read(buf)) > 0; ) out.write(buf, 0, n);
        }
    }
    static String read(File f) {
        try (InputStream in = new java.io.FileInputStream(f)) { return new String(in.readAllBytes(), StandardCharsets.UTF_8); }
        catch (Exception e) { return null; }
    }
    private static void write(File f, String s) throws Exception {
        try (OutputStream o = new FileOutputStream(f)) { o.write(s.getBytes(StandardCharsets.UTF_8)); }
    }
}
