# N01 — Windows Aria2 实测（2026-12-13）

在 `prism12-review/PrismLauncher` 执行：

```powershell
python -B -X utf8 docs/prism12-review/aria2.py <aria2c.exe的绝对路径> new old
```

需要 Windows x64、PATH 中无其他 aria2c、与 Aria2Manager.cpp 固定 SHA-256 一致的 aria2c 1.37.0。`aria2-new.json` 和 `aria2-old.json` 分别记录本树和 `../../luna11-base/PrismLauncher` 下 `install-release` 的 CLI SHA-256、工具哈希、复制前后安装进程检查时间、逐例结果。先确认针对 install-release 的安装已退出（WebUI 是独立目录），再复制；CLI 在原目录复制前后和副本哈希一致。每例独立临时数据目录及 CLI，工具只放进副本的 tools/aria2。脚本遇到不符合预期的结果返回非零，不能把退出 1 当作全通过。

## 判定方法

- `instance.update` 使用本地 OneSix 合成 native 库，`DownloadBackend=1`、`Aria2Enabled=true`、自动安装关闭，除 missingOn 外关闭 Qt 回退。逐项回读设置，关闭后台下载。回环 HTTP 服务检查仅通过 aria2c 参数传入的 `X-N01:aria2`，`hits` 按到达顺序记录库请求，不计资源索引。`queueAfter` 是任务返回后的 `aria2.downloads` 快照，不表示事件先后；超时未查队列。
- `valid` 第二次更新必须成功且不再请求这个库。`bad` 篡改等长文件一个字节，要求校验失败且最终无文件。`checksumSwitch`、`httpSwitch` 用 overlay 将原始 URL 替换为两个地址，要求按序请求且结果逐字节正确。`observedSizes` 是每隔约 1 ms 采样的目标文件长度集合，空集合不能排除更短暂的落盘。
- `cancel` 发送 4096 字节后暂停，收到按请求 ID 的取消通知后等任务返回才释放响应体。`during` 为暂停时目录内文件后缀，`leftovers` 为进程关闭后目标目录内除最终文件外的后缀。`missingOff/On` 仅删除临时副本的 aria2c，分别禁止/允许回退。

## 库大小校验

`short` 元数据要求 131192 字节，实际 131160 字节且 SHA-1 与短文件相符。旧版和修复前的移植版均接受该文件，见 `aria2-old.json` 和 `aria2-before.json`。`Library.cpp` 现将普通库和原生分类库的正数大小同时用于缓存检查和 Request 校验。`aria2-new.json` 记录了三次尝试后的长度不匹配错误，没有保留最终文件。`verify_library_download_patches.py` 也在 Qt 和 PCL 后端分别覆盖等长错摘要、正确摘要但长度不足两种情况。

未覆盖：RPC 丢包、进程崩溃/重启、GID 重映射、完成与取消同刻、超时回退、缓存跨进程持久化、真实游戏启动。此处只评估 N01 的 Aria2 部分。

## 对照结果（每版 8 例）

|用例|旧版 4/8|新版 8/8|
|---|---|---|
|valid|成功，二次更新不请求库|同旧版|
|bad|3 次请求，摘要失败，最终无文件|3 次请求，aria2 输出校验失败，最终无文件|
|short|未拒绝长度冲突|拒绝长度冲突，最终无文件|
|checksumSwitch、httpSwitch|两个用例都已请求备用地址，35 秒内未收到更新响应；取消收尾后文件正确|两个用例均成功返回，文件正确|
|cancel|CLI 返回 Aborted，放行响应后队列快照为 complete，无最终文件；不符合 removed 预期|Aborted，队列 removed，无目标或残留|
|missingOff、missingOn|关：未找到工具，库请求为零；开：无 Aria2 标记，下载正确|同旧版|

旧版两次换源超时均在另一次试跑重现；35 秒是脚本等待上限，不代表永不返回。取消只取一次任务结束后的队列快照，不能据此确定内部事件顺序或稳定复现概率。`ok` 为操作成败（超时见 timeout），`pass` 为是否符合用例预期；Aria2 的 complete 仅表示传输结束，不等同于启动器校验成功。
