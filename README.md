# SYNC 3.4 CarPlay Cluster Directions — 2017 Lincoln MKZ China (`434E`) Edition

本项目基于 [**EliAnt** 的 `eliant-code/sync3-carplay-cluster` (`v1.1.5`)](https://github.com/eliant-code/sync3-carplay-cluster) 进行定制改造，旨在**保持中国大陆区域代码 `7D0-02-01` = `434E` 不变**的前提下，为已越狱（FMods）的 **2017 款中国大陆版林肯 MKZ（CGEA 1.3，10.1 寸原厂全液晶仪表，带原厂导航 APIM）** 实现 CarPlay 下的**高德地图、百度地图与苹果地图**仪表导航投射。

> **状态与项目进度**
> - [x] **Phase 1 — 离线固件解包**：[`tools/extract_sync3_apps.py`](tools/extract_sync3_apps.py)（纯 Python QNX6 提取器，已验证 `NU5T-14G381-AE` / `SYNC 3.4.26057`）。
> - [x] **Phase 2 — 离线 ARM32 反汇编逆向**：见 [`docs/RE_FINDINGS_CN_26057.md`](docs/RE_FINDINGS_CN_26057.md)。
> - [x] **Phase 3 — 桥接程序定制与交叉编译**：`direct-gal (0x4007)` + `native (0x5002)` 双无门控通道、`0x4005` 三态仲裁、UTF-8 码点安全截断（`<= 254` 字节）与 `252` 字节 `[gdisplay]`、**高德地图 + 百度地图 + 苹果地图自动识别环岛适配**、`logmask` 动态 ELF 校验。
> - [x] **Phase 4a — 纯内存实车测试棒**：[`mod/mkz-ram-test/`](mod/mkz-ram-test/)（零 `/fs/mp` 写入、内置 `trap` 异常还原与 `/tmp` 定期落盘同步，熄火重启即 100% 恢复原厂，支持 `--dump-pps` 实车日志录制）。
> - [x] **Phase 4b — 正式可逆 FMods 安装/卸载补丁**：[`mod/install/`](mod/install/) 与 [`mod/uninstall/`](mod/uninstall/) 已同步更新为中国大陆双通道版，支持通过 `/fs/rwdata/fmods/mods/carplay_cluster/config.cfg` 免重装切换通道与参数（建议先在实车跑完纯内存测试棒确认最优参数后再刷入正式包）。

---

## 为什么原版 `cpnav` 在大陆版（`434E`）车机上失效？

通过离线反汇编 `SYNC 3.4.26057` 核心二进制（详见 [`docs/RE_FINDINGS_CN_26057.md`](docs/RE_FINDINGS_CN_26057.md)）确认：

1. **`MM_GalService` 启动即退出**：检测到 APIM 国家码为 `434E` 时打印 `"China contry code detected! Exiting MM_GalService"` 并退出，导致原版依赖的 `"GAL Application"` 消息队列不存在。
2. **双无门控直连通道可用（无需改 `434E`）**：
   - **`--transport direct-gal`（默认首选）**：以 `"ProjectionManager"` 会话直接向 `"VS_CLUSTER_PROXY"` 发送 `0x4007`（280 字节）承载转向图标（支持 `< 400m` 自动切入 `unit_property = 4` 近景放大视图）、中文路名与激活状态，并由 `0x5002` 发送 `0x500F` 剩余时间/距离与结束清场。
   - **`--transport native`（对照通道）**：100% 通过原厂导航 `0x5002`（6792 字节，精确发送 32 字节 `NavClusterSymbolInfo` 并在瞬时错误时毫秒级重试不误熔断）发送所有子命令。
   - 以上两条通道在 `VS_ClusterProxyServer` 内**均无 `434E` 或 Android Auto 开关门控**。
3. **中文路名 UTF-8 截断与长度上限修复**：
   - `VS_ClusterProxyServer::Convert_UTF8_to_UTF16`（`0x119460`）最多扫描 `254` 字节 UTF-8，且遇到半截多字节字符会提前中止。
   - 定制版 `cpnav` 内部键值缓存扩容至 `256` 字节，在 PPS 入库与发送出口双重执行 `utf8_clean_copy`（严格按完整 RFC-3629 UTF-8 码点边界截断在 `<= 254` 字节并过滤非法代理项）；同时将 `[gdisplay]` 字符串上限放宽至 `252` 字节（支持最多 84 个汉字，经反汇编确认 `iap2_init_gdisplay` 为 `uint16_t` 安全存储）。
4. **高德地图 / 百度地图 / 苹果地图同场自动兼容**：
   - 中国大陆默认右行（`DrivingSide = 0`）。
   - 福特 `ipod-drvr-iap2.so` 未向 PPS 写入 `SourceName`，且高德地图与百度地图在环岛转向时省略 `JunctionElementExitAngle`、并对 `CP28/30` 定义了相反的左右方向。
   - 默认 `--nav-profile auto`（兼容别名 `--nav-app`）按以下优先级无感自动适配三款地图：
     1. 若携带真实 `JunctionElementExitAngle`（苹果地图 / Google Maps），始终以真实几何角度渲染；
     2. 若 `ManeuverDescription` 含有中文方向词（`左` / `右` / `左前` / `左后` / `掉头` / `直行`），优先提取语义方向；
     3. 若显式携带高德 KVC 特征 `JunctionType = 0` 且为 `CP28..30`，自动按**高德地图**映射（`CP28` 左转 `-90°`、`CP29` 驶出、`CP30` 右转 `+90°`）；
     4. 其余无角度环岛（`JunctionType = 1`、省略 `JunctionType` 或 `CP31/32`）自动按**百度地图** `CP28..32` 映射（`+90° / 0° / -45° / -90° / -135°`）。

---

## 目录结构

| 路径 | 说明 |
| --- | --- |
| [`src/cpnav.c`](src/cpnav.c) | 定制版 CarPlay -> 仪表导航桥接程序（`direct-gal` / `native`、`0x4005`、`utf8_clean_copy`、高德+百度+苹果自动识别、`--dump-pps`） |
| [`src/ps_layout.h`](src/ps_layout.h) | `MM_ProjectionService` 只读内存偏移白名单（已核验 `3.4.26057` 与 `3.4.21194`/`23188`） |
| [`src/vcps_layout.h`](src/vcps_layout.h) & [`tools/logmask.c`](tools/logmask.c) | 动态校验 `VS_ClusterProxyServer` ELF32 `.dynsym` 中 `g_PasLogParams` 后才开关内存调试日志 |
| [`src/build.sh`](src/build.sh) & [`src/build_qnx_clang.sh`](src/build_qnx_clang.sh) | QNX 6.5 ARMv7 交叉编译脚本（支持本机 GCC、Docker `tracedgod/arm-fmods-nto-qnx6.5.0-eabi:gcc-11.2.0` 或 `clang + ld.lld`） |
| [`tests/`](tests/) | 主机 C 单元测试（含 [`tests/mkz_cn_tests.c`](tests/mkz_cn_tests.c)）、13,718 路线回归仿真与 QNX6 解包器单测 |
| [`tools/extract_sync3_apps.py`](tools/extract_sync3_apps.py) & [`tools/arm_inspect.py`](tools/arm_inspect.py) | 零依赖 Syn3 Updater `apps.img`（QNX6）离线解包器与 ARMv7 静态反汇编分析工具 |
| [`mod/mkz-ram-test/`](mod/mkz-ram-test/) | **第一步必跑**：纯内存实车测试棒（零 `/fs/mp` 写入，通过 `test_mode.cfg` 热切参数） |
| [`mod/install/`](mod/install/) & [`mod/uninstall/`](mod/uninstall/) | **第二步安装**：正式可逆 FMods 开机自启安装包（含 `config.cfg`）与一键还原卸载包 |
| [`tools/package_ram_test_usb.py`](tools/package_ram_test_usb.py) | QNX ELF 契约校验与全套 4 个 U 盘 ZIP 自动打包工具（输出至 `dist/`） |
| [`docs/`](docs/) | 逆向分析报告、原始计划、固件指纹元数据及上游英文说明 [`UPSTREAM_README.md`](docs/UPSTREAM_README.md) |

---

## 构建与打包

### 1. 运行主机端回归测试（无需 QNX 工具链）

```sh
sh tests/run.sh
```

### 2. 交叉编译 QNX 6.5 ARMv7 二进制并生成 4 个 U 盘包

安装有 Docker、本机 `arm-fmods-nto-qnx6.5.0eabi-gcc` 或设置了 `QNX_TARGET`（配合 `clang + ld.lld`）时，直接执行：

```sh
sh src/build.sh
python3 tools/package_ram_test_usb.py
```

脚本会编译并严格校验 `src/cpnav` 与 `tools/logmask` 的 QNX `ldqnx.so.2` ABI、`DT_HASH`、`DT_NEEDED` 与 PAS 导出符号，在 `dist/` 下产出：
- `dist/mkz_ram_test_usb.zip`（100% 纯内存零风险测试棒）
- `dist/mkz_fmods_install_usb.zip`（正式可逆开机自启安装包）
- `dist/mkz_fmods_uninstall_usb.zip`（一键恢复原厂卸载包）
- `dist/mkz_status_check_usb.zip`（20 秒只读状态与日志收集包）

（GitHub Actions 每次构建也会自动上传上述 `mkz_sync3_usb_bundles` 产物包。）

---

## 致谢与授权协议（Credits & License）

- **上游原作者**：[**EliAnt**](https://github.com/eliant-code)（[`eliant-code/sync3-carplay-cluster`](https://github.com/eliant-code/sync3-carplay-cluster)）— 提供了核心 CarPlay PPS 桥接架构、长路线索引追踪算法与 FMods 安装框架。
- **FMods 团队**：Au{R}oN / A-TEAM（FMods 越狱与安装工具）、bigunclemax（QNX 6.5 GCC 移植）。
- **第三方导航协议参考**：[`luka-dev/mib2q-carplay-rgi`](https://github.com/luka-dev/mib2q-carplay-rgi) 对高德地图与百度地图 iAP2 环岛枚举差异的逆向分析。
- **授权协议**：遵循上游 [`LICENSE`](LICENSE)（**MIT License + 非商用 EULA**：个人免费使用、分享与修改，必须保留原作者 EliAnt 署名与本许可文件，禁止销售或用于任何商业产品/服务）。请勿向本仓库提交任何福特原厂专有二进制文件。
