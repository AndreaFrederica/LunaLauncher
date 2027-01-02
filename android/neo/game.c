// SPDX-License-Identifier: MPL-2.0
#include <jni.h>
#include <dlfcn.h>
#include <unistd.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>

void* loader_dlopen(char* primary, char* fallback, int flags) {
    void* library = primary ? dlopen(primary, flags) : NULL;
    return library || !fallback ? library : dlopen(fallback, flags);
}
JNIEnv* get_attached_env(JavaVM* vm) {
    JNIEnv* env = NULL;
    int result = (*vm)->GetEnv(vm, (void**)&env, JNI_VERSION_1_4);
    if (result == JNI_EDETACHED) result = (*vm)->AttachCurrentThread(vm, &env, NULL);
    return result == JNI_OK ? env : NULL;
}
JNIEXPORT jboolean JNICALL Java_org_lwjgl_glfw_CallbackBridge_prepare(JNIEnv* env, jclass clazz, jstring dir) {
    const char* path = (*env)->GetStringUTFChars(env, dir, NULL);
    int ok = chdir(path) == 0;
    (*env)->ReleaseStringUTFChars(env, dir, path);
    if (!ok) return JNI_FALSE;
    int fd = open("luna-game.log", O_CREAT | O_TRUNC | O_WRONLY | O_NOFOLLOW, 0600);
    if (fd < 0) return JNI_FALSE;
    dup2(fd, 1);
    dup2(fd, 2);
    close(fd);
    setbuf(stdout, NULL);
    setbuf(stderr, NULL);
    const char* home = getenv("LUNA_JAVA_LIB");
    const char* suffix = "";
    if (!home) {
        home = getenv("JAVA_HOME");
        suffix = "/lib";
    }
    if (!home) return JNI_FALSE;
    const char* preload[] = {"server/libjvm.so", "libverify.so", "libjava.so", "libnet.so", "libnio.so", "libawt.so", "libawt_headless.so", NULL};
    char library[4096];
    for (int i = 0; preload[i]; ++i) {
        snprintf(library, sizeof(library), "%s%s/%s", home, suffix, preload[i]);
        if (!dlopen(library, RTLD_NOW | RTLD_GLOBAL)) {
            fprintf(stderr, "Failed to load %s: %s\n", library, dlerror());
            return JNI_FALSE;
        }
    }
    return JNI_TRUE;
}

// Let ART own SDL's JNI registration. GLFW continues to own the video subsystem.
JNIEXPORT jint JNICALL Java_org_lunalauncher_neo_SdlBridge_initGamepads(JNIEnv* env, jclass clazz) {
    void* sdl = dlopen("libSDL3.so", RTLD_NOW | RTLD_LOCAL);
    if (!sdl) return 0;
    void (*ready)(void) = dlsym(sdl, "SDL_SetMainReady");
    _Bool (*init)(unsigned int) = dlsym(sdl, "SDL_InitSubSystem");
    int (*version)(void) = dlsym(sdl, "SDL_GetVersion");
    if (!ready || !init || !version) return 0;
    ready();
    return init(0x00002000u /* SDL_INIT_GAMEPAD */) ? version() : 0;
}

JNIEXPORT jboolean JNICALL Java_org_lunalauncher_neo_SdlBridge_relativeMouse(JNIEnv* env, jclass clazz) {
    static void *(*focus)(void);
    static _Bool (*relative)(void *);
    if (!focus) {
        void *sdl = dlopen("libSDL3.so", RTLD_NOW | RTLD_LOCAL);
        if (!sdl) return JNI_FALSE;
        relative = dlsym(sdl, "SDL_GetWindowRelativeMouseMode");
        focus = dlsym(sdl, "SDL_GetKeyboardFocus");
    }
    void *window = focus ? focus() : NULL;
    return window && relative && relative(window);
}
