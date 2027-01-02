#include <android/dlext.h>
#include <android/log.h>
#include <dlfcn.h>

namespace {
constexpr const char* tag = "LunaLauncher";
}

extern "C" void* luna_android_load_library(const char* path)
{
    if (!path || !*path)
        return nullptr;
    // android_dlopen_ext keeps the call compatible with Android's linker
    // namespaces while allowing the app to use ordinary APK extracted paths.
    android_dlextinfo ext{};
    void* handle = android_dlopen_ext(path, RTLD_NOW | RTLD_LOCAL, &ext);
    if (!handle)
        handle = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    __android_log_print(handle ? ANDROID_LOG_DEBUG : ANDROID_LOG_WARN, tag,
                        "compat library %s: %s", path, handle ? "loaded" : dlerror());
    return handle;
}

extern "C" void luna_android_unload_library(void* handle)
{
    if (handle)
        dlclose(handle);
}
