# 从电脑控制 Luna Android 测试

需要 Node.js 22 或更高版本、PATH 中的 adb 和已授权调试的手机或模拟器。支持 USB 和已配对的无线 ADB。在仓库根目录运行。使用 Luna Neo 调试 APK，离线测试需要 offline-test 包和已经准备好资源的实例。

```powershell
adb devices -l
$device = 'emulator-5576' # 换成目标设备序列号
function Invoke-LunaAndroid { node scripts/android_remote.mjs $device @args }
Invoke-LunaAndroid open
Invoke-LunaAndroid status
Invoke-LunaAndroid renderer LunaTouch mobileglues-angle
Invoke-LunaAndroid launch LunaTouch offline
Invoke-LunaAndroid wait LunaTouch atlas 180
Invoke-LunaAndroid shot menu
```

每条命令输出一行 JSON。失败时退出码非零。截图和日志在 android/build/remote/设备/时间-进程号/ 下，返回值包含实际文件路径。游戏日志可能含个人信息，分享前请检查。

## 直接调用现有接口

启动 NeoUI 后可以直接访问 Android 后端公布的操作。目录由当前设备实时返回，包含 name、description、inputSchema 和 destructive 等字段。先查看参数和副作用，再调用。

```powershell
Invoke-LunaAndroid catalog instance.create
Invoke-LunaAndroid call instance.list '{"home":true}'
Invoke-LunaAndroid request launcher/execute '{"operation":"instance.list","parameters":{"home":true}}'
Invoke-LunaAndroid call instance.list '@params.json'
'{"home":true}' | node scripts/android_remote.mjs $device call instance.list -
```

catalog 可选按操作名前缀过滤。call 自动包装 launcher/execute，request 直接透传 launcher_request 的 method 和 parameters，也能传 launcher/catalog、launcher/respond。参数省略时发送空对象。JSON 场景可以直接传对象，保留嵌套数组、布尔和数值。

```json
[["catalog","instance."],["call","instance.list",{"home":true}],["request","launcher/execute",{"operation":"runtime.info","parameters":{}}]]
```

原始回复放在每行的 result 中。后端返回 ok=false 时保留错误并以非零状态停止。调用超时不会取消后端任务或自动重试，写操作重试前先检查实际状态。异步任务用返回的 taskId 查询。调用不会代替用户确认，也不会持续转发事件流。NeoUI 本地偏好、窗口和游戏输入使用独立通道。目录表示接口已注册，具体可用性取决于 Android 后端、账号和设备。输出可能含私人数据。

## 命令

| 命令 | 行为 |
| --- | --- |
| open / status | 打开启动器或读取状态，列出实例 ID、版本、运行状态、全局及实例渲染器 |
| renderer ID 名称 | 持久化实例选择，保留按键布局等其他设置。运行期间禁止修改 |
| launch ID [demo 或 offline] | 默认官方试玩。offline 自动读取开发包限制的测试名。返回启动请求 taskId、游戏进程 gamePid 和底层 launchId |
| task taskId | 查询启动请求，成功仅表示启动请求处理完成 |
| wait ID atlas / world / saved [秒] | 选择其中一个阶段，等待纹理图集、加入世界或存档保存日志。默认 150 秒。只用于标准实例目录和对应版本日志，阶段记录在本轮进程内可能重复 |
| wait-exit [秒] | 等待进程消失并核对启动器底层 LaunchTask 成功。单独调用时使用最近一次记录 |
| shot [英文标签] / logs ID | 截屏或保存最近 1500 行游戏输出 |
| tap X Y / swipe X1 Y1 X2 Y2 毫秒 | Android 屏幕绝对像素，包含状态栏和窗口偏移 |
| key ESCAPE / key F3 / key BACK | Android 按键。BACK 可调出游戏菜单 |
| button 69 150 | 使用已显示的按键叠加层，按住 GLFW E 键 150 毫秒后松开。鼠标左、右、中键为 -1、-2、-3 |
| pad 0 200 / stick 0 0.5 -0.5 500 | 虚拟手柄按键 0–16、摇杆 0–1，轴值 -1 到 1。到时自动松开或回中。需要游戏端支持 GLFW 手柄 |
| sleep 毫秒 / run 文件 | 等待或顺序执行 JSON 命令数组。遇错停止，尝试留存截图和本次游戏日志，不强杀游戏 |

渲染器名称可用 inherit、gl4es、krypton、mobileglues、mobileglues-angle、angle、vgpu、zink。输入发送成功不代表游戏响应，图集加载完成也无法排除黑屏。用截图核对画面。

## 批量回归

先用一个无输入的场景核对手机分辨率和前台应用。将下列内容另存为 smoke.json，执行 `Invoke-LunaAndroid run smoke.json`。

```json
[["open"], ["status"], ["shot", "launcher"]]
```

[完整示例](neo/remote-luna36.json) 适用于 Luna36 横屏 1440 × 720、密度 320、1.16.5 英文菜单和 LunaTouch 离线实例。它会修改渲染器、打开第一个存档、操作背包、保存退出，最后将实例设回 mobileglues-angle。只用于测试存档。换设备前按截图调整坐标、实例 ID 和最后的渲染器。中途失败会保留现场和当时的渲染器设置。

```powershell
Invoke-LunaAndroid run android/neo/remote-luna36.json
```

控制端通过目标设备的 ADB 访问 Luna 调试 WebView，单次调用结束后移除本次端口转发。手机无需开启额外服务。前台检查只能确认当前窗口属于 Luna，无法判断坐标是否对应预期按钮。仅运行可信场景。
