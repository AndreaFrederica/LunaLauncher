// SPDX-License-Identifier: MPL-2.0
package org.lunalauncher.neo;

import android.app.Activity;
import android.content.Intent;
import android.system.Os;
import android.webkit.JavascriptInterface;
import org.json.JSONArray;
import org.json.JSONObject;
import java.io.*;
import java.util.*;

public final class JavaRuntimes {
    static File store(File files) { return new File(files, "java-runtimes"); }

    static String arch() {
        String cpu = System.getProperty("os.arch","");
        return cpu.equals("amd64") || cpu.contains("86") ? "x86_64" : "arm64";
    }

    static String version(File root) throws IOException {
        Properties release = new Properties();
        try (InputStream in = new FileInputStream(new File(root,"release"))) { release.load(in); }
        String v = release.getProperty("JAVA_VERSION","").replace("\"","");
        if (!v.matches("[0-9]+[0-9a-zA-Z._+\\-]{0,80}")) throw new IOException("无效的 Java 版本");
        return v;
    }

    static int major(String v) {
        return Integer.parseInt(v.replaceFirst("^1\\.","").split("[^0-9]",2)[0]);
    }

    static File libraries(File root) throws IOException {
        String cpu = arch().equals("x86_64") ? "amd64" : "aarch64";
        for (String path : new String[]{"lib", "lib/"+cpu, "lib/"+(cpu.equals("amd64")?"x86_64":"arm64-v8a")}) {
            File dir = new File(root,path);
            if (!new File(dir,"server/libjvm.so").isFile()) continue;
            for (String name : new String[]{"server/libjvm.so","libjava.so","libnet.so","libnio.so",
                    "libawt.so","libawt_headless.so","libverify.so",
                    new File(dir,"libjli.so").exists() ? "libjli.so" : "jli/libjli.so"}) {
                try (DataInputStream in = new DataInputStream(new FileInputStream(new File(dir,name)))) {
                    if (in.readInt()!=0x7f454c46 || in.read()!=2 || in.read()!=1 ||
                        in.skipBytes(12)!=12 || in.readUnsignedShort() != (cpu.equals("amd64")?0x3e00:0xb700))
                        throw new IOException(name+" 与 "+arch()+" 不兼容");
                }
            }
            return dir;
        }
        throw new IOException("找不到 server/libjvm.so");
    }

    static Map<String,String> installed(File files) {
        Map<String,String> result = new TreeMap<>();
        File[] all = store(files).listFiles();
        if (all!=null) for (File root : all) {
            if (!root.getName().matches("[a-f0-9]{64}")) continue;
            try { result.put(root.getName(),version(root)); } catch (IOException ignored) {}
        }
        return result;
    }

    static final class MissingRuntime extends IOException {
        final int major;
        MissingRuntime(int major, JSONArray majors) {
            super("缺少兼容的 Java "+majors+"，请在 Android 游戏设置中安装运行时");
            this.major = major;
        }
    }

    public static File select(File files, File bundled, String choice, JSONArray majors) throws IOException {
        if ("builtin".equals(choice)) return bundled;
        Map<String,String> all = installed(files);
        if (!choice.isEmpty() && !"auto".equals(choice)) {
            if (!all.containsKey(choice)) throw new IOException("所选 Java 已删除，请重新选择运行时");
            return new File(store(files),choice);
        }
        if (majors==null || majors.length()==0) return bundled;
        for (int i=0;i<majors.length();i++) {
            int target = majors.optInt(i);
            if (major(version(bundled))==target) return bundled;
            for (Map.Entry<String,String> item : all.entrySet())
                if (major(item.getValue())==target) return new File(store(files),item.getKey());
        }
        throw new MissingRuntime(majors.optInt(0), majors);
    }

    public static File configure(File root, String nativeDir) throws Exception {
        File dir = libraries(root);
        Os.setenv("JAVA_HOME",root.getPath(),true);
        Os.setenv("LUNA_JAVA_LIB",dir.getPath(),true);
        // A server directory here makes JLI re-exec bin/java, discarding ART and
        // the SDL/input bridge. CallbackBridge.prepare loads libjvm by absolute path.
        Os.setenv("LD_LIBRARY_PATH",nativeDir+":"+dir+":"+root+"/lib",true);
        return dir;
    }

    public static final class Menu {
        private final Activity owner;
        public Menu(Activity activity) { owner=activity; }
        @JavascriptInterface public String list() { return new JSONObject(installed(owner.getFilesDir())).toString(); }
        @JavascriptInterface public void manage() {
            owner.runOnUiThread(() -> owner.startActivity(new Intent(owner,RuntimeManager.class)));
        }
    }
}
