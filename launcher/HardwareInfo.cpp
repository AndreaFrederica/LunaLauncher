// SPDX-License-Identifier: GPL-3.0-only
/*
 *  Prism Launcher - Minecraft Launcher
 *  Copyright (C) 2026 Octol1ttle <l1ttleofficial@outlook.com>
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, version 3.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

#include "HardwareInfo.h"

#include <QDebug>
#include <QScopeGuard>
#include <QProcess>
#include <QProcessEnvironment>
#include <array>
#include <string>

#if defined(Q_OS_LINUX) || defined(Q_OS_MACOS) || defined(Q_OS_FREEBSD) || defined(Q_OS_OPENBSD)
namespace {
QString hardwareOutput(const QString& program, const QStringList& args)
{
    QProcess process;
    auto env = QProcessEnvironment::systemEnvironment();
    env.insert("LC_ALL", "C");
    process.setProcessEnvironment(env);
    process.start(program, args);
    if (!process.waitForFinished(5000) || process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
        qWarning() << "Hardware probe failed:" << program << process.errorString();
        if (process.state() != QProcess::NotRunning)
            process.kill();
        return {};
    }
    return QString::fromUtf8(process.readAllStandardOutput());
}
}  // namespace
#endif

#ifdef Q_OS_WIN
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <QSettings>

#include "windows.h"
#include <cfgmgr32.h>
#include <dxgi1_6.h>
#include <vector>

QStringList HardwareInfo::gpuInfo()
{
    // Load the system DXGI library without adding a link dependency or changing GPU preferences.
    const auto library = LoadLibraryExW(L"dxgi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!library)
        return { "GPU discovery failed: DXGI unavailable" };
    const auto unload = qScopeGuard([library] { FreeLibrary(library); });
    const auto create = reinterpret_cast<decltype(&CreateDXGIFactory1)>(GetProcAddress(library, "CreateDXGIFactory1"));
    IDXGIFactory6* factory = nullptr;
    if (!create || FAILED(create(IID_PPV_ARGS(&factory))))
        return { "GPU discovery failed: could not create DXGI factory" };
    const auto release = qScopeGuard([factory] { factory->Release(); });
    QStringList out;
    for (UINT i = 0; ; ++i) {
        IDXGIAdapter* adapter = nullptr;
        const auto result = factory->EnumAdapterByGpuPreference(i, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&adapter));
        if (result == DXGI_ERROR_NOT_FOUND)
            break;
        if (FAILED(result)) {
            qWarning() << "Could not enumerate DXGI adapters:" << Qt::hex << result;
            break;
        }
        DXGI_ADAPTER_DESC desc{};
        if (SUCCEEDED(adapter->GetDesc(&desc)))
            out << "GPU: " + QString::fromWCharArray(desc.Description);
        adapter->Release();
    }
    return out;
}

HardwareInfo::GpuLaunchPreference HardwareInfo::gpuLaunchPreference()
{
    // Present display-class devices include render-only adapters on hybrid laptops.
    constexpr auto displayClass = L"{4d36e968-e325-11ce-bfc1-08002be10318}";
    constexpr ULONG flags = CM_GETIDLIST_FILTER_CLASS | CM_GETIDLIST_FILTER_PRESENT;
    ULONG length = 0;
    if (CM_Get_Device_ID_List_SizeW(&length, displayClass, flags) != CR_SUCCESS || length == 0)
        return GpuLaunchPreference::Default;
    std::vector<wchar_t> devices(length);
    if (CM_Get_Device_ID_ListW(displayClass, devices.data(), length, flags) != CR_SUCCESS)
        return GpuLaunchPreference::Default;

    int adapters = 0;
    bool hasNvidia = false;
    bool hasAmdOrIntel = false;
    for (auto id = devices.data(); *id; id += wcslen(id) + 1) {
        const auto device = QString::fromWCharArray(id);
        if (!device.startsWith(QStringLiteral("PCI\\VEN_"), Qt::CaseInsensitive))
            continue;
        DEVINST node;
        ULONG status, problem;
        if (CM_Locate_DevNodeW(&node, id, CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS ||
            CM_Get_DevNode_Status(&status, &problem, node, 0) != CR_SUCCESS || !(status & DN_STARTED))
            continue;
        ++adapters;
        hasNvidia |= device.startsWith(QStringLiteral("PCI\\VEN_10DE&"), Qt::CaseInsensitive);
        hasAmdOrIntel |= device.startsWith(QStringLiteral("PCI\\VEN_1002&"), Qt::CaseInsensitive) ||
                         device.startsWith(QStringLiteral("PCI\\VEN_8086&"), Qt::CaseInsensitive);
    }
    if (adapters < 2)
        return GpuLaunchPreference::Default;
    if (hasNvidia)
        return GpuLaunchPreference::NvidiaOptimus;
    return hasAmdOrIntel ? GpuLaunchPreference::WindowsGraphicsSettings : GpuLaunchPreference::Default;
}

QString HardwareInfo::cpuInfo()
{
    const QSettings registry(R"(HKEY_LOCAL_MACHINE\HARDWARE\DESCRIPTION\System\CentralProcessor\0)", QSettings::NativeFormat);
    return registry.value("ProcessorNameString").toString();
}

uint64_t HardwareInfo::totalRamMiB()
{
    MEMORYSTATUSEX status;
    status.dwLength = sizeof status;

    if (GlobalMemoryStatusEx(&status) == TRUE) {
        // transforming bytes -> mib
        return status.ullTotalPhys / 1024 / 1024;
    }

    qWarning() << "Could not get total RAM: GlobalMemoryStatusEx";
    return 0;
}

uint64_t HardwareInfo::availableRamMiB()
{
    MEMORYSTATUSEX status;
    status.dwLength = sizeof status;

    if (GlobalMemoryStatusEx(&status) == TRUE) {
        // transforming bytes -> mib
        return status.ullAvailPhys / 1024 / 1024;
    }

    qWarning() << "Could not get available RAM: GlobalMemoryStatusEx";
    return 0;
}

#elif defined(Q_OS_MACOS)
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include "mach/mach.h"
#include "sys/sysctl.h"

QString HardwareInfo::cpuInfo()
{
    std::array<char, 512> buffer;
    size_t bufferSize = buffer.size();
    if (sysctlbyname("machdep.cpu.brand_string", &buffer, &bufferSize, nullptr, 0) == 0) {
        return QString(buffer.data());
    }

    qWarning() << "Could not get CPU model: sysctlbyname";
    return "";
}

uint64_t HardwareInfo::totalRamMiB()
{
    uint64_t memsize;
    size_t memsizeSize = sizeof memsize;
    if (sysctlbyname("hw.memsize", &memsize, &memsizeSize, nullptr, 0) == 0) {
        // transforming bytes -> mib
        return memsize / 1024 / 1024;
    }

    qWarning() << "Could not get total RAM: sysctlbyname";
    return 0;
}

uint64_t HardwareInfo::availableRamMiB()
{
    mach_port_t host_port = mach_host_self();
    mach_msg_type_number_t count = HOST_VM_INFO64_COUNT;

    vm_statistics64_data_t vm_stats;

    const auto releaseHost = qScopeGuard([host_port] { mach_port_deallocate(mach_task_self(), host_port); });
    if (host_statistics64(host_port, HOST_VM_INFO64, reinterpret_cast<host_info64_t>(&vm_stats), &count) == KERN_SUCCESS) {
        // transforming bytes -> mib
        return (uint64_t(vm_stats.free_count) + vm_stats.inactive_count) * vm_page_size / 1024 / 1024;
    }

    qWarning() << "Could not get available RAM: host_statistics64";
    return 0;
}

MacOSHardwareInfo::MemoryPressureLevel MacOSHardwareInfo::memoryPressureLevel()
{
    uint32_t level = 0;
    size_t levelSize = sizeof level;
    if (sysctlbyname("kern.memorystatus_vm_pressure_level", &level, &levelSize, nullptr, 0) == 0 &&
        (level == 1 || level == 2 || level == 4)) {
        return static_cast<MemoryPressureLevel>(level);
    }

    qWarning() << "Could not get memory pressure level: sysctlbyname";
    return MemoryPressureLevel::Normal;
}

QString MacOSHardwareInfo::memoryPressureLevelName()
{
    // The names are internal, users refer to levels by their graph colors in Activity Monitor
    switch (memoryPressureLevel()) {
        case MemoryPressureLevel::Normal:
            return "Green";
        case MemoryPressureLevel::Warning:
            return "Yellow";
        case MemoryPressureLevel::Critical:
            return "Red";
        default:
            Q_ASSERT(false);
            return "";
    }
}

QStringList HardwareInfo::gpuInfo()
{
    const auto displays = hardwareOutput("/usr/sbin/system_profiler", { "SPDisplaysDataType", "-json" });
    QStringList out;
    const auto devices = QJsonDocument::fromJson(displays.toUtf8()).object().value("SPDisplaysDataType").toArray();
    for (const auto& device : devices) {
        const auto info = device.toObject();
        auto name = info.value("sppci_model").toString();
        if (name.isEmpty())
            name = info.value("_name").toString();
        if (!name.isEmpty())
            out << "GPU: " + name;
    }
    if (out.isEmpty())
        out << "GPU discovery failed: could not read from system_profiler";
    return out;
}

#elif defined(Q_OS_LINUX)
#include <fstream>

namespace {
QString afterColon(QString& str)
{
    return str.remove(0, str.indexOf(':') + 2).trimmed();
}
}  // namespace

QString HardwareInfo::cpuInfo()
{
    std::ifstream cpuin("/proc/cpuinfo");
    for (std::string line; std::getline(cpuin, line);) {
        // model name      : AMD Ryzen 7 5800X 8-Core Processor
        if (QString str = QString::fromStdString(line); str.startsWith("model name")) {
            return afterColon(str);
        }
    }

    qWarning() << "Could not get CPU model: /proc/cpuinfo";
    return "unknown";
}

uint64_t readMemInfo(QString searchTarget)
{
    std::ifstream memin("/proc/meminfo");
    for (std::string line; std::getline(memin, line);) {
        // MemTotal:       16287480 kB
        if (QString str = QString::fromStdString(line); str.startsWith(searchTarget)) {
            bool ok = false;
            const uint total = str.simplified().section(' ', 1, 1).toUInt(&ok);
            if (!ok) {
                qWarning() << "Could not read /proc/meminfo: failed to parse string:" << str;
                return 0;
            }

            // transforming kib -> mib
            return total / 1024;
        }
    }

    qWarning() << "Could not read /proc/meminfo: search target not found:" << searchTarget;
    return 0;
}

uint64_t HardwareInfo::totalRamMiB()
{
    return readMemInfo("MemTotal");
}

uint64_t HardwareInfo::availableRamMiB()
{
    return readMemInfo("MemAvailable");
}

QStringList HardwareInfo::gpuInfo()
{
    const auto pci = hardwareOutput("lspci", { "-k" });
    if (pci.isEmpty())
        return { "GPU discovery failed: could not read from lspci" };
    QStringList out;
    QString gpu, driver, modules;
    // Keep the controller name if the device has no Subsystem line.
    for (const auto& line : (pci + '\n').split('\n')) {
        if (!line.startsWith('\t')) {
            if (!gpu.isEmpty())
                out << QString("GPU: %1 (driver in use: %2; drivers available: %3)").arg(gpu, driver, modules);
            gpu.clear();
            driver = modules = QStringLiteral("NONE");
            if (line.contains("VGA compatible controller:") || line.contains("3D controller:") || line.contains("Display controller:"))
                gpu = line.section(": ", 1).trimmed();
        } else if (!gpu.isEmpty()) {
            if (line.contains("Kernel driver in use:"))
                driver = line.section(": ", 1).trimmed();
            if (line.contains("Kernel modules:"))
                modules = line.section(": ", 1).trimmed();
        }
    }
    return out;
}

#else

QString HardwareInfo::cpuInfo()
{
    return "unknown";
}

#if defined(Q_OS_FREEBSD) || defined(Q_OS_OPENBSD)
uint64_t HardwareInfo::totalRamMiB()
{
    return hardwareOutput("sysctl", { "-n", "hw.physmem" }).trimmed().toULongLong() / 1024 / 1024;
}

#else
uint64_t HardwareInfo::totalRamMiB()
{
    return 0;
}
#endif

uint64_t HardwareInfo::availableRamMiB()
{
    return 0;
}

QStringList HardwareInfo::gpuInfo()
{
    return { "GPU discovery failed: not implemented for this OS" };
}
#endif
