// SPDX-License-Identifier: GPL-3.0-only
// LWJGL loads this SDL3 facade only for games using SDL video. Unchanged
// exports resolve from the linked SDL3, which stays owned by ART.
#include <dlfcn.h>
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>

extern bool SDL_GL_SetAttribute(int attr, int value);
static void *window;
static unsigned users;
static void *sdl;
static void *renderer;
extern void *SDL_GL_GetCurrentContext(void);

// SDL remembers the GLES attributes used for the Android Surface. The game
// needs the desktop GL version actually exposed by the selected renderer.
bool SDL_GL_GetAttribute(int attribute, int *value) {
    if (value && renderer && (attribute == 17 || attribute == 18) && SDL_GL_GetCurrentContext()) {
        const unsigned char *(*getString)(unsigned) = dlsym(renderer, "glGetString");
        const char *version = getString ? (const char *)getString(0x1F02 /* GL_VERSION */) : NULL;
        if (version && version[0] >= '1' && version[0] <= '9' && version[1] == '.' &&
            version[2] >= '0' && version[2] <= '9') {
            *value = version[attribute == 17 ? 0 : 2] - '0';
            return true;
        }
    }
    bool (*get)(int, int *) = dlsym(sdl, "SDL_GL_GetAttribute");
    return get && get(attribute, value);
}

__attribute__((constructor)) static void init(void) {
    const char *path = getenv("SDL_OPENGL_LIBRARY");
    if (path) renderer = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    sdl = dlopen("libSDL3.so", RTLD_NOW | RTLD_LOCAL);
}

// SDL window operations run on the video thread. RenderPearl requests a
// hidden context window and a display window. Android supplies one Surface.
static void prepare(void) {
    SDL_GL_SetAttribute(20, 4); // SDL_GL_CONTEXT_PROFILE_MASK = ES
    SDL_GL_SetAttribute(17, 3); // GLES 3.0
    SDL_GL_SetAttribute(18, 0);
    SDL_GL_SetAttribute(19, 0); // no desktop context flags
}

void *SDL_CreateWindowWithProperties(uint32_t props) {
    if (!window) {
        void *(*create)(uint32_t) = dlsym(sdl, "SDL_CreateWindowWithProperties");
        if (!create) return NULL;
        prepare();
        window = create(props);
    }
    if (window) ++users;
    return window;
}

void *SDL_CreateWindow(const char *title, int w, int h, uint64_t flags) {
    if (!window) {
        void *(*create)(const char *, int, int, uint64_t) = dlsym(sdl, "SDL_CreateWindow");
        if (!create) return NULL;
        prepare();
        window = create(title, w, h, flags);
    }
    if (window) ++users;
    return window;
}

void SDL_DestroyWindow(void *target) {
    if (target && target == window) {
        if (--users) return;
        window = NULL;
    }
    void (*destroy)(void *) = dlsym(sdl, "SDL_DestroyWindow");
    if (destroy) destroy(target);
}

// Foundation asks SDL for hidden shared GL contexts on a second thread.
// A single Android window surface cannot be current on both threads. Use a
// private 1x1 pbuffer for each shared context, leaving SDL's display alone.
#include <EGL/egl.h>
#include <pthread.h>
#include <string.h>
#include <android/log.h>

// GLES enables sRGB writes by default while desktop GL starts with them off.
// Restore the desktop default once, leaving later game state changes alone.
static void desktop_color_defaults(void) {
    const char *driver = getenv("POJAVEXEC_EGL");
    if (!driver || !strstr(driver, "libSimpleFPEWrapper.so")) return;
    const char *(*extensions)(unsigned) = (void *)eglGetProcAddress("glGetString");
    void (*disable)(unsigned) = (void *)eglGetProcAddress("glDisable");
    const char *list = extensions ? extensions(0x1F03 /* GL_EXTENSIONS */) : NULL;
    if (disable && list && strstr(list,"GL_EXT_sRGB_write_control")) {
        disable(0x8DB9 /* GL_FRAMEBUFFER_SRGB_EXT */);
        __android_log_print(ANDROID_LOG_INFO,"LunaGame","SDL GL desktop sRGB write default applied");
    }
}
static EGLContext display_context;
static EGLDisplay display;
static EGLConfig config;
typedef struct Shared {
    EGLContext context;
    EGLSurface surface;
    struct Shared *next;
} Shared;
static Shared *contexts;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static _Thread_local EGLContext offscreen;

void *SDL_GL_CreateContext(void *w) {
    void *(*create)(void *) = dlsym(sdl, "SDL_GL_CreateContext");
    if (!getenv("LUNA_FOUNDATION")) {
        void *ctx = create(w);
        if (ctx) desktop_color_defaults();
        return ctx;
    }
    if (!display_context) {
        void *ctx = create(w);
        if (!ctx) return NULL;
        display = eglGetCurrentDisplay();
        EGLint id, count;
        if (eglQueryContext(display, eglGetCurrentContext(), EGL_CONFIG_ID, &id)) {
            EGLint attrs[] = {EGL_CONFIG_ID, id, EGL_NONE};
            if (eglChooseConfig(display, attrs, &config, 1, &count) && count)
                display_context = eglGetCurrentContext();
        }
        return ctx;
    }
    EGLint attribs[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    EGLint size[] = {EGL_WIDTH, 1, EGL_HEIGHT, 1, EGL_NONE};
    Shared *node = calloc(1, sizeof(*node));
    if (!node) return NULL;
    node->context = eglCreateContext(display, config, display_context, attribs);
    node->surface = eglCreatePbufferSurface(display, config, size);
    if (!node->context || !eglMakeCurrent(display, node->surface, node->surface, node->context)) {
        if (node->surface) eglDestroySurface(display, node->surface);
        if (node->context) eglDestroyContext(display, node->context);
        free(node);
        return NULL;
    }
    pthread_mutex_lock(&lock);
    node->next = contexts;
    contexts = node;
    pthread_mutex_unlock(&lock);
    return offscreen = node->context;
}

bool SDL_GL_MakeCurrent(void *w, void *ctx) {
    bool (*bind)(void *, void *) = dlsym(sdl, "SDL_GL_MakeCurrent");
    if (!display_context) return bind(w, ctx);
    pthread_mutex_lock(&lock);
    for (Shared *n = contexts; n; n = n->next) {
        if (n->context != ctx) continue;
        bool ok = eglMakeCurrent(display, n->surface, n->surface, ctx);
        if (ok) offscreen = ctx;
        pthread_mutex_unlock(&lock);
        return ok;
    }
    pthread_mutex_unlock(&lock);
    if (offscreen) {
        if (!eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT)) return false;
        offscreen = NULL;
        // Invalidate SDL's thread-local current context before re-binding.
        bind(NULL, NULL);
    }
    return bind(w, ctx);
}

void *SDL_GL_GetCurrentContext(void) {
    void *(*current)(void) = dlsym(sdl, "SDL_GL_GetCurrentContext");
    return offscreen ? offscreen : current();
}

bool SDL_GL_DestroyContext(void *ctx) {
    pthread_mutex_lock(&lock);
    for (Shared **p = &contexts; *p; p = &(*p)->next) {
        Shared *n = *p;
        if (n->context != ctx) continue;
        *p = n->next;
        pthread_mutex_unlock(&lock);
        if (offscreen == ctx) SDL_GL_MakeCurrent(NULL, NULL);
        if (n->surface) eglDestroySurface(display, n->surface);
        free(n);
        return eglDestroyContext(display, ctx);
    }
    pthread_mutex_unlock(&lock);
    bool (*destroy)(void *) = dlsym(sdl, "SDL_GL_DestroyContext");
    if (ctx == display_context) display_context = NULL;
    return destroy(ctx);
}

// SDL's Android driver resolves GLES symbols first. The desktop bindings
// must use the GL translation library selected for this instance.
void *SDL_GL_GetProcAddress(const char *name) {
    if (renderer && name && name[0] == 'g' && name[1] == 'l') {
        void *address = dlsym(renderer, name);
        if (address) return address;
        void *(*lookup)(const char *) = dlsym(renderer, "eglGetProcAddress");
        if (lookup && (address = lookup(name))) return address;
    }
    void *(*lookup)(const char *) = dlsym(sdl, "SDL_GL_GetProcAddress");
    return lookup ? lookup(name) : NULL;
}
