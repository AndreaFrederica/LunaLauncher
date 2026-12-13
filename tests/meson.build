test_cpp_args = ['-DQT_FORCE_ASSERTS']

test_sources = [
  'FileSystem_test.cpp',
  'InstanceStore_test.cpp',
  'VanillaInstanceLayout_test.cpp',
  'VanillaInstall_test.cpp',
  'ImportedClientProfile_test.cpp',
  'VanillaProviderSync_test.cpp',
  'GZip_test.cpp',
  'GradleSpecifier_test.cpp',
  'MojangVersionFormat_test.cpp',
  'Library_test.cpp',
  'BMCLAPITest.cpp',
  'BMCLAPICompareTest.cpp',
  'ResourceFolderModel_test.cpp',
  'ResourcePackParse_test.cpp',
  'TexturePackParse_test.cpp',
  'DataPackParse_test.cpp',
  'ShaderPackParse_test.cpp',
  'WorldSaveParse_test.cpp',
  'ParseUtils_test.cpp',
  'Commandline_test.cpp',
  'ModrinthUrl_test.cpp',
  'Task_test.cpp',
  'ProgressDialog_test.cpp',
  'DownloadIntegrity_test.cpp',
  'INIFile_test.cpp',
  'JavaVersion_test.cpp',
  'Packwiz_test.cpp',
  'PCLPack_test.cpp',
  'Index_test.cpp',
  'Version_test.cpp',
  'MetaComponentParse_test.cpp',
  'CatPack_test.cpp',
  'ThemePackage_test.cpp',
  'ThemeCenter_test.cpp',
  'ClassicWorkflow_test.cpp',
  'XmlLogs_test.cpp',
]

test_inc = include_directories('..', '../launcher')
test_inc_with_buildconfig = [test_inc, buildconfig_inc]
windows_update_moc = qt.preprocess(moc_sources: files('WindowsUpdateManifest_test.cpp'),
  include_directories: test_inc_with_buildconfig, dependencies: [qt_core_dep, qt_test_dep])
windows_update_test = executable('WindowsUpdateManifest_test',
  files('WindowsUpdateManifest_test.cpp', '../launcher/Version.cpp') + windows_update_moc,
  cpp_args: test_cpp_args,
  include_directories: test_inc_with_buildconfig, dependencies: [qt_core_dep, qt_test_dep])
test('WindowsUpdateManifest_test', windows_update_test)
if is_linux
  appimage_update_moc = qt.preprocess(moc_sources: files('AppImageUpdate_test.cpp'),
    include_directories: test_inc_with_buildconfig, dependencies: [qt_core_dep, qt_test_dep])
  appimage_update_test = executable('AppImageUpdate_test',
    files('AppImageUpdate_test.cpp') + appimage_update_moc,
    cpp_args: test_cpp_args,
    include_directories: test_inc_with_buildconfig, dependencies: [qt_core_dep, qt_test_dep])
  test('AppImageUpdate_test', appimage_update_test, timeout: 240)
  portable_update_moc = qt.preprocess(moc_sources: files('LinuxPortableUpdate_test.cpp'),
    include_directories: test_inc_with_buildconfig, dependencies: [qt_core_dep, qt_test_dep])
  portable_update_test = executable('LinuxPortableUpdate_test',
    files('LinuxPortableUpdate_test.cpp') + portable_update_moc,
    cpp_args: test_cpp_args,
    include_directories: test_inc_with_buildconfig, dependencies: [qt_core_dep, qt_test_dep, libarchive_dep])
  test('LinuxPortableUpdate_test', portable_update_test, timeout: 300)
endif
snapshot_moc = qt.preprocess(moc_sources: files('AccountSnapshot_test.cpp'),
  include_directories: test_inc_with_buildconfig, dependencies: [qt_core_dep, qt_network_dep, qt_test_dep])
snapshot_test = executable('AccountSnapshot_test',
  files('AccountSnapshot_test.cpp', '../launcher/minecraft/auth/AccountData.cpp', '../launcher/minecraft/auth/AuthSession.cpp') + snapshot_moc,
  cpp_args: test_cpp_args,
  include_directories: test_inc_with_buildconfig, dependencies: [qt_core_dep, qt_network_dep, qt_test_dep])
test('AccountSnapshot_test', snapshot_test, args: ['-o', '-,txt'])
test_qt_deps = [
  libarchive_dep,
  qt_core_dep,
  qt_gui_dep,
  qt_widgets_dep,
  qt_network_dep,
  qt_networkauth_dep,
  qt_concurrent_dep,
  qt_websockets_dep,
  qt_xml_dep,
  qt_opengl_dep,
  qt_multimedia_dep,
  qt_test_dep,
]

foreach test_source : test_sources
  test_name = test_source.split('/')[-1].replace('.cpp', '')
  test_moc_generated = qt.preprocess(
    moc_sources: files(test_source),
    include_directories: test_inc_with_buildconfig,
    dependencies: test_qt_deps,
  )
  test_exe = executable(
    test_name,
    files(test_source) + test_moc_generated,
    include_directories: test_inc_with_buildconfig,
    link_with: launcher_logic,
    cpp_args: test_cpp_args,
    dependencies: test_qt_deps,
  )
  test(test_name, test_exe, timeout: test_name == 'ClassicWorkflow_test' ? 90 : 30)
endforeach

curseforge_external_tool_test_source = 'CurseForgeDownloadPageService_test.cpp'
curseforge_external_tool_test_moc = qt.preprocess(
  moc_sources: files(curseforge_external_tool_test_source),
  include_directories: test_inc_with_buildconfig,
  dependencies: [qt_core_dep, qt_test_dep],
)
curseforge_external_tool_test = executable(
  'CurseForgeDownloadPageService_test',
  files(
    curseforge_external_tool_test_source,
    '../launcher/modplatform/flame/CurseForgeExternalTool.cpp',
  ) + curseforge_external_tool_test_moc,
  cpp_args: test_cpp_args,
  include_directories: test_inc_with_buildconfig,
  dependencies: [qt_core_dep, qt_test_dep, qt_network_dep],
)
test('CurseForgeDownloadPageService_test', curseforge_external_tool_test)
