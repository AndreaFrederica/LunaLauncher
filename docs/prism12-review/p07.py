"""P07: read-only protocol wiring audit and prebuilt Qt parser test. No shell URL dispatch."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import plistlib
import re
import shutil
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def qt_parser():
    binary = ROOT/'build-meson-release/tests/ModrinthUrl_test.exe'
    runtime = ROOT/'install-release'
    names = re.findall(r'QTest::newRow\("([^"]+)"\)', (ROOT/'tests/ModrinthUrl_test.cpp').read_text())
    assert len(names) >= 7 and len(set(names)) == len(names)
    with tempfile.TemporaryDirectory(prefix='luna-p07-') as tmp:
        folder = Path(tmp)
        target = folder/binary.name
        dlls = [runtime/'Qt6Core.dll', runtime/'Qt6Gui.dll', ROOT/'third_party/qt/6.10.1/msvc2022_64/bin/Qt6Test.dll']
        files = [binary,*dlls]
        hashes = {p.name:sha(p) for p in files}
        for p in files:
            shutil.copyfile(p,folder/p.name)
        assert all(sha(folder/p.name)==hashes[p.name]==sha(p) for p in files)
        env = dict(os.environ, TMP=tmp, TEMP=tmp, QT_QPA_PLATFORM='offscreen', QT_PLUGIN_PATH=tmp, PATH=str(Path(os.environ['SystemRoot'])/'System32'))
        proc = subprocess.run([str(target),'-v1','-o','report.txt,txt'],cwd=tmp,env=env,stdout=subprocess.PIPE,stderr=subprocess.STDOUT,timeout=40)
        output = (folder/'report.txt').read_text(encoding='utf8') if (folder/'report.txt').exists() else proc.stdout.decode('utf8',errors='replace')
        print(output)
        assert proc.returncode == 0, proc.returncode
        passed = re.findall(r'^PASS\s+: ModrinthUrlTest::(?:parseModpackLink|rejectInvalidLinks)\(([^)]*)\)',output,re.M)
        assert sorted(passed)==sorted(names) and '0 failed, 0 skipped' in output, passed
        return dict(binary=hashes[binary.name],dlls={p.name:hashes[p.name] for p in dlls},passed=passed,
                    totals=next(line for line in output.splitlines() if line.startswith('Totals:')))


def ownership_examples(registration):
    """Executable examples for the reviewed Compact policy, NOT a Rust or Windows execution."""
    template = json.loads(re.search(r'let launcher_command = format!\((.+), launcher.display\(\)\);',registration)[1])
    home = r'C:\P07 Space\Luna'
    exe = home + r'\lunalauncher.exe'
    command = template.format(exe)
    assert command == f'"{exe}" "%1"'
    def normal(path):
        return path.replace('/',chr(92)).removeprefix('\\\\?\\').rstrip(chr(92)).lower()
    cases = [
        ('owned',home,command,True),
        ('normalized',home.upper()+'/',template.format(exe.lower().replace(chr(92),'/')),True),
        ('second install',home+'2',command,False),
        ('missing install',None,command,False),
        ('another handler',home,template.format(r'C:\Other\lunalauncher.exe'),False),
        ('extra option',home,command+' --other',False),
        ('unquoted URL',home,command.replace('"%1"','%1'),False),
        ('missing command',home,None,False),
    ]
    decisions = {}
    for name,registered,value,expected in cases:
        parsed = re.fullmatch(r'"([^"]+)" "%1"',value or '')
        remove = bool(normal(registered or '') == normal(home) and parsed and normal(parsed[1]) == normal(exe))
        assert remove == expected, name
        decisions[name] = 'remove' if remove else 'keep'
    return decisions


def audit():
    sources = {}
    def read(path):
        sources[path]=sha(ROOT/path)
        return (ROOT/path).read_text(encoding='utf-8-sig')
    def ordered(text,*steps):
        pos=0
        for step in steps:
            pos=text.index(step,pos)+len(step)
    rs=read('installer-shell/src/platform.rs')
    app=read('installer-shell/src/app.rs')
    assert 'configure_windows_installation(destination, self.setup.portable_mode)' in app
    assert 'remove_windows_installation(&install_dir)' in app
    assert 'configure_windows_installation(target, saved.portable_mode)' in read('installer-shell/src/update.rs')
    registration=rs.split('fn register_windows_installation_at(')[1].split('\n}')[0]
    removal=rs.split('fn unregister_windows_installation_at(')[1].split('\n}')[0]
    ordered(rs,'if !portable {','register_windows_installation(install_dir)?;')
    loop='for protocol in ["curseforge", "modrinth", "lunalauncher"]'
    ordered(registration,'launcher_path(install_dir, "lunalauncher")',r'let launcher_command = format!("\"{}\" \"%1\"", launcher.display());',
            'set_value("InstallDir"',loop,r'Software\\Classes\\{protocol}', 'set_value("URL Protocol", &"")',
            r'create_subkey("shell\\open\\command")','command.set_value("", &launcher_command)')
    ordered(removal,'"InstallDir"','!= Some(normalized_path_string','return Ok(());','launcher_path(install_dir, "lunalauncher")',
            loop,r'Software\\Classes\\{protocol}',r'{key}\\shell\\open\\command', '''strip_prefix('"')''',
            r'strip_suffix("\" \"%1\"")','normalized_path_string(binary) == normalized_path_string','delete_registry_tree(&hkcu, &key)')
    assert removal.count('delete_registry_tree(&hkcu, &key)')==1
    ordered(rs,'fn normalized_path_string(', 'windows_script_path(', 'trim_end_matches(', 'to_ascii_lowercase()')
    assert 'install_dir.join(format!("{stem}.exe"))' in rs
    assert 'RegKey::predef(HKEY_CURRENT_USER)' in rs
    decisions=ownership_examples(registration)
    nsi=read('program_info/win_install.nsi.in')
    setup,uninstall=nsi.split('Section "Uninstall"',1)
    ordered(setup,r'WriteRegStr HKCU Software\Classes\modrinth "URL Protocol" ""',
            r'WriteRegStr HKCU Software\Classes\modrinth\shell\open\command ""', r'"$INSTDIR\@Launcher_APP_BINARY_NAME@.exe" "%1"')
    gaps=[]
    ordered(uninstall,r'ReadRegStr $0 HKCU SOFTWARE\@Launcher_CommonName@ "InstallDir"',
            '${If} $0 == "$INSTDIR"',r'ReadRegStr $1 HKCU Software\Classes\modrinth\shell\open\command ""',
            '${If} $1 == ',r'"$INSTDIR\@Launcher_APP_BINARY_NAME@.exe" "%1"',
            r'DeleteRegValue HKCU Software\Classes\modrinth\shell\open\command ""',
            r'DeleteRegValue HKCU Software\Classes\modrinth "URL Protocol"',
            r'DeleteRegKey /ifempty HKCU Software\Classes\modrinth', '${EndIf}', '${EndIf}')
    assert r'DeleteRegKey HKCU Software\Classes\modrinth' not in uninstall
    desktop=read('program_info/org.lunalauncher.LunaLauncher.desktop.in')
    assert 'Exec=@Launcher_APP_BINARY_NAME@ %U' in desktop and ';x-scheme-handler/modrinth;' in desktop
    plist=read('cmake/MacOSXBundleInfo.plist.in')
    schemes=[s for entry in plistlib.loads(plist.encode())['CFBundleURLTypes'] for s in entry['CFBundleURLSchemes']]
    assert schemes.count('modrinth')==1 and {'curseforge','lunalauncher'} <= set(schemes)
    application=read('launcher/Application.cpp')
    ordered(application,'parser.positionalArguments()', 'm_urlsToImport.append(normalizeImportUrl(url))',
            'import.command = "import"', 'import.args.insert("url", url.toString())', 'sendMessage(import.serialize()',
            'm_mainWindow->processURLs(m_urlsToImport)', 'void Application::messageReceived',
            'm_mainWindow->processURLs({ normalizeImportUrl(url) })')
    main=read('launcher/ui/MainWindow.cpp')
    ordered(main,'void MainWindow::processURLs','url.scheme() == "modrinth"','getModpackIdFromUrl(url)',
            'packId.isEmpty()', 'Unsupported Modrinth link', 'extra_info.insert("pack_id", packId)',
            'addInstance(url.toString(), extra_info)', 'continue;', 'url.scheme() == "curseforge"')
    ordered(read('launcher/ui/dialogs/NewInstanceDialog.cpp'),'actualUrl.scheme() == "modrinth"',
            'getPage("modrinth")','m_searchTerm = "#" + extra_info.value("pack_id")','page->setSearchTerm(m_searchTerm)','selectPage(page->id())')
    page=read('launcher/ui/pages/modplatform/modrinth/ModrinthPage.cpp')
    ordered(page,'rowsInserted',"term.startsWith('#')",'term.size() > 1','rowCount({}) == 1','setCurrentIndex(index)','scrollTo(index)')
    model=read('launcher/ui/pages/modplatform/modrinth/ModrinthModel.cpp')
    ordered(model,'m_currentSearchTerm.startsWith("#")','searchRequestForOneSucceeded(pack)','api.getProjectInfo',
            'void ModpackListModel::refresh()', 'm_searchState = ResetRequested','pending->abort()')
    for name in ('searchRequestFinished','searchRequestFailed'):
        block=model.split('void ModpackListModel::'+name+'(')[1].split('\n}')[0]
        ordered(block,'m_jobPtr.reset()', 'm_searchState == ResetRequested', 'refresh();', 'return;')
    failure=model.split('void ModpackListModel::searchRequestFailed(')[1].split('\n}')[0]
    ordered(failure,'if (reason == "Aborted") return;', 'getFailedActions().value(0)')
    for path in ('tests/ModrinthUrl_test.cpp','launcher/modplatform/modrinth/ModrinthAPI.cpp','launcher/modplatform/ResourceAPI.cpp'):
        read(path)
    return dict(source_sha256=sources,compact_policy_examples_not_os=decisions,static_checks=['Compact register/update/portable gate','Compact uninstall directory and command guards',
        'NSIS registration and guarded cleanup','Linux desktop','macOS plist','Classic positional import and peer dispatch','invalid link branch',
        'dialog #project routing','single result selection guard','query replacement and terminal callbacks'],gaps=gaps)


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--strict',action='store_true',help='exit non-zero on known packaging gaps')
    args=parser.parse_args()
    if not __debug__:
        raise RuntimeError('Assertions must be enabled')
    result=audit()
    result.update(script=sha(Path(__file__)),qt_parser=qt_parser())
    assert all(sha(ROOT/name)==value for name,value in result['source_sha256'].items())
    (HERE/'p07-results.json').write_text(json.dumps(result,indent=2)+'\n',encoding='utf8')
    for gap in result['gaps']:
        print('GAP:',gap)
    if args.strict and result['gaps']:
        raise SystemExit(1)
