# 从电脑控制 Luna Android 测试

需要 Node.js 22 或更高版本、PATH 中的 adb 和已授权调试的手机或模拟器。支持 USB 和已配对的无线 ADB。在仓库根目录运行。使用 Luna Neo 调试 APK，离线测试需要 offline-test 包和已经准备好资源的实例。

## 先在手机端授权

默认关闭。手动打开 Luna，在设置 → 启动 → Android 全局游戏设置点「远程测试 · 管理本次授权」，阅读原生对话框后点「允许 30 分钟」。开启后再启动游戏，已在运行的实例需要正常保存退出并重新启动。没有远程开启命令。设置页可以撤销，游戏中也能按 Android 返回键选择「停止远程测试」。撤销会断开串流，不会回滚已经开始的任务。会话随启动器 Activity 销毁而结束。

手机端只对本机 ADB 调试通道开放控制端点，不监听局域网 TCP。授权期间，已连接的调试电脑都可能操作 Luna。仅连接可信电脑。Luna 的开关不撤销系统 ADB 配对、调试 APK 的 run-as 权限或 WebView 自身的调试能力。测试结束后可在 Android 开发者选项里关闭调试或撤销 ADB 授权。

## Windows 客户端 Luna Link

解压 LunaLink-win-x64.zip，运行 LunaLink.exe。电脑需要安装 Android Platform Tools，adb.exe 位于 PATH 或 ANDROID_HOME / ANDROID_SDK_ROOT 对应的 platform-tools 目录。选择已配对的设备，按上面的步骤在手机授权，再点「连接」。电脑断开只关闭本机连接，手机授权需在手机上关闭。

- 连接后另开桌面尺寸的 NeoUI，界面在电脑运行，启动器操作由手机执行。请使用与客户端对应的 APK。仅桥接启动器 RPC、首选项及相关事件。手机本地媒体、系统选择器、外部链接及桌面专属功能不保证可用。
- 在 NeoUI 启动游戏会另开 Luna Play。关闭播放窗口不结束游戏，可从连接窗口重新打开。请保持手机游戏在前台。传输 48 kHz 双声道游戏混音的 JPEG 视频，目标 12 FPS。点击菜单，游戏内点击捕获鼠标，F8 释放。支持常用 GLFW 键、组合键、视角与鼠标按键，持续按键采用短按续发。一次对应一个 Android 游戏进程。
- 文件窗口按实例浏览，点击文件编辑 UTF-8 文本。支持新建、改名、删除、上传下载。上传和下载均选择新文件名，不覆盖。停止游戏后再修改文件。连接只适用于可信电脑和设备，调试 APK 的 ADB 权限独立于 Luna 的开关。
- 源码构建在仓库根目录运行 `pixi run --locked webui-assets`，然后运行 `pixi run --locked python android/pc/package.py <electron-v40.4.1-win32-x64.zip>`。也可在 Windows x64 的 android/pc 运行 npm install，再省略 zip 参数。产物位于 android/build。运行 `node --test android/pc/test/*.test.mjs` 测试传输协议。

### 实例文件 API

路径从实例根起算，实例填文件夹 ID。下面的命令以 PowerShell 7 为例。使用 `catalog instance.file.` 查询当前手机支持的参数。文件操作边界限于实例目录，不能浏览整部手机。

```powershell
$cli = @('scripts/android_remote.mjs','emulator-5576')
node @cli call instance.file.list '{"instance":"LunaTouch","path":"."}'
node @cli call instance.file.mkdir '{"instance":"LunaTouch","path":"notes"}'
node @cli call instance.file.write '{"instance":"LunaTouch","path":"notes/a.txt","content":"初稿"}'
node @cli call instance.file.stat '{"instance":"LunaTouch","path":"notes/a.txt"}'
node @cli call instance.file.read '{"instance":"LunaTouch","path":"notes/a.txt"}'
node @cli call instance.file.write '{"instance":"LunaTouch","path":"notes/a.txt","revision":"替换为上次读取的revision","content":"修订"}'
node @cli call instance.file.rename '{"instance":"LunaTouch","path":"notes/a.txt","destination":"notes/b.txt"}'
node @cli call instance.file.remove '{"instance":"LunaTouch","path":"notes/b.txt","confirm":true}'
node @cli upload LunaTouch .\pack.zip notes/pack.zip
node @cli download LunaTouch notes/pack.zip .\received.zip
```

read / write 支持 utf8 或 base64，单文件上限 4 MiB。修改必须带 revision，删除目录仅限空目录。大文件使用 upload / download，走同一授权网关，分块传输并核对 SHA-256。仅支持应用默认 instances 下实际存在的实例文件夹，上传前先创建父目录。传输中断后请刷新确认最终结果。


## AI 直接操作实例

先执行 `Invoke-LunaAndroid status` 获取实例 ID。用长驻进程 `node scripts/android_remote.mjs emulator-5576 agent LunaTouch`，每次向标准输入写一行 JSON。首行返回 ready、实例 UUID、游戏 PID、游戏画面尺寸、鼠标是否被游戏抓取和焦点状态。后续按顺序返回 seq 和 result 或 error。绑定的 PID 失效后需要重新连接。当前 Android 游戏宿主一次运行一个游戏进程。

```jsonl
{"op":"state"}
{"op":"frame"}
{"op":"click","args":[0.5,0.495],"observe":true,"delay":800}
{"op":"look","args":[40,-15],"observe":true}
{"op":"keys","args":["87,32",350],"observe":true}
{"op":"keys","args":[69,120],"observe":true,"delay":400}
{"op":"stick","args":[0,0.6,-0.3,300]}
{"op":"pad","args":[0,150]}
```

这些是独立动作示例。先读画面选择下一步。click 用游戏内容区域内的归一化坐标，左上角为 (0,0)，右下角为 (1,1)。grabbed 为 false 时可点击菜单，为 true 时用 look 发送相对像素位移。keys 接收逗号分隔的 GLFW 键码，例中 87 和 32 同时按下，350 毫秒后松开。按键最长保持 10 秒。observe 会在动作后等待 delay 毫秒再抓图，默认 200。截图提供电脑本地文件路径，AI 客户端需要读取文件。游戏未出首帧、失去焦点或窗口切换期间采集可能失败。

也可单条调用，每个流单独运行一个进程。

```powershell
Invoke-LunaAndroid state LunaTouch
Invoke-LunaAndroid frame LunaTouch menu
Invoke-LunaAndroid shot screen
Invoke-LunaAndroid keys LunaTouch '87,32' 350
Invoke-LunaAndroid stdout LunaTouch
Invoke-LunaAndroid stderr LunaTouch
Invoke-LunaAndroid stdin LunaTouch "hello`n"
```

启动器文件视图只读共享目录，选择实例后可以编辑实例文件。frame 和视频直接读取游戏 Surface，宽度最多 960 像素，JPEG，不含按键层。shot 为前台设备整屏 PNG，含叠加层和系统信息。视频是 MJPEG，音频是 48 kHz 双声道 PCM，默认请求 8 fps，可指定 1–15。实际帧率取决于设备。失去焦点或关闭授权后需要重新连接。以下示例使用支持二进制管道的 PowerShell 7.4+，电脑需安装 ffplay。

```powershell
node scripts/android_remote.mjs emulator-5576 video LunaTouch 8 | ffplay -f mjpeg -framerate 8 -i -
```

stdout 和 stderr 返回原始字节，包括同一进程内的原生库输出。每路先回放最近 32 个数据块，慢客户端队列满时断开。stdin 按 UTF-8 写入真实进程标准输入，每次 1–4096 字节，不自动换行。原版客户端不会将标准输入自动转换成游戏指令。需要 JVM 端主动读取 System.in。聊天、移动和菜单操作请使用输入接口。以上通道没有读取游戏内部世界对象或实体列表的能力。

## 电脑端使用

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

普通命令每条输出一行 JSON，原始串流除外。失败时退出码非零。截图和日志在 android/build/remote/设备/时间-进程号/ 下，返回值包含实际文件路径。游戏日志可能含个人信息，分享前请检查。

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
| button 69 150 | 通过游戏原生输入桥按住 GLFW E 键 150 毫秒后松开。鼠标左、右、中键为 -1、-2、-3 |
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

控制端通过目标设备的 ADB 访问 Luna 调试 WebView，单次调用结束后移除本次端口转发。前台检查只能确认当前窗口属于 Luna，无法判断坐标是否对应预期按钮。仅运行可信场景。
