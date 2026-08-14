package org.libsdl.app;

/**
 * Lets the automated test suite drive the game the same way it does on desktop:
 *   adb shell am start -n <pkg>/org.libsdl.app.RelapseActivity -e args "--bot ..."
 * With no extra, it launches normally for a player.
 */
public class RelapseActivity extends SDLActivity {
    @Override
    protected String[] getArguments() {
        String args = getIntent().getStringExtra("args");
        if (args == null || args.trim().isEmpty()) {
            return new String[0];
        }
        return args.trim().split("\\s+");
    }
}
