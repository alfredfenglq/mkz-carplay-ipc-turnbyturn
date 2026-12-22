# SYNC 3.4 CarPlay Cluster Directions — 2017 Lincoln MKZ China (`434E`) Edition

本项目基于 [**EliAnt** 的 `eliant-code/sync3-carplay-cluster` (`v1.1.5`)](https://github.com/eliant-code/sync3-carplay-cluster) 进行定制改造，旨在**保持中国大陆区域代码 `7D0-02-01` = `434E` 不变**的前提下，为已越狱（FMods）的 **2017 款中国大陆版林肯 MKZ（CGEA 1.3，10.1 寸原厂全液晶仪表，带原厂导航 APIM）** 实现 CarPlay 下的**百度地图、高德地图与苹果地图**仪表导航投射。

> **状态与项目进度**
> - [x] **Phase 1 — 离线固件解包**：`tools/extract_sync3_apps.py`（纯 Python QNX6 提取器，已验证 `NU5T-14G381-AE` / `SYNC 3.4.26057`）。
> - [x] **Phase 2 — 离线 ARM32 反汇编逆向**：见 [`docs/RE_FINDINGS_CN_26057.md`](docs/RE_FINDINGS_CN_26057.md)。
> - [x] **Phase 3 — 桥接程序定制与交叉编译**：`direct-gal (0x4007)` + `native (0x5002)` 双无门控通道、`0x4005` 三态仲裁、UTF-8 码点安全截断（`<= 254` 字节）、百度地图优先环岛适配、`logmask` 动态 ELF 校验。
> - [x] **Phase 4a — 纯内存实车测试棒**：[`mod/mkz-ram-test/`](mod/mkz-ram-test/)（零 `/fs/mp` 写入，熄火重启即 100% 恢复原厂，内置 `--dump-pps` 实车日志录制）。
> - [ ] **Phase 4b — 正式可逆 FMods 安装/卸载补丁**：待实车纯内存测试全部通过并回传样本微调后更新 `mod/install/` 与 `mod/uninstall/`（当前目录仍保留上游 `v1.1.5` 原版内容）。

---

## 为什么原版 `cpnav` 在大陆版（`434E`）车机上失效？

通过离线反汇编 `SYNC 3.4.26057` 核心二进制（详见 [`docs/RE_FINDINGS_CN_26057.md`](docs/RE_FINDINGS_CN_26057.md)）确认：

1. **`MM_GalService` 启动即退出**：检测到 APIM 国家码为 `434E` 时打印 `"China contry code detected! Exiting MM_GalService"` 并退出，导致原版依赖的 `"GAL Application"` 消息队列不存在。
2. **双无门控直连通道可用（无需改 `434E`）**：
   - **`--transport direct-gal`（默认首选）**：以 `"ProjectionManager"` 会话直接向 `"VS_CLUSTER_PROXY"` 发送 `0x4007`（280 字节）承载转向图标（支持 `< 400m` 自动切入 `unit_property = 4` 近景放大视图）、中文路名与激活状态，并由 `0x5002` 发送 `0x500F` 剩余时间/距离与结束清场。
   - **`--transport native`（对照通道）**：100% 通过原厂导航 `0x5002`（6792 字节）发送所有子命令。
   - 以上两条通道在 `VS_ClusterProxyServer` 内**均无 `434E` 或 Android Auto 开关门控**。
3. **中文路名 UTF-8 截断修复**：
   - `VS_ClusterProxyServer::Convert_UTF8_to_UTF16`（`0x119460`）最多扫描 `254` 字节 UTF-8，且遇到半截多字节字符会直接中止而不写 UTF-16BE 结束符 `0x0000`。
   - 定制版 `cpnav` 内部缓冲区扩容至 `256` 字节，`utf8_clean_copy` 严格按完整 UTF-8 码点边界截断在 `<= 254` 字节并清洗非法字节；同时将 `[gdisplay]` 参数放宽至 `252` 字节。
4. **百度地图 / 高德地图 / 苹果地图兼容**：
   - 中国大陆默认右行（`DrivingSide = 0`）。
   - 福特 `ipod-drvr-iap2.so` 未向 PPS 写入 `SourceName`，且百度地图与高德地图通常省略环岛出口角度 `JunctionElementExitAngle`。
   - `--nav-profile auto`（默认，**以百度地图为主力**）与 `baidu` 优先识别 `ManeuverDescription` 中的中文方向词，缺省按百度 `CP28..32` 方向映射（`+90° / 0° / -45° / -90° / -135°`）；`amap` 模式按高德 `CP28/29/30` 映射；当苹果地图或 Google Maps 提供真实 `JunctionElementExitAngle` 时始终以真实角度优先。

---

## 目录结构

| 路径 | 说明 |
| --- | --- |
| [`src/cpnav.c`](src/cpnav.c) | 定制版 CarPlay -> 仪表导航桥接程序（`direct-gal` / `native`、`0x4005`、`utf8_clean_copy`、百度/高德/苹果映射、`--dump-pps`） |
| [`src/ps_layout.h`](src/ps_layout.h) | `MM_ProjectionService` 只读内存偏移白名单（已核验 `3.4.26057` 与 `3.4.21194`/`23188`） |
| [`src/vcps_layout.h`](src/vcps_layout.h) & [`tools/logmask.c`](tools/logmask.c) | 动态校验 `VS_ClusterProxyServer` ELF32 `.dynsym` 中 `g_PasLogParams` 后才开关内存调试日志 |
| [`src/build.sh`](src/build.sh) | QNX 6.5 ARMv7 交叉编译脚本（支持本机工具链或自动通过 Docker `tracedgod/arm-fmods-nto-qnx6.5.0-eabi:gcc-11.2.0` 编译） |
| [`tests/`](tests/) | 主机 C 单元测试（含 [`tests/mkz_cn_tests.c`](tests/mkz_cn_tests.c)）、13,718 路线回归仿真与 QNX6 解包器单测 |
| [`tools/extract_sync3_apps.py`](tools/extract_sync3_apps.py) & [`tools/arm_inspect.py`](tools/arm_inspect.py) | 零依赖 Syn3 Updater `apps.img`（QNX6）离线解包器与 ARMv7 静态反汇编分析工具 |
| [`mod/mkz-ram-test/`](mod/mkz-ram-test/) | 纯内存实车测试棒（零 `/fs/mp` 写入，通过 `test_mode.cfg` 热切参数） |
| [`tools/package_ram_test_usb.py`](tools/package_ram_test_usb.py) | ELF 契约校验与纯内存测试棒打包脚本（输出 `dist/mkz_ram_test_usb.zip`） |
| [`docs/`](docs/) | 逆向分析报告、原始计划、固件指纹元数据及上游英文说明 [`UPSTREAM_README.md`](docs/UPSTREAM_README.md) |

---

## 构建与测试

### 1. 运行主机端回归测试（无需 QNX 工具链）

```sh
sh tests/run.sh
```

包含上游 `index`、`projection`、`live`、`coverage`（`exact` / `coarse` / `none`）、[`tests/mkz_cn_tests.c`](tests/mkz_cn_tests.c)（双通道、三态 `0x4005`、UTF-8 254B 边界、百度/高德环岛、`--dump-pps`、`logmask` ELF 校验）以及 Python QNX6 解包器测试。

### 2. 交叉编译 QNX 6.5 ARMv7 二进制并生成纯内存测试棒

安装有 Docker（或本机已配置 `arm-fmods-nto-qnx6.5.0eabi-gcc`）时，直接执行：

```sh
sh src/build.sh
python3 tools/package_ram_test_usb.py
```

脚本会自动通过 `tracedgod/arm-fmods-nto-qnx6.5.0-eabi:gcc-11.2.0` 编译 `src/cpnav` 与 `tools/logmask`，校验其 `DT_NEEDED` 依赖与 PAS 导出符号后打包产出 `dist/mkz_ram_test_usb.zip`。

---

## 致谢与授权协议（Credits & License）

- **上游原作者**：[**EliAnt**](https://github.com/eliant-code)（[`eliant-code/sync3-carplay-cluster`](https://github.com/eliant-code/sync3-carplay-cluster)）— 提供了核心 CarPlay PPS 桥接架构、长路线索引追踪算法与 FMods 安装框架。
- **FMods 团队**：Au{R}oN / A-TEAM（FMods 越狱与安装工具）、bigunclemax（QNX 6.5 GCC 移植）。
- **第三方导航协议参考**：[`luka-dev/mib2q-carplay-rgi`](https://github.com/luka-dev/mib2q-carplay-rgi) 对百度地图与高德地图 iAP2 环岛枚举差异的逆向分析。
- **授权协议**：遵循上游 [`LICENSE`](LICENSE)（**MIT License + 非商用 EULA**：个人免费使用、分享与修改，必须保留原作者 EliAnt 署名与本许可文件，禁止销售或用于任何商业产品/服务）。请勿向本仓库提交任何福特原厂专有二进制文件。
