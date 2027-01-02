# Android platform adapter build description.
#
# The shared launcher target owns the final Qt executable because it must keep
# the same Application composition root on desktop and Android. This file
# keeps the adapter implementation list and include boundary with the adapter
# itself; launcher/CMakeLists.txt only asks for the sources when configuring an
# Android target.

set(LUNA_ANDROID_ADAPTER_ROOT "${CMAKE_CURRENT_LIST_DIR}")

function(luna_android_adapter_sources out_sources out_include_directory)
    set(${out_sources}
        "${LUNA_ANDROID_ADAPTER_ROOT}/src/main/cpp/luna_android_bridge.cpp"
        "${LUNA_ANDROID_ADAPTER_ROOT}/src/main/cpp/luna_android_compat.cpp"
        "${LUNA_ANDROID_ADAPTER_ROOT}/src/main/cpp/luna_android_jre.cpp"
        "${LUNA_ANDROID_ADAPTER_ROOT}/src/main/cpp/luna_android_launch_process.cpp"
        "${LUNA_ANDROID_ADAPTER_ROOT}/src/main/cpp/luna_android_java_probe.cpp"
        PARENT_SCOPE
    )
    set(${out_include_directory}
        "${LUNA_ANDROID_ADAPTER_ROOT}/src/main/cpp"
        PARENT_SCOPE
    )
endfunction()
