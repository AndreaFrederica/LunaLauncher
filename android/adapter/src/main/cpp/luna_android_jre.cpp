#include <android/log.h>
#include <jni.h>
#include <sys/system_properties.h>
#include <unistd.h>

#include <dlfcn.h>
#include <fcntl.h>
#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <atomic>
#include <chrono>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <string>
#include <vector>

#include "luna_android_compat.h"
#include "luna_android_jre.h"

namespace {
constexpr const char* tag = "LunaLauncher";

enum class JvmJobState { Starting, Running, Finished };

struct JvmJob {
    std::atomic<JvmJobState> state{JvmJobState::Starting};
    std::atomic<int> result{-999};
    int stdinRead = -1;
    int stdinWrite = -1;
    int stdoutRead = -1;
    int stdoutWrite = -1;
    int stderrRead = -1;
    int stderrWrite = -1;
    std::mutex stdinMutex;
    std::mutex outputMutex;
};

std::mutex jobsMutex;
std::unordered_map<jlong, std::shared_ptr<JvmJob>> jobs;
std::atomic<jlong> nextJobId{1};

using JliLaunch = int (*)(int argc,
                          char** argv,
                          int jargc,
                          const char** jargv,
                          int appClassCount,
                          const char** appClassPath,
                          const char* fullVersion,
                          const char* dotVersion,
                          const char* programName,
                          const char* launcherName,
                          bool javaArgs,
                          bool cpWildcard,
                          bool javaw,
                          int ergo);

std::string androidAbi()
{
    char value[PROP_VALUE_MAX] = {};
    if (__system_property_get("ro.product.cpu.abi", value) <= 0)
        return {};
    return value;
}

std::vector<std::filesystem::path> jliCandidates(const std::filesystem::path& root)
{
    const auto abi = androidAbi();
    std::vector<std::filesystem::path> result;
    if (abi == "x86_64" || abi == "arm64-v8a") {
        const auto legacy = root / "lib" / (abi == "x86_64" ? "amd64" : "aarch64");
        result.push_back(legacy / "jli" / "libjli.so");
        result.push_back(legacy / "libjli.so");
    }
    if (!abi.empty()) {
        result.push_back(root / "lib" / abi / "jli" / "libjli.so");
        result.push_back(root / "lib" / abi / "libjli.so");
    }
    // AngelAuraMC/Pojav Android JRE archives use the normal OpenJDK layout
    // with libjli.so directly under <runtime>/lib. Keep this beside the
    // Amethyst/Pojav ABI-specific layouts rather than requiring a repack.
    result.push_back(root / "lib" / "libjli.so");
    result.push_back(root / "lib" / "jli" / "libjli.so");
    result.push_back(root / "libjli.so");
    return result;
}

std::filesystem::path firstExisting(const std::vector<std::filesystem::path>& candidates)
{
    for (const auto& candidate : candidates)
        if (std::filesystem::exists(candidate))
            return candidate;
    return {};
}

std::string joinLibraryPath(const std::filesystem::path& jli)
{
    const auto lib = jli.parent_path();
    const auto rootLib = lib.parent_path();
    const char* old = std::getenv("LD_LIBRARY_PATH");
    std::string value = lib.string();
    if (!rootLib.empty())
        value += ":" + rootLib.string();
    if (old && *old)
        value += ":" + std::string(old);
    return value;
}

int launchJvm(const char* runtimeRoot, int argc, const char* const* arguments)
{
    if (!runtimeRoot || !*runtimeRoot || argc < 1 || !arguments) {
        __android_log_print(ANDROID_LOG_WARN, tag, "JRE launch rejected: missing runtime root or arguments");
        return -1;
    }
    const auto jli = firstExisting(jliCandidates(std::filesystem::path(runtimeRoot)));
    if (jli.empty()) {
        __android_log_print(ANDROID_LOG_WARN, tag, "JRE launch rejected: no libjli.so below %s", runtimeRoot);
        return -2;
    }
    const auto libraryPath = joinLibraryPath(jli);
    setenv("LD_LIBRARY_PATH", libraryPath.c_str(), 1);
    void* handle = luna_android_load_library(jli.c_str());
    if (!handle)
        return -3;
    auto* entry = reinterpret_cast<JliLaunch>(dlsym(handle, "JLI_Launch"));
    if (!entry) {
        __android_log_print(ANDROID_LOG_WARN, tag, "JRE launch rejected: JLI_Launch missing in %s", jli.c_str());
        luna_android_unload_library(handle);
        return -4;
    }
    std::vector<char*> argv;
    std::vector<std::string> owned;
    owned.reserve(static_cast<size_t>(argc));
    argv.reserve(static_cast<size_t>(argc) + 1);
    for (int i = 0; i < argc; ++i) {
        owned.emplace_back(arguments[i] ? arguments[i] : "");
        argv.push_back(owned.back().data());
    }
    argv.push_back(nullptr);
    __android_log_print(ANDROID_LOG_INFO, tag, "Launching JVM through %s", jli.c_str());
    std::ifstream release(std::filesystem::path(runtimeRoot) / "release");
    std::string version, line;
    while (std::getline(release, line)) {
        if (line.starts_with("JAVA_VERSION=\"")) {
            version = line.substr(14, line.find('"', 14) - 14);
            break;
        }
    }
    const auto dot = version.substr(0, version.find('.', version.starts_with("1.") ? 2 : 0));
    const int result = entry(argc, argv.data(), 0, nullptr, 0, nullptr, version.c_str(), dot.c_str(), argv[0], "luna", false, true, false, 0);
    __android_log_print(ANDROID_LOG_INFO, tag, "JLI_Launch returned %d", result);
    return result;
}

std::shared_ptr<JvmJob> findJob(jlong id)
{
    std::scoped_lock lock(jobsMutex);
    const auto it = jobs.find(id);
    return it == jobs.end() ? nullptr : it->second;
}

std::string jobJson(jlong id, const std::shared_ptr<JvmJob>& job)
{
    const auto state = job->state.load();
    const char* stateText = state == JvmJobState::Starting ? "starting" :
                            state == JvmJobState::Running ? "running" : "finished";
    std::string result = "{\"id\":" + std::to_string(id) + ",\"state\":\"" + stateText + "\"";
    if (state == JvmJobState::Finished)
        result += ",\"exitCode\":" + std::to_string(job->result.load());
    result += "}";
    return result;
}

long long startJvmJob(std::string root, std::vector<std::string> owned, std::vector<std::string> environment = {})
{
    if (owned.empty())
        return 0;

    int inputPipe[2] = { -1, -1 };
    int outputPipe[2] = { -1, -1 };
    int errorPipe[2] = { -1, -1 };
    if (pipe(inputPipe) != 0 || pipe(outputPipe) != 0 || pipe(errorPipe) != 0) {
        __android_log_print(ANDROID_LOG_WARN, tag, "JRE launch rejected: stdin pipe failed (%d)", errno);
        for (const auto fd : inputPipe)
            if (fd >= 0) close(fd);
        for (const auto fd : outputPipe)
            if (fd >= 0) close(fd);
        for (const auto fd : errorPipe)
            if (fd >= 0) close(fd);
        return 0;
    }

    auto job = std::make_shared<JvmJob>();
    job->stdinRead = inputPipe[0];
    job->stdinWrite = inputPipe[1];
    job->stdoutRead = outputPipe[0];
    job->stdoutWrite = outputPipe[1];
    job->stderrRead = errorPipe[0];
    job->stderrWrite = errorPipe[1];
    fcntl(job->stdoutRead, F_SETFL, fcntl(job->stdoutRead, F_GETFL, 0) | O_NONBLOCK);
    fcntl(job->stderrRead, F_SETFL, fcntl(job->stderrRead, F_GETFL, 0) | O_NONBLOCK);
    const jlong id = nextJobId.fetch_add(1);
    {
        std::scoped_lock lock(jobsMutex);
        jobs.emplace(id, job);
    }

    std::thread([id, job, root = std::move(root), owned = std::move(owned), environment = std::move(environment)]() mutable {
        std::vector<const char*> arguments;
        arguments.reserve(owned.size());
        for (const auto& value : owned)
            arguments.push_back(value.c_str());

        const int savedStdin = dup(STDIN_FILENO);
        const int savedStdout = dup(STDOUT_FILENO);
        const int savedStderr = dup(STDERR_FILENO);
        if (savedStdin >= 0)
            dup2(job->stdinRead, STDIN_FILENO);
        if (savedStdout >= 0)
            dup2(job->stdoutWrite, STDOUT_FILENO);
        if (savedStderr >= 0)
            dup2(job->stderrWrite, STDERR_FILENO);
        close(job->stdinRead);
        job->stdinRead = -1;
        {
            std::scoped_lock lock(job->outputMutex);
            close(job->stdoutWrite);
            close(job->stderrWrite);
            job->stdoutWrite = -1;
            job->stderrWrite = -1;
        }
        for (const auto& entry : environment) {
            const auto separator = entry.find('=');
            if (separator != std::string::npos)
                setenv(entry.substr(0, separator).c_str(), entry.substr(separator + 1).c_str(), 1);
        }
        job->state.store(JvmJobState::Running);
        job->result.store(launchJvm(root.c_str(), static_cast<int>(arguments.size()), arguments.data()));
        if (savedStdin >= 0) {
            dup2(savedStdin, STDIN_FILENO);
            close(savedStdin);
        }
        if (savedStdout >= 0) {
            dup2(savedStdout, STDOUT_FILENO);
            close(savedStdout);
        }
        if (savedStderr >= 0) {
            dup2(savedStderr, STDERR_FILENO);
            close(savedStderr);
        }
        {
            std::scoped_lock lock(job->stdinMutex);
            if (job->stdinWrite >= 0) {
                close(job->stdinWrite);
                job->stdinWrite = -1;
            }
        }
        job->state.store(JvmJobState::Finished);
        __android_log_print(ANDROID_LOG_INFO, tag, "Async JVM job %lld finished with %d", static_cast<long long>(id), job->result.load());
    }).detach();
    return id;
}

void copyArgs(JNIEnv* env, jobjectArray args, std::vector<std::string>& owned, std::vector<const char*>& values)
{
    const jsize count = args ? env->GetArrayLength(args) : 0;
    owned.reserve(static_cast<size_t>(count));
    values.reserve(static_cast<size_t>(count));
    for (jsize i = 0; i < count; ++i) {
        auto value = static_cast<jstring>(env->GetObjectArrayElement(args, i));
        const char* text = value ? env->GetStringUTFChars(value, nullptr) : nullptr;
        owned.emplace_back(text ? text : "");
        if (text)
            env->ReleaseStringUTFChars(value, text);
        if (value)
            env->DeleteLocalRef(value);
        values.push_back(owned.back().c_str());
    }
}

}

extern "C" JNIEXPORT jint JNICALL
Java_org_lunalauncher_android_LunaActivity_nativeLaunchJvm(JNIEnv* env, jclass, jstring runtimeRoot, jobjectArray args)
{
    if (!runtimeRoot || !args)
        return -1;
    const char* root = env->GetStringUTFChars(runtimeRoot, nullptr);
    const jsize count = env->GetArrayLength(args);
    std::vector<std::string> owned;
    std::vector<const char*> values;
    owned.reserve(static_cast<size_t>(count));
    values.reserve(static_cast<size_t>(count));
    for (jsize i = 0; i < count; ++i) {
        auto value = static_cast<jstring>(env->GetObjectArrayElement(args, i));
        const char* text = value ? env->GetStringUTFChars(value, nullptr) : nullptr;
        owned.emplace_back(text ? text : "");
        if (text)
            env->ReleaseStringUTFChars(value, text);
        if (value)
            env->DeleteLocalRef(value);
        values.push_back(owned.back().c_str());
    }
    const int result = launchJvm(root, static_cast<int>(values.size()), values.data());
    env->ReleaseStringUTFChars(runtimeRoot, root);
    return result;
}

extern "C" JNIEXPORT jint JNICALL
Java_org_lunalauncher_android_LunaQtActivity_nativeLaunchJvm(JNIEnv* env, jclass, jstring runtimeRoot, jobjectArray args)
{
    return Java_org_lunalauncher_android_LunaActivity_nativeLaunchJvm(env, nullptr, runtimeRoot, args);
}

extern "C" JNIEXPORT jlong JNICALL
Java_org_lunalauncher_android_LunaActivity_nativeLaunchJvmAsync(JNIEnv* env, jclass, jstring runtimeRoot, jobjectArray args)
{
    if (!runtimeRoot || !args)
        return 0;
    const char* rootText = env->GetStringUTFChars(runtimeRoot, nullptr);
    if (!rootText)
        return 0;
    std::string root(rootText);
    env->ReleaseStringUTFChars(runtimeRoot, rootText);

    std::vector<std::string> owned;
    std::vector<const char*> values;
    copyArgs(env, args, owned, values);
    if (values.empty())
        return 0;

    return startJvmJob(std::move(root), std::move(owned));
}

extern "C" JNIEXPORT void JNICALL
Java_org_lunalauncher_android_LunaActivity_nativeConfigureRuntimeRoot(JNIEnv* env, jclass, jstring runtimeRoot)
{
    if (!runtimeRoot)
        return;
    const char* root = env->GetStringUTFChars(runtimeRoot, nullptr);
    if (root) {
        setenv("LUNA_ANDROID_JRE_ROOT", root, 1);
        setenv("LUNA_ANDROID_RUNTIME_ROOT", root, 1);
        __android_log_print(ANDROID_LOG_INFO, tag, "Android runtime root configured: %s", root);
        env->ReleaseStringUTFChars(runtimeRoot, root);
    }
}

extern "C" JNIEXPORT jstring JNICALL
Java_org_lunalauncher_android_LunaActivity_nativePollJvm(JNIEnv* env, jclass, jlong id)
{
    const auto job = findJob(id);
    if (!job)
        return env->NewStringUTF("{\"error\":\"unknown job\"}");
    const auto payload = jobJson(id, job);
    return env->NewStringUTF(payload.c_str());
}

extern "C" JNIEXPORT jstring JNICALL
Java_org_lunalauncher_android_LunaActivity_nativeReadJvm(JNIEnv* env, jclass, jlong id, jint channel)
{
    char buffer[4096];
    const auto count = luna_android_read_jvm(id, channel, buffer, sizeof(buffer));
    if (count <= 0)
        return env->NewStringUTF("");
    return env->NewStringUTF(std::string(buffer, static_cast<size_t>(count)).c_str());
}

extern "C" JNIEXPORT jstring JNICALL
Java_org_lunalauncher_android_LunaQtActivity_nativePollJvm(JNIEnv* env, jclass clazz, jlong id)
{
    return Java_org_lunalauncher_android_LunaActivity_nativePollJvm(env, clazz, id);
}

extern "C" JNIEXPORT jstring JNICALL
Java_org_lunalauncher_android_LunaQtActivity_nativeReadJvm(JNIEnv* env, jclass clazz, jlong id, jint channel)
{
    return Java_org_lunalauncher_android_LunaActivity_nativeReadJvm(env, clazz, id, channel);
}

extern "C" JNIEXPORT jlong JNICALL
Java_org_lunalauncher_android_LunaQtActivity_nativeLaunchJvmAsync(JNIEnv* env, jclass clazz, jstring runtimeRoot, jobjectArray args)
{
    return Java_org_lunalauncher_android_LunaActivity_nativeLaunchJvmAsync(env, clazz, runtimeRoot, args);
}

extern "C" JNIEXPORT void JNICALL
Java_org_lunalauncher_android_LunaQtActivity_nativeConfigureRuntimeRoot(JNIEnv* env, jclass clazz, jstring runtimeRoot)
{
    Java_org_lunalauncher_android_LunaActivity_nativeConfigureRuntimeRoot(env, clazz, runtimeRoot);
}

extern "C" long long luna_android_launch_jvm_async(const char* runtimeRoot,
                                                    int argc,
                                                    const char* const* arguments,
                                                    int environmentCount,
                                                    const char* const* environment)
{
    if (!runtimeRoot || !*runtimeRoot || argc < 1 || !arguments)
        return 0;
    std::vector<std::string> owned;
    owned.reserve(static_cast<size_t>(argc));
    for (int i = 0; i < argc; ++i)
        owned.emplace_back(arguments[i] ? arguments[i] : "");
    std::vector<std::string> env;
    env.reserve(static_cast<size_t>(std::max(0, environmentCount)));
    for (int i = 0; i < environmentCount; ++i)
        env.emplace_back(environment && environment[i] ? environment[i] : "");
    return startJvmJob(runtimeRoot, std::move(owned), std::move(env));
}

extern "C" int luna_android_poll_jvm(long long jobId, int* state, int* exitCode)
{
    const auto job = findJob(static_cast<jlong>(jobId));
    if (!job)
        return 0;
    const auto current = job->state.load();
    if (state)
        *state = current == JvmJobState::Starting ? 1 : current == JvmJobState::Running ? 2 : 3;
    if (exitCode)
        *exitCode = job->result.load();
    return 1;
}

extern "C" int luna_android_write_jvm(long long jobId, const char* data, std::size_t size)
{
    const auto job = findJob(static_cast<jlong>(jobId));
    if (!job || !data || size == 0)
        return 0;
    std::scoped_lock lock(job->stdinMutex);
    if (job->stdinWrite < 0)
        return 0;
    const auto written = write(job->stdinWrite, data, size);
    return written < 0 ? 0 : static_cast<int>(written);
}

extern "C" int luna_android_read_jvm(long long jobId, int channel, char* data, std::size_t size)
{
    const auto job = findJob(static_cast<jlong>(jobId));
    if (!job || !data || size == 0 || (channel != 0 && channel != 1))
        return -1;
    std::scoped_lock lock(job->outputMutex);
    int* descriptor = channel == 0 ? &job->stdoutRead : &job->stderrRead;
    if (*descriptor < 0)
        return -1;
    const auto count = read(*descriptor, data, size);
    if (count > 0)
        return static_cast<int>(count);
    if (count == 0 || (count < 0 && errno != EAGAIN && errno != EWOULDBLOCK)) {
        close(*descriptor);
        *descriptor = -1;
        return -1;
    }
    return 0;
}

extern "C" void luna_android_kill_jvm(long long jobId)
{
    const auto job = findJob(static_cast<jlong>(jobId));
    if (!job)
        return;
    std::scoped_lock lock(job->stdinMutex);
    if (job->stdinWrite >= 0) {
        close(job->stdinWrite);
        job->stdinWrite = -1;
    }
}
