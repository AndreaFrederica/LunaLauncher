# 导入运行时验证 · 2026-12-13（UTC+8）

在 `prism12-review/PrismLauncher` 工作树（HEAD `cb2a6215d62027ba9146b7a8e1a5704df9359d3a`，已有未提交改动）直接运行现成 `install-release/lunalauncher-cli.exe`。运行前后 SHA-256 均为 `5E29B644F3FC9D05AB4F47777AA55E8784A5A8C064B9210031BD1F00D483A599`。未构建或链接；结果只证明这份二进制的行为，不证明它与当前源码一致。

## 隔离和复现（PowerShell，Python 3.14.7）

```powershell
& {
    $base = $env:TEMP
    foreach ($test in 'verify_import_progress_cancellation', 'verify_foreign_import') {
        $root = New-Item -ItemType Directory -Path (Join-Path $base ([guid]::NewGuid().ToString('N')))
        $env:TEMP = $env:TMP = $env:TMPDIR = $root.FullName
        $env:APPDATA = (mkdir "$root\roam").FullName
        $env:LOCALAPPDATA = (mkdir "$root\local").FullName
        python -E -B -u "tests/$test.py" --exe install-release/lunalauncher-cli.exe
        if ($LASTEXITCODE -ne 0) { throw "$test failed: $LASTEXITCODE" }
    }
}
```

在独立 PowerShell 进程中运行。每个脚本在自己的 `TemporaryDirectory` 中创建 ZIP、存储与 `data`，通过 `Sidecar` 传入 `--dir <临时目录>/data --mcp`，Qt 使用 `offscreen`。外部导入的 HTTP 夹具监听 `127.0.0.1` 随机端口。

## 初跑与修复

- `verify_import_progress_cancellation.py` 原样退出 0（13.60 s），两种格式均通过。
- `verify_foreign_import.py` 原第 107 行 `assert not result['ok'], result` 退出 1。`NoStore` 返回 `ok: true`，目标是 `data/vanilla-instances/.minecraft/versions/NoStore`。`launcher/Application.cpp:1392` 附近在启动时创建并注册 `luna-vanilla`，因此全新配置不再满足“没有原版存储”的前提。
- 仅在外部导入夹具中通过 `instance-store.remove` 移除临时配置里的 `luna-vanilla` 注册项，再用 `instance-store.list` 断言没有 `vanilla-compatible` 存储。未删除原有断言、替换失败预期或调整超时。单独复跑通过，再换新目录运行两项。

## 最终复跑

`verify_import_progress_cancellation.py`：退出 0，13.22 s。两种格式均在复制阶段发出取消请求，调用耗时各小于 2 秒，终态 `cancelled`；目标及受检查的存储暂存路径无残留，源 ZIP 大小和纳秒修改时间不变。独立 TEMP 顶层另有两个 `LunaLauncher-*` 目录（递归检查均为 0 个文件）和锁文件，不属于目标存储。

```text
PASS: prism copy-phase cancellation responded, temporary target removed, source unchanged
PASS: vanilla-compatible copy-phase cancellation responded, temporary target removed, source unchanged
```

`verify_foreign_import.py`：退出 0，1.92 s。覆盖无匹配存储、格式冲突、交互取消、两次独立选择原版存储、客户端保留与更新保护。原版客户端被篡改、MMC 客户端被篡改或丢失时，更新失败且本地 HTTP 夹具未收到 `/client.jar` 请求。

```text
PASS: format/store selection on each import; empty vanilla stores; cancellation; raw integrity protection
PASS: unrelated modified client preserved in MMC; tampered/missing client never downloads official replacement
```

未提供 `--mite` 或 `--gtnh`，未验证可选真实包分支，也未启动游戏。两份测试的 `git diff --check` 通过。
