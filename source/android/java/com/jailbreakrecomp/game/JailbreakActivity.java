package com.jailbreakrecomp.game;

import android.os.Bundle;
import java.io.File;
import org.libsdl.app.SDLActivity;

/**
 * Jailbreak Recomp on Android (PROGRESS-android.md). SDL's activity runs the game from
 * libmain.so. The game's own files (game.toml, the player's disc image, runtime settings,
 * saves) live in this app's storage folder, and the game works from there exactly as it does
 * beside its program on Linux.
 */
public class JailbreakActivity extends SDLActivity {
    private String dataDir() {
        File d = getExternalFilesDir(null);
        return d != null ? d.getAbsolutePath() : getFilesDir().getAbsolutePath();
    }

    @Override
    protected void onCreate(Bundle state) {
        String data = dataDir();
        try {
            // Read by the game's start-up code (rr_win32_linux.c) when libmain.so loads.
            android.system.Os.setenv("RR_EXE_PATH", data + "/runtime/RoadRashNativeResearch", true);
            android.system.Os.setenv("TMPDIR", getCacheDir().getAbsolutePath(), true);
            android.system.Os.setenv("HOME", data, true);
        } catch (Exception e) {
            // The game then reports its missing files itself.
        }
        super.onCreate(state);
    }

    @Override
    protected String[] getLibraries() {
        return new String[] { "main" };   // SDL and the game are one library
    }

    @Override
    protected String[] getArguments() {
        String data = dataDir();
        if (new File(data, "debug-port.txt").exists()) {   // test builds only
            return new String[] { "--game", data + "/game.toml", "--memcard-dir", data + "/saves",
                                  "--debug-port", "4376" };
        }
        return new String[] { "--game", data + "/game.toml", "--memcard-dir", data + "/saves" };
    }
}
