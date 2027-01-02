// The game's screen: SDL's activity, with our libraries and folders. MIT License.
package io.github.swiftdissonance.plus1;

import android.os.Bundle;
import android.os.Process;
import java.io.File;
import org.libsdl.app.SDLActivity;

public class GameActivity extends SDLActivity {
    @Override protected String[] getLibraries() { return new String[] { "SDL3", "plus1" }; }

    /** port/host/android.c android_start: the folder a PC can see over USB, and the app's own. */
    @Override protected String[] getArguments() {
        return new String[] { outside(this).getAbsolutePath(), getFilesDir().getAbsolutePath(), BuildService.able(this) ? "full" : "" };
    }
    static File outside(android.content.Context c) {
        File f = c.getExternalFilesDir(null);
        return f != null ? f : c.getFilesDir();
    }
    @Override protected void onCreate(Bundle b) {
        Native.app = getApplicationContext();
        super.onCreate(b);
    }
    @Override protected void onDestroy() {
        super.onDestroy();
        Process.killProcess(Process.myPid());     // what the game leaves in memory must not be there the next time
    }
}
