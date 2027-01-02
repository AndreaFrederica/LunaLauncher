#pragma once

#include <cstddef>

/** Opaque asynchronous JVM transport used by the shared launch-process API. */
extern "C" long long luna_android_launch_jvm_async(const char* runtimeRoot,
                                                     int argc,
                                                     const char* const* arguments,
                                                     int environmentCount,
                                                     const char* const* environment);
/** Returns 0 for missing, 1 for starting, 2 for running, 3 for finished. */
extern "C" int luna_android_poll_jvm(long long jobId, int* state, int* exitCode);
/** Write launcher handshake bytes to the JVM's stdin pipe. */
extern "C" int luna_android_write_jvm(long long jobId, const char* data, std::size_t size);
/** Read captured JVM output; channel 0 is stdout and channel 1 is stderr. */
extern "C" int luna_android_read_jvm(long long jobId, int channel, char* data, std::size_t size);
/** Close the JVM's stdin pipe, allowing the Java entry point to observe EOF. */
extern "C" void luna_android_kill_jvm(long long jobId);
