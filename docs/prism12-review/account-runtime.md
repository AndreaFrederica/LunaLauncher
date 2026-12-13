# Prism 12 账号与皮肤库运行验证

2026-12-13（上海时间） · Windows · Python 3.14.7 · **2/2 通过，7 组 PASS**

使用 `prism12-review/PrismLauncher` 工作树现有的 `install-release/lunalauncher-cli.exe`，SHA-256：`5E29B644F3FC9D05AB4F47777AA55E8784A5A8C064B9210031BD1F00D483A599`。未编译或链接，未调整测试夹具或断言。

## 复现（工作树根目录，PowerShell）

```powershell
$env:PYTHONUTF8='1'
$env:PYTHONOPTIMIZE='0'
python -B -u tests/verify_local_account_refresh.py --exe install-release/lunalauncher-cli.exe
python -B -u tests/verify_skin_library.py --exe install-release/lunalauncher-cli.exe
```

两个脚本分别创建 `luna-local-auth-*` 和 `luna-skin-library-*` 临时目录，通过 `--dir <临时目录> --mcp` 启动离屏 sidecar。仅同一脚本内的重启复用其目录，结束后自动清理。使用本地测试用户、回环 HTTP 服务和合成 MSA 数据，未使用真实账号。

## 账号刷新（退出码 0）

- 托管本地登录后立即刷新成功，档案名称匹配。
- 删除旧账号端点并写入失效端口后，同步和异步刷新均成功；保存的配置保留 `managedLocal=true`，刷新端点恢复为 `/authserver/refresh`。
- 替换为失效令牌后，启动流程依次请求用户名和密码。空实例按预期未启动，仍只有一个托管账号，后续刷新成功。
- 回环服务返回 404、405、401、403 时，登录错误均保留对应 HTTP 状态，未误报为解析错误。

## 皮肤库（退出码 0）

- 5 次导入覆盖 64×64、64×32、中文、空格、大写扩展名及重名。副本路径互异、内容一致，索引与列表立即可见。
- 9 个无效输入均被拒绝，且每次拒绝后列表不变，包括损坏、伪装、尺寸错误、目录、缺失文件和非法名称。
- 重启后列表路径集合与导入结果一致，所有模型均为 `CLASSIC`。

验证范围限于上述安装产物的本地接口，不覆盖真实在线登录、皮肤上传或游戏进世界。
