// SPDX-License-Identifier: MPL-2.0
package org.lunalauncher.neo;

import android.app.Activity;
import android.content.Intent;
import android.os.Bundle;
import java.io.File;
import org.lwjgl.glfw.CallbackBridge;
import org.lunalauncher.android.LunaActivity;

// ART can host only one game JVM. Always discard the probe process afterwards.
public final class RuntimeProbe extends Activity {
    @Override public void onCreate(Bundle state) {
        super.onCreate(state);
        new Thread(() -> {
            String error = null;
            try {
                File home = new File(getIntent().getStringExtra("root"));
                System.loadLibrary("pojavexec");
                System.loadLibrary("lunajvm");
                JavaRuntimes.configure(home,getApplicationInfo().nativeLibraryDir);
                if (!CallbackBridge.prepare(getCacheDir().getPath())) throw new Exception("无法加载 Java 原生库");
                int code = LunaActivity.nativeLaunchJvm(home.getPath(),new String[]{"java","-Xmx128m",
                    "-XX:+UseSerialGC","-XX:TieredStopAtLevel=1","-XX:ActiveProcessorCount=2","-Djava.home="+home,"-version"});
                if (code!=0) throw new Exception("JVM 返回 "+code);
            } catch (Throwable t) { error=t.toString(); }
            String message=error;
            runOnUiThread(() -> {
                setResult(message==null ? RESULT_OK : RESULT_CANCELED,new Intent().putExtra("error",message));
                finish();
            });
        },"JavaProbe").start();
    }
    @Override public void onDestroy() {
        super.onDestroy();
        android.os.Process.killProcess(android.os.Process.myPid());
    }
}
