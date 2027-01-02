#include <android/log.h>
#include <android/native_window.h>
#include <android/native_window_jni.h>
#include <jni.h>
#include <EGL/egl.h>
#include <GLES2/gl2.h>
#include <dlfcn.h>

#include <deque>
#include <cstdlib>
#include <mutex>
#include <sstream>
#include <string>
#include <vector>

#include <QGuiApplication>
#include <QApplication>
#include <QCoreApplication>
#include <QMouseEvent>
#include <QWidget>
#include <QWindow>
#include <QtGui/6.7.3/QtGui/qpa/qwindowsysteminterface.h>

#include "luna_android_compat.h"

namespace {
enum class EventType { Touch = 0, Key = 1, Text = 2, Mouse = 3, Surface = 4, Gamepad = 5 };

struct QueuedEvent {
    EventType type;
    int code = 0;
    bool pressed = false;
    float x = 0;
    float y = 0;
    float dx = 0;
    float dy = 0;
    std::string text;
};

std::mutex surfaceMutex;
ANativeWindow* surface = nullptr;
std::mutex eventMutex;
std::deque<QueuedEvent> events;
std::mutex runtimeMutex;
std::vector<void*> runtimeLibraries;
constexpr size_t maxEvents = 2048;
// This flag describes the Android transport host lifecycle. It must not be
// confused with the launcher business core, which is owned by Application and
// will be attached behind this transport boundary later.
bool hostRunning = false;
JavaVM* javaVm = nullptr;
jobject activityObject = nullptr;
int surfaceWidth = 0;
int surfaceHeight = 0;

const char* eventType(EventType type)
{
    switch (type) {
        case EventType::Touch: return "touch";
        case EventType::Key: return "key";
        case EventType::Text: return "text";
        case EventType::Mouse: return "mouse";
        case EventType::Surface: return "surface";
        case EventType::Gamepad: return "gamepad";
    }
    return "unknown";
}

std::string jsonEscape(const std::string& value)
{
    std::string result;
    result.reserve(value.size() + 2);
    for (const char ch : value) {
        if (ch == '\\' || ch == '"') {
            result.push_back('\\');
            result.push_back(ch);
        } else if (ch == '\n') {
            result += "\\n";
        } else if (ch == '\r') {
            result += "\\r";
        } else {
            result.push_back(ch);
        }
    }
    return result;
}

std::string eventJson(const QueuedEvent& event)
{
    std::ostringstream out;
    out << "{\"type\":\"" << eventType(event.type) << "\",\"code\":" << event.code
        << ",\"pressed\":" << (event.pressed ? "true" : "false") << ",\"x\":" << event.x
        << ",\"y\":" << event.y << ",\"dx\":" << event.dx << ",\"dy\":" << event.dy;
    if (!event.text.empty())
        out << ",\"text\":\"" << jsonEscape(event.text) << "\"";
    if (event.type == EventType::Gamepad)
        out << ",\"axis\":" << event.code << ",\"value\":" << event.dx;
    out << "}";
    return out.str();
}

std::string graphicsCapabilitiesJson()
{
    bool egl = false;
    EGLDisplay display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (display != EGL_NO_DISPLAY) {
        EGLint major = 0;
        EGLint minor = 0;
        egl = eglInitialize(display, &major, &minor) == EGL_TRUE;
        if (egl)
            eglTerminate(display);
    }
    bool vulkan = false;
    void* vulkanLibrary = dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
    if (vulkanLibrary) {
        vulkan = dlsym(vulkanLibrary, "vkGetInstanceProcAddr") != nullptr;
        dlclose(vulkanLibrary);
    }
    std::ostringstream out;
    out << "{\"egl\":" << (egl ? "true" : "false")
        << ",\"gles2\":true,\"vulkan\":" << (vulkan ? "true" : "false")
        << ",\"surfaceWidth\":" << surfaceWidth << ",\"surfaceHeight\":" << surfaceHeight << "}";
    return out.str();
}

void enqueue(QueuedEvent event)
{
    std::scoped_lock lock(eventMutex);
    if (events.size() == maxEvents)
        events.pop_front();
    events.push_back(std::move(event));
}

void logEvent(const char* name, const QueuedEvent& event)
{
    __android_log_print(ANDROID_LOG_VERBOSE, "LunaLauncher", "%s code=%d pressed=%d x=%f y=%f dx=%f dy=%f text=%s",
                        name, event.code, event.pressed, event.x, event.y, event.dx, event.dy, event.text.c_str());
}

bool loadRuntimeLibrary(JNIEnv* env, jstring javaPath)
{
    if (!javaPath)
        return false;
    const char* path = env->GetStringUTFChars(javaPath, nullptr);
    if (!path)
        return false;
    void* handle = luna_android_load_library(path);
    env->ReleaseStringUTFChars(javaPath, path);
    if (!handle)
        return false;
    std::scoped_lock lock(runtimeMutex);
    runtimeLibraries.push_back(handle);
    return true;
}
}

extern "C" JNIEXPORT void JNICALL
Java_org_lunalauncher_android_LunaActivity_nativeSurfaceCreated(JNIEnv* env, jclass, jobject javaSurface)
{
    std::scoped_lock lock(surfaceMutex);
    if (surface)
        ANativeWindow_release(surface);
    surface = ANativeWindow_fromSurface(env, javaSurface);
    enqueue(QueuedEvent{ EventType::Surface });
    __android_log_print(ANDROID_LOG_INFO, "LunaLauncher", "Android Surface created");
}

extern "C" JNIEXPORT void JNICALL
Java_org_lunalauncher_android_LunaActivity_nativeSurfaceChanged(JNIEnv*, jclass, jint width, jint height)
{
    surfaceWidth = width;
    surfaceHeight = height;
    QueuedEvent event{ EventType::Surface };
    event.x = static_cast<float>(width);
    event.y = static_cast<float>(height);
    enqueue(event);
    logEvent("surfaceChanged", event);
}

extern "C" JNIEXPORT jstring JNICALL
Java_org_lunalauncher_android_LunaActivity_nativeGraphicsCapabilities(JNIEnv* env, jclass)
{
    const auto payload = graphicsCapabilitiesJson();
    return env->NewStringUTF(payload.c_str());
}

extern "C" JNIEXPORT jstring JNICALL
Java_org_lunalauncher_android_LunaActivity_nativeExecute(JNIEnv* env, jobject, jstring operation, jstring)
{
    const char* value = operation ? env->GetStringUTFChars(operation, nullptr) : nullptr;
    const std::string name = value ? value : "";
    if (value)
        env->ReleaseStringUTFChars(operation, value);
    std::string payload;
    if (name == "platform.capabilities") {
        payload = graphicsCapabilitiesJson();
        if (payload.size() > 1)
            payload.insert(payload.size() - 1, ",\"android\":true,\"virtualKeyboard\":true,\"virtualMouse\":true,\"inputOverlay\":true");
    } else if (name == "event.poll") {
        std::scoped_lock lock(eventMutex);
        if (!events.empty()) {
            payload = eventJson(events.front());
            events.pop_front();
        } else {
            payload = "null";
        }
    } else {
        payload = "{\"error\":\"unsupported operation\"}";
    }
    return env->NewStringUTF(payload.c_str());
}

extern "C" JNIEXPORT void JNICALL
Java_org_lunalauncher_android_LunaActivity_nativeSurfaceDestroyed(JNIEnv*, jclass)
{
    std::scoped_lock lock(surfaceMutex);
    if (surface) {
        ANativeWindow_release(surface);
        surface = nullptr;
    }
    __android_log_print(ANDROID_LOG_INFO, "LunaLauncher", "Android Surface destroyed");
}

extern "C" JNIEXPORT void JNICALL
Java_org_lunalauncher_android_LunaActivity_nativeHostStart(JNIEnv* env, jobject activity)
{
    std::scoped_lock lock(eventMutex);
    if (activityObject)
        env->DeleteGlobalRef(activityObject);
    env->GetJavaVM(&javaVm);
    activityObject = env->NewGlobalRef(activity);
    hostRunning = true;
    __android_log_print(ANDROID_LOG_INFO, "LunaLauncher", "Android host bridge started");
}

extern "C" JNIEXPORT void JNICALL
Java_org_lunalauncher_android_LunaActivity_nativeHostStop(JNIEnv* env, jobject)
{
    std::scoped_lock lock(eventMutex);
    hostRunning = false;
    events.clear();
    if (activityObject) {
        env->DeleteGlobalRef(activityObject);
        activityObject = nullptr;
    }
    {
        std::scoped_lock runtimeLock(runtimeMutex);
        for (void* handle : runtimeLibraries)
            luna_android_unload_library(handle);
        runtimeLibraries.clear();
    }
    __android_log_print(ANDROID_LOG_INFO, "LunaLauncher", "Android host bridge stopped");
}

extern "C" JNIEXPORT jboolean JNICALL
Java_org_lunalauncher_android_LunaActivity_nativeLoadRuntimeLibrary(JNIEnv* env, jclass, jstring path)
{
    // This deliberately uses native dlopen instead of System.load(). Android's
    // Java loader invokes JNI_OnLoad, which is wrong for game-side SDL/LWJGL
    // libraries that expose JNI symbols for a separately-created JVM.
    return loadRuntimeLibrary(env, path) ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT jstring JNICALL
Java_org_lunalauncher_android_LunaActivity_nativePollInputEvent(JNIEnv* env, jclass)
{
    std::string payload;
    {
        std::scoped_lock lock(eventMutex);
        if (!hostRunning || events.empty())
            return nullptr;
        payload = eventJson(events.front());
        events.pop_front();
    }
    return env->NewStringUTF(payload.c_str());
}

extern "C" JNIEXPORT void JNICALL
Java_org_lunalauncher_android_LunaActivity_nativeTouchEvent(JNIEnv*, jclass, jint action, jfloat x, jfloat y, jfloat dx, jfloat dy)
{
    QueuedEvent event{ EventType::Touch };
    event.code = action;
    event.x = x;
    event.y = y;
    event.dx = dx;
    event.dy = dy;
    enqueue(event);
    logEvent("touch", event);
}

extern "C" JNIEXPORT void JNICALL
Java_org_lunalauncher_android_LunaActivity_nativeKeyEvent(JNIEnv*, jclass, jint keyCode, jboolean pressed)
{
    QueuedEvent event{ EventType::Key };
    event.code = keyCode;
    event.pressed = pressed;
    enqueue(event);
    logEvent("key", event);
}

extern "C" JNIEXPORT void JNICALL
Java_org_lunalauncher_android_LunaActivity_nativeMouseEvent(JNIEnv*, jclass, jint button, jboolean pressed, jfloat dx, jfloat dy)
{
    QueuedEvent event{ EventType::Mouse };
    event.code = button;
    event.pressed = pressed;
    event.dx = dx;
    event.dy = dy;
    enqueue(event);
    logEvent("mouse", event);
}

extern "C" JNIEXPORT void JNICALL
Java_org_lunalauncher_android_LunaActivity_nativeGamepadEvent(JNIEnv*, jclass, jint axis, jfloat value)
{
    QueuedEvent event{ EventType::Gamepad };
    event.code = axis;
    event.dx = value;
    enqueue(event);
    logEvent("gamepad", event);
}

extern "C" JNIEXPORT void JNICALL
Java_org_lunalauncher_android_LunaActivity_nativeTextEvent(JNIEnv* env, jclass, jstring text)
{
    QueuedEvent event{ EventType::Text };
    if (text) {
        const char* value = env->GetStringUTFChars(text, nullptr);
        if (value) {
            event.text = value;
            env->ReleaseStringUTFChars(text, value);
        }
    }
    enqueue(event);
    logEvent("text", event);
}

extern "C" JNIEXPORT void JNICALL
Java_org_lunalauncher_android_LunaActivity_nativeConfigureStorage(JNIEnv* env, jclass, jstring appDataPath, jstring treeUri)
{
    const char* appData = appDataPath ? env->GetStringUTFChars(appDataPath, nullptr) : nullptr;
    const char* tree = treeUri ? env->GetStringUTFChars(treeUri, nullptr) : nullptr;
    __android_log_print(ANDROID_LOG_INFO, "LunaLauncher", "storage appData=%s treeUri=%s",
                        appData ? appData : "", tree ? tree : "");
    if (appData)
        env->ReleaseStringUTFChars(appDataPath, appData);
    if (tree)
        env->ReleaseStringUTFChars(treeUri, tree);
}

extern "C" JNIEXPORT void JNICALL
Java_org_lunalauncher_android_LunaActivity_nativeConfigureJavaCheckPath(JNIEnv* env, jclass, jstring path)
{
    if (!path)
        return;
    const char* value = env->GetStringUTFChars(path, nullptr);
    if (value) {
        setenv("LUNA_ANDROID_JAVACHECK_PATH", value, 1);
        __android_log_print(ANDROID_LOG_INFO, "LunaLauncher", "Android JavaCheck path configured: %s", value);
        env->ReleaseStringUTFChars(path, value);
    }
}

// The production Qt host uses the same bridge state as the standalone
// LunaActivity probe. Keeping these thin aliases here avoids a second native
// transport implementation while allowing QtActivity to attach its lifecycle
// after Qt has loaded libLunaLauncher_<abi>.so.
extern "C" JNIEXPORT void JNICALL
Java_org_lunalauncher_android_LunaQtActivity_nativeHostStart(JNIEnv* env, jobject activity)
{
    Java_org_lunalauncher_android_LunaActivity_nativeHostStart(env, activity);
}

extern "C" JNIEXPORT void JNICALL
Java_org_lunalauncher_android_LunaQtActivity_nativeHostStop(JNIEnv* env, jobject activity)
{
    Java_org_lunalauncher_android_LunaActivity_nativeHostStop(env, activity);
}

extern "C" JNIEXPORT jstring JNICALL
Java_org_lunalauncher_android_LunaQtActivity_nativeGraphicsCapabilities(JNIEnv* env, jclass clazz)
{
    return Java_org_lunalauncher_android_LunaActivity_nativeGraphicsCapabilities(env, clazz);
}

extern "C" JNIEXPORT jstring JNICALL
Java_org_lunalauncher_android_LunaQtActivity_nativePollInputEvent(JNIEnv* env, jclass clazz)
{
    return Java_org_lunalauncher_android_LunaActivity_nativePollInputEvent(env, clazz);
}

extern "C" JNIEXPORT jboolean JNICALL
Java_org_lunalauncher_android_LunaQtActivity_nativeLoadRuntimeLibrary(JNIEnv* env, jclass clazz, jstring path)
{
    return Java_org_lunalauncher_android_LunaActivity_nativeLoadRuntimeLibrary(env, clazz, path);
}

extern "C" JNIEXPORT void JNICALL
Java_org_lunalauncher_android_LunaQtActivity_nativeSurfaceCreated(JNIEnv* env, jclass clazz, jobject surface)
{
    Java_org_lunalauncher_android_LunaActivity_nativeSurfaceCreated(env, clazz, surface);
}

extern "C" JNIEXPORT void JNICALL
Java_org_lunalauncher_android_LunaQtActivity_nativeSurfaceChanged(JNIEnv* env, jclass clazz, jint width, jint height)
{
    Java_org_lunalauncher_android_LunaActivity_nativeSurfaceChanged(env, clazz, width, height);
}

extern "C" JNIEXPORT void JNICALL
Java_org_lunalauncher_android_LunaQtActivity_nativeSurfaceDestroyed(JNIEnv* env, jclass clazz)
{
    Java_org_lunalauncher_android_LunaActivity_nativeSurfaceDestroyed(env, clazz);
}

extern "C" JNIEXPORT void JNICALL
Java_org_lunalauncher_android_LunaInputOverlayView_nativeKeyEvent(JNIEnv* env, jclass clazz, jint keyCode, jboolean pressed)
{
    Java_org_lunalauncher_android_LunaActivity_nativeKeyEvent(env, clazz, keyCode, pressed);
}

extern "C" JNIEXPORT void JNICALL
Java_org_lunalauncher_android_LunaInputOverlayView_nativeMouseEvent(
    JNIEnv* env, jclass clazz, jint button, jboolean pressed, jfloat dx, jfloat dy)
{
    Java_org_lunalauncher_android_LunaActivity_nativeMouseEvent(env, clazz, button, pressed, dx, dy);
}

// Qt 6.7's Android touch bridge reports a touch event to the QWindow and
// accepts it before QWidget can synthesize a mouse click.  The Classic host
// uses this small bridge to inject the equivalent mouse event into the same
// active QWindow, keeping button activation shared across every QWidget page
// and modal child window.
extern "C" JNIEXPORT void JNICALL
Java_org_qtproject_qt_android_QtWindow_lunaMouseEvent(JNIEnv*, jclass, jint action, jint, jfloat x, jfloat y)
{
    QWindow* window = QGuiApplication::focusWindow();
    if (!window)
        if (auto* widget = qApp->activeWindow())
            window = widget->windowHandle();
    if (!window) {
        const auto windows = QGuiApplication::topLevelWindows();
        if (!windows.isEmpty())
            window = windows.constLast();
    }
    if (!window)
        return;

    const QPointF localPos(x, y);
    const QPointF globalPos = window->mapToGlobal(localPos);
    if (action == 3)
        action = 1;
    const auto type = action == 0 ? QEvent::MouseButtonPress
                                  : action == 1 ? QEvent::MouseButtonRelease : QEvent::MouseMove;
    const auto button = type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton;
    const auto buttons = type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton;
    QWidget* target = QApplication::widgetAt(globalPos.toPoint());
    QWidget* rootWidget = nullptr;
    for (auto* widget : QApplication::topLevelWidgets()) {
        if (widget->windowHandle() == window) {
            rootWidget = widget;
            break;
        }
    }
    if (!rootWidget)
        rootWidget = qApp->activeWindow();
    if (!target) {
        if (rootWidget) {
            target = rootWidget->childAt(localPos.toPoint());
            if (!target)
                target = rootWidget;
        }
    }
    if (target) {
        const QPointF targetPos(target->mapFromGlobal(globalPos.toPoint()));
        // The JNI callback runs on Android's UI thread while Qt may still be
        // inside its platform event dispatch.  Synchronous sendEvent() can
        // re-enter QWidget repainting and invalidate the Android backing
        // surface (QPainter::begin crash). Queue the equivalent event so Qt
        // dispatches it at a safe event-loop boundary.
        QCoreApplication::postEvent(
            target,
            new QMouseEvent(type, targetPos, targetPos, globalPos, button, buttons, Qt::NoModifier,
                            Qt::MouseEventNotSynthesized));
    } else {
        QWindowSystemInterface::handleMouseEvent(window, localPos, globalPos, buttons, button, type);
    }
}

extern "C" JNIEXPORT void JNICALL
Java_org_lunalauncher_android_LunaQtActivity_nativeConfigureStorage(
    JNIEnv* env, jclass clazz, jstring appDataPath, jstring treeUri)
{
    Java_org_lunalauncher_android_LunaActivity_nativeConfigureStorage(env, clazz, appDataPath, treeUri);
}

extern "C" JNIEXPORT void JNICALL
Java_org_lunalauncher_android_LunaQtActivity_nativeConfigureJavaCheckPath(JNIEnv* env, jclass clazz, jstring path)
{
    Java_org_lunalauncher_android_LunaActivity_nativeConfigureJavaCheckPath(env, clazz, path);
}
