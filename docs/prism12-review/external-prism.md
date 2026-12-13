# Prism 12 外部实例目录：挂载与回归清单

## 使用边界

选择 Prism 格式，Classic、NeoUI 与 `instance-store.add` 共用以下规则：

- 选择 Prism 数据根目录时，从 `prismlauncher.cfg`（兼容 `multimc.cfg`、`polymc.cfg`）读取 `InstanceDir`，默认 `instances`。相对路径以外部数据根为基准，目标须已存在。没有配置时，仅当 `instances/` 内有实例或分组证据才自动进入。
- 直接选 `instances/` 时，默认关联其父目录。直接选任意其他实例目录时，可另选 Prism 数据目录（API 的 `dataRoot`）；不关联就不搜索无关父目录的图标和缓存。显式关联时 `path` 必须是实例目录，而不是再次填写数据根。
- `instance-store.list` 返回 `dataRoot`、`configPath`、`instancesRoot`、`iconsRoot`、`javaRoot`、`librariesRoot`、`assetsRoot`、`metadataRoot`。只持久化目录关联，重启重新解析资源路径，不因外部 `InstanceDir` 改变而转移挂载。`instance-store.update` 同一路径省略 `dataRoot` 保留关联；换目录时不继承旧关联。
- `LauncherDataContext` 只使用目录提示，不自动挂载 `AdditionalInstanceDirs`，不运行外部 Java、不加载外部 metadata、不导入账户或全局命令。`settings.import-prism` 和显式数据迁移仍是独立操作。

不会递归扫描磁盘。外部目录不是导入副本，可写时会直接修改原实例；首次验证建议选只读，启动前备份再启用可写。不要让原版 Prism 与 Luna 同时写入同一个实例。Luna 会话锁不协调两个独立的启动器进程。

## 实现

- [x] 沿用 `InstanceStoreRegistry`、`InstanceList`、`MinecraftInstance` 和 `PackProfile`，不另建 Prism 实例类型。已有合法唯一 UUID 复用；缺少 UUID 的只读实例不补写，使用本地 ID。
- [x] 每个根分别解析和更新 `instgroups.json`。磁盘成员使用该根下的文件夹名，不用 Luna 别名或 UUID。保留未变动分组的图标、未知字段、暂时不可见成员；无效或外部已更改的文件不盲目覆盖。Classic 视图仍按分组名聚合。
- [x] 外部实例图标按实际目录查找，单项与批量 API、Classic 列表和启动图标复用同一解析器。不会导入外部账号或自动应用外部全局 JVM 参数。
- [x] 监听根目录、分组和 `instance.cfg`，合并短时重复通知，普通设置变更按字段通知。替换 UUID/实例类型不是普通设置更新，需要重新挂载。组件和资源沿用原有订阅。
- [x] 可在首次添加时选只读。只读 Prism Store 拒绝修改和启动，允许查看及复制到可写目标。API 返回 `instance_read_only`。这是启动器操作保护，不是系统级沙箱。
- [x] 标准及自定义实例目录关联的 libraries、assets 索引和对象按当前实例所属的 Store 查找，验证 SHA-1 和已知大小，写入 Luna 私有副本。缺失、校验失败或无法确认安全路径时保留现有下载逻辑。不保证第一次离线启动。

## 验收

- [x] `InstanceStore_test`：相对与绝对路径、挂载固定、只读去重、缓存副本独立性、错误哈希和路径拒绝。
- [x] `external_instance_store_smoke.py`：同名目录、分组重启、只读源文件字节比对、外部设置与分组刷新、跨目录移动及复制。须使用新建的临时安装副本，便携迁移测试会在该副本中写入 UserData。
- [x] `modpack_icon_regression.py`：自定义 InstanceDir/IconsDir 重启及源目录字节检查、多根同名图标、损坏回退、批量与单项一致、整合包封面、取消与重启。
- [x] `api_migration_smoke.py` 和 `shared_instance_smoke.py`：目录名立即复用、旧 UUID 拒绝、Classic 与 Sidecar 两种启动顺序。
- [ ] 真实 Prism 12 生成的整合包副本：启动到主菜单、进入世界、退出后用原版 Prism 重新打开；分平台检查更新、脚本、Java 路径与自定义组件。
- [ ] 独立审阅外部 metadata 来源可信度、首次离线启动及跨启动器可选占用提示；不得自动信任外部下载地址或读取账号令牌。
