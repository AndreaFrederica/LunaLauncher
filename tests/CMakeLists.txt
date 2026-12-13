project(tests)
include(ECMMarkAsTest)
include(ECMMarkNonGuiExecutable)

set(TEST_SOURCES
    FileSystem_test.cpp
    GZip_test.cpp
    GradleSpecifier_test.cpp
    MojangVersionFormat_test.cpp
    Library_test.cpp
    ResourceFolderModel_test.cpp
    ResourcePackParse_test.cpp
    TexturePackParse_test.cpp
    DataPackParse_test.cpp
    ShaderPackParse_test.cpp
    WorldSaveParse_test.cpp
    ParseUtils_test.cpp
    Commandline_test.cpp
    ModrinthUrl_test.cpp
    Task_test.cpp
    INIFile_test.cpp
    JavaVersion_test.cpp
    Packwiz_test.cpp
    Index_test.cpp
    Version_test.cpp
    MetaComponentParse_test.cpp
    CatPack_test.cpp
    XmlLogs_test.cpp
)

# The CMake driver calls each Qt-generated main by its source stem.
create_test_sourcelist(DRIVER_SOURCES LauncherTests.cpp ${TEST_SOURCES})
add_executable(LauncherTests ${DRIVER_SOURCES})
target_link_libraries(LauncherTests PRIVATE Launcher_logic Qt${QT_VERSION_MAJOR}::Test)
target_compile_definitions(LauncherTests PRIVATE QT_FORCE_ASSERTS)
ecm_mark_as_test(LauncherTests)
ecm_mark_nongui_executable(LauncherTests)
foreach(src IN LISTS TEST_SOURCES)
    cmake_path(GET src STEM entry)
    set_property(SOURCE ${src} APPEND PROPERTY COMPILE_DEFINITIONS main=${entry})
    string(REGEX REPLACE "_test$" "" display_name "${entry}")
    add_test(NAME ${display_name} COMMAND LauncherTests ${entry})
endforeach()

# Keep Luna's standalone targets, including the custom theme entry points.
foreach(name IN ITEMS InstanceStore VanillaInstanceLayout VanillaInstall ImportedClientProfile
                      VanillaProviderSync ProgressDialog DownloadIntegrity PCLPack ThemePackage ThemeCenter ClassicWorkflow)
    ecm_add_test(${name}_test.cpp LINK_LIBRARIES Launcher_logic Qt${QT_VERSION_MAJOR}::Test TEST_NAME ${name})
endforeach()
foreach(name IN ITEMS BMCLAPI BMCLAPICompare)
    ecm_add_test(${name}Test.cpp LINK_LIBRARIES Launcher_logic Qt${QT_VERSION_MAJOR}::Test TEST_NAME ${name})
endforeach()

# Match the isolated Meson fixtures without pulling in Launcher_logic.
function(add_isolated_test name)
    cmake_parse_arguments(FIXTURE "" "" "SOURCES;LIBRARIES" ${ARGN})
    ecm_add_test(${name}_test.cpp ${FIXTURE_SOURCES}
        LINK_LIBRARIES Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Test ${FIXTURE_LIBRARIES}
        TEST_NAME ${name})
    target_include_directories(${name} PRIVATE ../launcher ../buildconfig ..)
endfunction()

add_isolated_test(AccountSnapshot SOURCES ../launcher/minecraft/auth/AccountData.cpp ../launcher/minecraft/auth/AuthSession.cpp)
add_isolated_test(WindowsUpdateManifest SOURCES ../launcher/Version.cpp)
add_isolated_test(CurseForgeDownloadPageService SOURCES ../launcher/modplatform/flame/CurseForgeExternalTool.cpp
    LIBRARIES Qt${QT_VERSION_MAJOR}::Network)

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_isolated_test(AppImageUpdate)
    set_tests_properties(AppImageUpdate PROPERTIES TIMEOUT 240)
    if(TARGET PkgConfig::libarchive)
        add_isolated_test(LinuxPortableUpdate LIBRARIES PkgConfig::libarchive)
    else()
        add_isolated_test(LinuxPortableUpdate LIBRARIES LibArchive::LibArchive)
    endif()
    set_tests_properties(LinuxPortableUpdate PROPERTIES TIMEOUT 300)
endif()
