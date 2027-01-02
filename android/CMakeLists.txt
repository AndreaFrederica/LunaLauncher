cmake_minimum_required(VERSION 3.22)
project(LunaAndroidAdapter LANGUAGES CXX)
if(NOT ANDROID)
    message(FATAL_ERROR "Use the Qt Android toolchain via pixi run android-adapter")
endif()
find_package(Qt6 6.7 REQUIRED COMPONENTS Core Gui Widgets)
include(adapter/CMakeLists.txt)
luna_android_adapter_sources(adapter_sources adapter_include)
add_library(luna_android_bridge SHARED
    ${adapter_sources}
    ../launcher/platform/JavaProbe.h
    ../launcher/platform/LaunchProcess.h
)
set_target_properties(luna_android_bridge PROPERTIES AUTOMOC ON)
target_compile_features(luna_android_bridge PRIVATE cxx_std_20)
target_include_directories(luna_android_bridge PRIVATE "${adapter_include}" ../launcher)
target_link_libraries(luna_android_bridge PRIVATE Qt6::Widgets android log EGL GLESv2 dl)
