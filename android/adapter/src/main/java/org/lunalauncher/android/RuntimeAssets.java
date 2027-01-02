package org.lunalauncher.android;

import android.content.Context;
import android.content.res.AssetManager;
import android.os.Build;

import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.security.MessageDigest;
import java.util.Iterator;

/**
 * Validates and stages optional ABI-specific runtime payloads.
 *
 * The manifest is deliberately data-only. It can describe a redistributable
 * JRE, LWJGL/JNA, SDL/OpenAL, or GL4ES/MobileGlues payload without coupling
 * the shared launcher core to Android's AssetManager or linker APIs.
 */
final class RuntimeAssets {
    private static final String MANIFEST = "runtime/asset-manifest.json";
    private static final String ROOT = "runtime/";

    private RuntimeAssets() {}

    /** Native loader used for game/runtime libraries that must not run JNI_OnLoad. */
    interface NativeLibraryLoader {
        boolean load(String absolutePath);
    }

    static String describe(Context context) {
        JSONObject result = new JSONObject();
        try {
            JSONObject manifest = readManifest(context.getAssets());
            String abi = preferredAbi();
            JSONObject abiManifest = manifest.optJSONObject("abis");
            JSONObject selected = abiManifest == null ? null : abiManifest.optJSONObject(abi);
            result.put("schema", manifest.optInt("schema", 0));
            result.put("abi", abi);
            result.put("supported", selected != null);
            result.put("components", selected == null ? new JSONObject() : inspectComponents(context, selected));
            result.put("manifest", MANIFEST);
        } catch (Exception error) {
            try {
                result.put("error", error.getMessage() == null ? error.getClass().getSimpleName() : error.getMessage());
            } catch (JSONException ignored) {
                // JSONObject#put only fails for an invalid value; the value is a String.
            }
        }
        return result.toString();
    }

    static String stage(Context context, String component, String relativePath) {
        JSONObject result = new JSONObject();
        try {
            if (component == null || component.trim().isEmpty())
                throw new IllegalArgumentException("component is required");
            String path = normalisePath(relativePath);
            JSONObject manifest = readManifest(context.getAssets());
            String abi = preferredAbi();
            JSONObject selected = manifest.optJSONObject("abis");
            selected = selected == null ? null : selected.optJSONObject(abi);
            JSONObject entry = findEntry(selected, component, path);
            if (entry == null)
                throw new IllegalArgumentException("asset is absent from the ABI manifest");

            String assetPath = ROOT + abi + "/" + path;
            File destinationRoot = new File(context.getFilesDir(), "runtime/" + abi);
            File destination = new File(destinationRoot, path);
            if (!destination.getCanonicalPath().startsWith(destinationRoot.getCanonicalPath() + File.separator))
                throw new SecurityException("asset path escapes runtime directory");
            copyAsset(context.getAssets(), assetPath, destination);

            String expected = entry.optString("sha256", "").toLowerCase();
            String actual = sha256(destination);
            if (!expected.isEmpty() && !expected.equals(actual)) {
                // Do not leave an unverified payload available to a native loader.
                //noinspection ResultOfMethodCallIgnored
                destination.delete();
                throw new SecurityException("sha256 mismatch for " + path);
            }
            // APK assets do not preserve the executable mode from the source
            // JRE archive. The shared launcher core deliberately validates a
            // Java candidate with QFileInfo::isExecutable(), so restore the
            // mode for JRE entry points after checksum verification. This
            // keeps the Android staging detail in the adapter and lets the
            // desktop/Android Java discovery path remain identical.
            if ("jre".equals(component) && path.startsWith("bin/"))
                destination.setExecutable(true, false);
            result.put("ok", true);
            result.put("abi", abi);
            result.put("component", component);
            result.put("path", destination.getAbsolutePath());
            result.put("sha256", actual);
        } catch (Exception error) {
            try {
                result.put("ok", false);
                result.put("error", error.getMessage() == null ? error.getClass().getSimpleName() : error.getMessage());
            } catch (JSONException ignored) {
                // Keep the original error response if JSONObject itself fails.
            }
        }
        return result.toString();
    }

    /** Stage every entry for a component and return per-file verification results. */
    static String stageComponent(Context context, String component) {
        JSONObject result = new JSONObject();
        JSONArray staged = new JSONArray();
        try {
            if (component == null || component.trim().isEmpty())
                throw new IllegalArgumentException("component is required");
            JSONObject manifest = readManifest(context.getAssets());
            JSONObject selected = manifest.optJSONObject("abis");
            selected = selected == null ? null : selected.optJSONObject(preferredAbi());
            if (selected == null)
                throw new IllegalArgumentException("ABI is absent from the runtime manifest");
            JSONArray entries = entries(selected.opt(component));
            if (entries.length() == 0)
                throw new IllegalArgumentException("component is absent or empty in the ABI manifest");
            for (int i = 0; i < entries.length(); i++) {
                JSONObject entry = entries.optJSONObject(i);
                if (entry == null)
                    continue;
                JSONObject status = new JSONObject(stage(context, component, entry.optString("path", "")));
                staged.put(status);
                if (!status.optBoolean("ok", false))
                    throw new IllegalStateException(status.optString("error", "asset staging failed"));
            }
            result.put("ok", true);
            result.put("abi", preferredAbi());
            result.put("component", component);
            result.put("files", staged);
        } catch (Exception error) {
            try {
                result.put("ok", false);
                result.put("component", component == null ? "" : component);
                result.put("files", staged);
                result.put("error", error.getMessage() == null ? error.getClass().getSimpleName() : error.getMessage());
            } catch (JSONException ignored) {
                // Keep the structured response best-effort.
            }
        }
        return result.toString();
    }

    /**
     * Stage every populated component for the selected ABI.
     *
     * A runtime manifest may omit components for an ABI. Such entries are
     * reported as skipped so the same host can handle JRE-only probes and
     * complete JRE/LWJGL/SDL/OpenAL payloads.
     */
    static String stageAvailableComponents(Context context, String[] requested) {
        JSONObject result = new JSONObject();
        JSONObject statuses = new JSONObject();
        try {
            JSONObject manifest = readManifest(context.getAssets());
            JSONObject abis = manifest.optJSONObject("abis");
            JSONObject selected = abis == null ? null : abis.optJSONObject(preferredAbi());
            if (selected == null)
                throw new IllegalArgumentException("ABI is absent from the runtime manifest");
            if (requested == null || requested.length == 0)
                throw new IllegalArgumentException("requested component list is empty");
            boolean allOk = true;
            for (String component : requested) {
                if (component == null || component.trim().isEmpty())
                    continue;
                JSONArray componentEntries = entries(selected.opt(component));
                if (componentEntries.length() == 0) {
                    statuses.put(component, new JSONObject().put("ok", true).put("skipped", true));
                    continue;
                }
                JSONObject status = new JSONObject(stageComponent(context, component));
                statuses.put(component, status);
                allOk = allOk && status.optBoolean("ok", false);
            }
            result.put("ok", allOk);
            result.put("abi", preferredAbi());
            result.put("components", statuses);
            if (!allOk)
                result.put("error", "one or more runtime components failed staging");
        } catch (Exception error) {
            try {
                result.put("ok", false);
                result.put("components", statuses);
                result.put("error", error.getMessage() == null ? error.getClass().getSimpleName() : error.getMessage());
            } catch (JSONException ignored) {
                // Keep the structured response best-effort.
            }
        }
        return result.toString();
    }

    /** Private app directory used as the root for a staged ABI runtime. */
    static String runtimeRoot(Context context) {
        return new File(context.getFilesDir(), "runtime/" + preferredAbi()).getAbsolutePath();
    }

    /** Copy a build-time launcher asset that is not part of the ABI manifest. */
    static String stageBundled(Context context, String assetPath, String relativePath) {
        JSONObject result = new JSONObject();
        try {
            String source = normalisePath(assetPath);
            String destinationPath = normalisePath(relativePath);
            if (source.isEmpty() || destinationPath.isEmpty())
                throw new IllegalArgumentException("asset and destination are required");
            File root = new File(context.getFilesDir(), "launcher");
            File destination = new File(root, destinationPath);
            if (!destination.getCanonicalPath().startsWith(root.getCanonicalPath() + File.separator))
                throw new SecurityException("asset path escapes launcher directory");
            copyAsset(context.getAssets(), source, destination);
            result.put("ok", true);
            result.put("path", destination.getAbsolutePath());
            result.put("sha256", sha256(destination));
        } catch (Exception error) {
            try {
                result.put("ok", false);
                result.put("error", error.getMessage() == null ? error.getClass().getSimpleName() : error.getMessage());
            } catch (JSONException ignored) {
                // Keep the structured response best-effort.
            }
        }
        return result.toString();
    }

    /** Stage and load one native library after checksum verification. */
    static String loadNative(Context context, String component, String relativePath, NativeLibraryLoader loader) {
        JSONObject result = new JSONObject();
        try {
            if (loader == null)
                throw new IllegalArgumentException("native library loader is unavailable");
            JSONObject staged = new JSONObject(stage(context, component, relativePath));
            if (!staged.optBoolean("ok", false))
                return staged.toString();
            String path = staged.optString("path", "");
            if (path.isEmpty())
                throw new IllegalStateException("staged path is empty");
            // System.load() invokes JNI_OnLoad for libraries that export it.
            // SDL and some Amethyst-derived shims are game-side libraries and
            // must be opened through the Android linker instead. The native
            // adapter keeps the handle alive for the process lifetime.
            if (!loader.load(path))
                throw new IllegalStateException("android linker rejected " + path);
            result.put("ok", true);
            result.put("loaded", path);
            result.put("sha256", staged.optString("sha256", ""));
        } catch (Throwable error) {
            try {
                result.put("ok", false);
                result.put("error", error.getMessage() == null ? error.getClass().getSimpleName() : error.getMessage());
            } catch (JSONException ignored) {
                // Keep the original error response if JSONObject itself fails.
            }
        }
        return result.toString();
    }

    private static JSONObject readManifest(AssetManager assets) throws Exception {
        try (InputStream input = assets.open(MANIFEST)) {
            byte[] bytes = new byte[input.available()];
            int offset = 0;
            while (offset < bytes.length) {
                int read = input.read(bytes, offset, bytes.length - offset);
                if (read < 0)
                    break;
                offset += read;
            }
            return new JSONObject(new String(bytes, 0, offset, StandardCharsets.UTF_8));
        }
    }

    private static JSONObject inspectComponents(Context context, JSONObject selected) throws Exception {
        JSONObject result = new JSONObject();
        Iterator<String> keys = selected.keys();
        while (keys.hasNext()) {
            String component = keys.next();
            Object value = selected.opt(component);
            JSONArray entries = entries(value);
            JSONArray statuses = new JSONArray();
            for (int i = 0; i < entries.length(); i++) {
                JSONObject entry = entries.optJSONObject(i);
                if (entry == null)
                    continue;
                String path = normalisePath(entry.optString("path", ""));
                JSONObject status = new JSONObject();
                status.put("path", path);
                status.put("present", !path.isEmpty() && assetExists(context.getAssets(), ROOT + preferredAbi() + "/" + path));
                status.put("sha256", entry.optString("sha256", ""));
                statuses.put(status);
            }
            result.put(component, statuses);
        }
        return result;
    }

    private static JSONObject findEntry(JSONObject selected, String component, String path) {
        if (selected == null)
            return null;
        JSONArray entries = entries(selected.opt(component));
        for (int i = 0; i < entries.length(); i++) {
            JSONObject entry = entries.optJSONObject(i);
            if (entry != null && path.equals(normalisePath(entry.optString("path", ""))))
                return entry;
        }
        return null;
    }

    private static JSONArray entries(Object value) {
        if (value instanceof JSONArray)
            return (JSONArray) value;
        if (value instanceof JSONObject)
            return new JSONArray().put(value);
        return new JSONArray();
    }

    private static String preferredAbi() {
        if (Build.SUPPORTED_ABIS != null && Build.SUPPORTED_ABIS.length > 0)
            return Build.SUPPORTED_ABIS[0];
        return "unknown";
    }

    private static String normalisePath(String value) {
        String path = value == null ? "" : value.replace('\\', '/');
        while (path.startsWith("/"))
            path = path.substring(1);
        if (path.contains("..") || path.isEmpty())
            return "";
        return path;
    }

    private static boolean assetExists(AssetManager assets, String path) {
        try (InputStream ignored = assets.open(path)) {
            return true;
        } catch (Exception error) {
            return false;
        }
    }

    private static void copyAsset(AssetManager assets, String source, File destination) throws Exception {
        File parent = destination.getParentFile();
        if (parent != null && !parent.exists() && !parent.mkdirs())
            throw new IllegalStateException("cannot create runtime directory");
        try (InputStream input = assets.open(source); FileOutputStream output = new FileOutputStream(destination)) {
            byte[] buffer = new byte[64 * 1024];
            int read;
            while ((read = input.read(buffer)) >= 0)
                if (read > 0)
                    output.write(buffer, 0, read);
        }
    }

    private static String sha256(File file) throws Exception {
        MessageDigest digest = MessageDigest.getInstance("SHA-256");
        try (InputStream input = new FileInputStream(file)) {
            byte[] buffer = new byte[64 * 1024];
            int read;
            while ((read = input.read(buffer)) >= 0)
                if (read > 0)
                    digest.update(buffer, 0, read);
        }
        StringBuilder result = new StringBuilder(64);
        for (byte value : digest.digest())
            result.append(String.format("%02x", value & 0xff));
        return result.toString();
    }
}
