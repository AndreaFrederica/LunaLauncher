#pragma once

/** Load a private Android runtime library through the platform linker. */
extern "C" void* luna_android_load_library(const char* path);

/** Release a handle returned by luna_android_load_library. */
extern "C" void luna_android_unload_library(void* handle);
