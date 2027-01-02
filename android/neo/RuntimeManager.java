// SPDX-License-Identifier: MPL-2.0
package org.lunalauncher.neo;

import android.app.*;
import android.os.Bundle;
import android.content.Intent;
import android.net.Uri;
import android.widget.*;
import org.apache.commons.compress.archivers.tar.*;
import org.tukaani.xz.XZInputStream;
import org.json.JSONObject;
import java.io.*;
import java.net.*;
import java.security.*;
import java.util.*;
import java.util.concurrent.atomic.AtomicBoolean;

public final class RuntimeManager extends Activity {
    private static final AtomicBoolean busy = new AtomicBoolean();
    private File stage, candidate, destination;
    private LinearLayout body;
    private JSONObject catalog;
    private int requestedMajor;

    private void complete(String error) {
        if (requestedMajor > 0) {
            setResult(error == null ? RESULT_OK : RESULT_CANCELED, new Intent().putExtra("error",error));
            finish();
        } else {
            toast(error == null ? "JVM 检测成功" : error);
            refresh();
        }
    }

    @Override public void onCreate(Bundle state) {
        super.onCreate(state);
        setTitle("Java 运行时");
        ScrollView scroll = new ScrollView(this);
        body = new LinearLayout(this);
        body.setOrientation(LinearLayout.VERTICAL);
        int pad = (int)(24*getResources().getDisplayMetrics().density);
        body.setPadding(pad,pad*2,pad,pad*2);
        scroll.addView(body);
        setContentView(scroll);
        try (Scanner reader = new Scanner(getAssets().open("java-runtimes.json"),"UTF-8")) {
            catalog = new JSONObject(reader.useDelimiter("\\A").next());
        } catch (Exception e) { throw new IllegalStateException(e); }
        requestedMajor = getIntent().getIntExtra("requiredJava",0);
        if (state != null && state.containsKey("candidate")) {
            stage = new File(JavaRuntimes.store(getFilesDir()),".install");
            candidate = new File(state.getString("candidate"));
            destination = new File(state.getString("destination"));
            busy.set(true);
            note("正在检测 Java…");
        } else if (requestedMajor > 0) {
            String name = "jre"+requestedMajor+"-android-"+JavaRuntimes.arch()+".tar.xz";
            if (!catalog.has(name)) complete("没有适用于此设备的 Java "+requestedMajor+" 下载包，请在游戏设置中导入");
            else install(null,name);
        } else refresh();
    }

    @Override protected void onSaveInstanceState(Bundle state) {
        super.onSaveInstanceState(state);
        if (candidate != null && destination != null) {
            state.putString("candidate", candidate.getPath());
            state.putString("destination", destination.getPath());
        }
    }

    private void button(String label, Runnable action) {
        Button b = new Button(this);
        b.setText(label);
        b.setAllCaps(false);
        b.setOnClickListener(v -> action.run());
        body.addView(b);
    }
    private void note(String label) {
        TextView text = new TextView(this);
        text.setText(label);
        text.setTextSize(17);
        body.addView(text);
    }
    private void refresh() {
        body.removeAllViews();
        button("返回游戏设置",this::finish);
        note("Java 运行时 · "+JavaRuntimes.arch()+"\n内置 Java 17 将始终保留。");
        JavaRuntimes.installed(getFilesDir()).forEach((id,version) -> {
            File root = new File(JavaRuntimes.store(getFilesDir()),id);
            button("检测 Java "+version+" · "+id.substring(0,8),() -> probe(root));
            button("删除 Java "+version,() -> new AlertDialog.Builder(this)
                .setMessage("删除后，指定此版本的实例需要重新选择。")
                .setPositiveButton("删除",(d,n) -> {
                    if (new File(getFilesDir(),"game.sock").exists()) { toast("请先关闭游戏"); return; }
                    clear(root); refresh();
                }).setNegativeButton("取消",null).show());
        });
        note("下载 AngelAuraMC Android OpenJDK");
        for (int major : new int[]{8,17,21,25}) {
            String name = "jre"+major+"-android-"+JavaRuntimes.arch()+".tar.xz";
            if (catalog.has(name)) button("下载并检测 Java "+major,() -> install(null,name));
        }
        note("仅导入可信来源的完整 Android JRE（.tar.xz）。检测会以启动器权限执行包内代码。");
        button("选择本地运行时",() -> startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT)
            .addCategory(Intent.CATEGORY_OPENABLE).setType("*/*"),1));
    }

    private void toast(String text) { Toast.makeText(this,text,Toast.LENGTH_LONG).show(); }
    private void probe(File root) {
        body.removeAllViews();
        note("正在独立进程中检测 JVM…");
        startActivityForResult(new Intent(this,RuntimeProbe.class).putExtra("root",root.getPath()),2);
    }
    @Override protected void onActivityResult(int request,int result,Intent data) {
        super.onActivityResult(request,result,data);
        if (request==1 && result==RESULT_OK && data!=null && data.getData()!=null)
            new AlertDialog.Builder(this).setMessage("确定信任这个 Java 包并运行它？")
                .setPositiveButton("信任并检测",(d,n)->install(data.getData(),null)).setNegativeButton("取消",null).show();
        if (request!=2) return;
        String error = null;
        if (result!=RESULT_OK) {
            error = data!=null ? data.getStringExtra("error") : null;
            if (error==null) error="JVM 检测失败，进程已退出";
        } else if (candidate!=null && !candidate.renameTo(destination)) {
            error="安装失败，请检查可用空间";
        }
        finishInstall();
        complete(error);
    }
    private void finishInstall() {
        if (stage!=null) {
            clear(stage);
            stage=candidate=destination=null;
            busy.set(false);
        }
    }
    private static void clear(File dir) {
        File[] children=dir.listFiles();
        if (children!=null) for (File child:children) clear(child);
        dir.delete();
    }
    private static final String RELEASE = "https://github.com/AngelAuraMC/openjdk-build-multiarch/releases/download/download/";
    private static final long MAX_ARCHIVE = 160L << 20;
    private volatile boolean cancelled;
    private volatile HttpURLConnection connection;
    private ProgressBar progress;
    private TextView details;

    private void transfer(Uri uri, String name, OutputStream out) throws IOException {
        HttpURLConnection remote = null;
        try {
            if (uri == null) {
                remote = (HttpURLConnection)new URL(RELEASE + name).openConnection();
                connection = remote;
                remote.setConnectTimeout(15000);
                remote.setReadTimeout(45000);
                remote.setRequestProperty("Accept-Encoding", "identity");
            }
            if (cancelled) throw new InterruptedIOException();
            try (InputStream in = remote == null ? getContentResolver().openInputStream(uri) : remote.getInputStream()) {
                if (in == null) throw new IOException("无法读取文件");
                long size = remote == null ? -1 : remote.getContentLengthLong();
                if (size > MAX_ARCHIVE) throw new IOException("运行时过大");
                byte[] buf = new byte[65536];
                long bytes = 0, previous = 0, last = android.os.SystemClock.elapsedRealtime();
                for (int n; (n = in.read(buf)) != -1;) {
                    if (cancelled) throw new InterruptedIOException();
                    if ((bytes += n) > MAX_ARCHIVE) throw new IOException("运行时过大");
                    out.write(buf, 0, n);
                    long now = android.os.SystemClock.elapsedRealtime();
                    if (now - last < 350 && bytes != size) continue;
                    long rate = (bytes - previous) * 1000 / Math.max(1, now - last);
                    previous = bytes;
                    last = now;
                    long done = bytes;
                    runOnUiThread(() -> {
                        if (cancelled) return;
                        progress.setIndeterminate(size <= 0);
                        String amount = android.text.format.Formatter.formatFileSize(this, done);
                        if (size > 0) {
                            progress.setProgress((int)(done * 1000 / size));
                            amount += " / " + android.text.format.Formatter.formatFileSize(this, size) + " · " + (done * 100 / size) + "%";
                        }
                        details.setText(amount + " · " + android.text.format.Formatter.formatFileSize(this, rate) + "/s");
                    });
                }
                if (size >= 0 && bytes != size) throw new IOException("运行时下载不完整");
            }
        } finally {
            connection = null;
            if (remote != null) remote.disconnect();
        }
    }

    private void cancelTransfer() {
        cancelled = true;
        HttpURLConnection active = connection;
        if (active != null) new Thread(active::disconnect, "CancelJavaDownload").start();
    }

    @Override protected void onDestroy() {
        if (isFinishing() && stage != null && candidate == null) cancelTransfer();
        super.onDestroy();
    }

    private void install(Uri uri,String name) {
        if (!busy.compareAndSet(false,true)) { complete("已有安装任务"); return; }
        body.removeAllViews();
        note(requestedMajor>0 ? "游戏需要 Java "+requestedMajor+"，正在下载并校验，完成后自动继续启动…" : "正在获取并校验 Java 运行时…");
        cancelled = false;
        note(uri == null ? "来源 · GitHub / AngelAuraMC / openjdk-build-multiarch" : "来源 · 本地文件");
        if (name != null) note(name);
        progress = new ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal);
        progress.setMax(1000);
        progress.setIndeterminate(true);
        body.addView(progress, LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        details = new TextView(this);
        details.setText(uri == null ? "正在连接 GitHub…" : "正在读取文件…");
        body.addView(details);
        button("取消", () -> { cancelTransfer(); details.setText("正在取消…"); });
        stage = new File(JavaRuntimes.store(getFilesDir()),".install");
        new Thread(() -> {
            try {
                clear(stage);
                if (!stage.mkdirs()) throw new IOException("无法创建安装目录");
                File archive = new File(stage,"package.tar.xz");
                MessageDigest digest=MessageDigest.getInstance("SHA-256");
                try (OutputStream out=new DigestOutputStream(new FileOutputStream(archive),digest)) {
                    transfer(uri,name,out);
                }
                StringBuilder hex=new StringBuilder();
                for (byte b:digest.digest()) hex.append(String.format(Locale.ROOT,"%02x",b));
                if (name!=null && !hex.toString().equals(catalog.getString(name))) throw new IOException("SHA-256 不匹配，请更新下载目录");
                destination=new File(stage.getParentFile(),hex.toString());
                if (destination.exists()) throw new IOException("此运行时已安装");
                if (cancelled) throw new InterruptedIOException();
                runOnUiThread(() -> {
                    progress.setIndeterminate(true);
                    details.setText("正在解压并检查运行时…");
                });
                candidate=extract(archive,new File(stage,"runtime"));
                int major = JavaRuntimes.major(JavaRuntimes.version(candidate));
                if (requestedMajor>0 && major!=requestedMajor) throw new IOException("Java 主版本不匹配");
                JavaRuntimes.libraries(candidate);
                runOnUiThread(() -> {
                    if (isDestroyed() || isFinishing()) finishInstall();
                    else if (cancelled) { finishInstall(); complete("已取消安装 Java"); }
                    else probe(candidate);
                });
            } catch (Exception e) { runOnUiThread(() -> { finishInstall(); if (!isDestroyed() && !isFinishing()) complete(cancelled ? "已取消安装 Java" : "Java 安装失败："+e.getMessage()); }); }
        },"JavaInstall").start();
    }
    private static long copy(InputStream in,OutputStream out,long limit) throws IOException {
        byte[] buf=new byte[65536];
        long total=0;
        for (int n;(n=in.read(buf))!=-1;) {
            if ((total+=n)>limit) throw new IOException("运行时过大");
            out.write(buf,0,n);
        }
        return total;
    }
    static File extract(File archive,File base) throws IOException {
        long remaining=768L<<20;
        int count=0;
        File root=null;
        try (TarArchiveInputStream tar=new TarArchiveInputStream(new XZInputStream(
                new BufferedInputStream(new FileInputStream(archive)),131072))) {
            for (TarArchiveEntry e;(e=tar.getNextEntry())!=null;) {
                String name=e.getName();
                if (++count>20000 || name.length()>1024 || name.split("/").length>40 || e.getSize()>remaining)
                    throw new IOException("运行时超过解包限制");
                if (e.isDirectory() || e.isSymbolicLink() || e.isLink()) continue;
                File file=new File(base,name).getCanonicalFile();
                if (!e.isFile() || !file.getPath().startsWith(base.getCanonicalPath()+File.separator))
                    throw new IOException("无效文件路径");
                file.getParentFile().mkdirs();
                if (!file.createNewFile()) throw new IOException("重复文件 "+name);
                try (OutputStream out=new FileOutputStream(file)) { remaining-=copy(tar,out,remaining); }
                if (file.getName().equals("release")) {
                    if (root!=null) throw new IOException("压缩包中有多个 Java 运行时");
                    root=file.getParentFile();
                }
            }
        }
        if (root==null) throw new IOException("缺少 Java release 文件");
        return root;
    }
}
