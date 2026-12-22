# 2017 款中国大陆版林肯 MKZ（SYNC 3.4 已越狱）实现 CarPlay 仪表导航投射：实施计划

## 目标车辆与约束条件

* **车型平台**：2017 款林肯 MKZ（汽油版，CD4 / CGEA 1.3 架构）
* **仪表配置**：10.1 寸原厂全液晶仪表（IPC）
* **车机配置**：SYNC 3.4 最新版（`3.4.23188` / `3.4.26057`），**带原厂导航（Nav APIM）**，**已越狱（FMods）**
* **日常导航软件**：CarPlay 下的**高德地图**、**百度地图**（辅以苹果地图作协议基准对照）
* **核心约束**：**保持中国大陆区域代码 `7D0-02-01` = `434E` 不变**（不改区域码开启 Android Auto）
* **研究数据源**：通过 **Syn3 Updater** 下载的 SYNC 3.4 APPS 固件包进行离线解包逆向，最大限度减少实车试错。

---

## 核心技术调研与关键确认

### 1. Syn3 Updater 固件包能否解包研究？（结论：完全可以，且最省事）
* SYNC 3.4 的 **APPS 核心包**（例如 `3.4.23188` 对应 `NU5T-14G381-AD.tar.gz`，`3.4.26057` 对应 `NU5T-14G381-AE.tar.gz`，约 800–900 MB；**无需下载地图包与语音包**）在软件层面对全球与中国大陆地区是同一套 QNX6 根文件系统镜像（`apps.img`），中国区差异主要由 AsBuilt（`434E`）、地图包和语音包决定。
* `.tar.gz` 解开后的 `apps.img` 是标准 QNX6 文件系统镜像，可用纯 Python 只读解析器直接提取出全部关键二进制与配置：
  * `/apps/VS_ClusterProxyServer`（仪表代理：决定 `0x5002` 原厂导航 vs `0x4007` AA 通道与中文转码逻辑）
  * `/apps/MM_ProjectionService`（投屏服务：`0x4005` 状态与 `gClusterInfo` 内存布局、CarLife/AA/CarPlay 处理）
  * `/apps/MM_GalService`（AA 服务：确认大陆 `434E` 下禁用机制）
  * `/lib/dll/ipod-drvr-iap2.so` & `/etc/mm/iap2_device_static.cfg`（CarPlay iAP2 RouteGuidance 解析与 PPS 发布）
  * `/etc/system/config/ss_launch_config.cfg`（系统启动清单）
  * `/apps/lib/libNS_FrameworkUnified.so`（福特 IPC 框架库，便于核对 `McSend` 符号）

### 2. 高德地图与百度地图对 CarPlay iAP2 RouteGuidance 的支持现状
* **底层机制**：iOS `CarPlay.framework` 会将支持导航元数据的第三方 App（实现 `mapTemplateShouldProvideNavigationMetadata:`）的转向对象统一序列化为标准 iAP2 `RouteGuidanceUpdate`（`0x5201`）和 `RouteGuidanceManeuverUpdate`（`0x5202`）发给车机 `mm-ipod`。
* **高德地图（AMap）**：
  * 已实测支持发送 iAP2 `0x5201`/`0x5202` 转向元数据（需 iOS 17.4+ 并在高德设置中开启 CarPlay 仪表盘导航/HUD 引导）。
  * **已知协议差异（参考 `mib2q-carplay-rgi` 逆向实测）**：高德较新版本（如 17.x）在环岛转向时会发 `junctionType=0` 且不提供 `junctionExitAngle` 角度，并将 `CP28/29/30` 分别映射到环岛左/常规驶出/右；需在 `cpnav` 中通过 PPS 的 `SourceName` 字段识别高德并增加**高德专用环岛补偿映射**。
* **百度地图（Baidu Maps）**：
  * 同样支持 iAP2 RouteGuidance（在 `DiPlay` 等开源项目中已有实测），但图标枚举与高德/苹果地图略有差异；需在实车联调时抓一份百度地图的 PPS 日志来精确校准 `ManeuverType` 映射表。

### 3. 全链路架构（2017 MKZ 优先主攻原厂导航通道 `0x5002`）

```mermaid
flowchart TD
    iPhone["iPhone CarPlay (高德地图 / 百度地图 / 苹果地图)"]
    MM_IPOD["mm-ipod / ipod-drvr-iap2.so<br/>(iap2_device_static.cfg 开启 RouteGuidance 0x5200-0x5203)"]
    PPS["QNX PPS<br/>/pps/services/multimedia/ipod-cp/guidance*<br/>(含 SourceName 区分高德/百度/苹果)"]
    CPNAV["定制版 cpnav (FMods)<br/>按 SourceName 补偿映射 + UTF-8 中文安全处理"]

    subgraph MKZ_Paths ["不改 434E 的双通道"]
        NATIVE_5002["主攻方案 B: 全量原厂导航通道 0x5002<br/>(LBP_CLUSTER_NAVI_RESPONSE, NS_ANY_SRC)<br/>0x500B/0x5009/0x500A/0x500F/0x5007"]
        DIRECT_4007["对照备选 A: 直连 0x4007<br/>(源 ProjectionManager -> VS_CLUSTER_PROXY)"]
    end

    STATUS_4005["投屏状态仲裁 0x4005 (按需)"]
    PROXY["VS_ClusterProxyServer"]
    CAN["VS_CANShadow -> CAN TP (0xC0 / 0x41)"]
    IPC["2017 MKZ 10.1寸全液晶仪表 (CGEA 1.3)"]

    iPhone -->|"iAP2 0x5201 / 0x5202"| MM_IPOD
    MM_IPOD --> PPS
    PPS --> CPNAV
    CPNAV -->|"首选主攻"| NATIVE_5002
    CPNAV -->|"并行对照"| DIRECT_4007
    CPNAV -.->|"若 CarPlay 压制原厂导航页"| STATUS_4005
    NATIVE_5002 --> PROXY
    DIRECT_4007 --> PROXY
    STATUS_4005 -.-> PROXY
    PROXY --> CAN
    CAN --> IPC
```

---

## User Review Required

> [!TIP]
> **上传固件的最轻便方式（无需上传 800MB+ 整包）**
> 批准计划后，我在 Phase 1 可以直接为你生成一个**本地单文件 Python 解包脚本**（零第三方依赖，Windows/macOS/Linux 通用）：
> 1. 你用 Syn3 Updater 下载与你车机版本一致的 APPS 包（如 `NU5T-14G381-AD.tar.gz` 或 `NU5T-14G381-AE.tar.gz`）；
> 2. 在自己电脑上运行该脚本，10 秒内自动从 `apps.img`（QNX6）里抽出我们需要的 6 个核心文件（打包后仅约 **3–5 MB**）；
> 3. 把这几个文件发给我，我立即在本地完成完整 ARM32 反汇编逆向。
> （当然，如果你愿意也可以直接把下载好的 APPS `.tar.gz` 传到环境里由我直接解包。）

---

## Proposed Changes（四阶段实施计划）

### Phase 1：离线解包 Syn3 Updater APPS 固件包

#### [NEW] `tools/extract_sync3_apps.py`
* 编写零外部依赖的 Python 3 解包工具（解析 `.tar.gz` 内的 `apps.img` QNX6 超级块、inode 表与目录树，参考 QNX6 文件系统规范），支持一键从 `NU5T-14G381-xx.tar.gz` 提取以下目标文件到 `extracted/`：
  * `apps/VS_ClusterProxyServer`
  * `apps/MM_ProjectionService`
  * `apps/MM_GalService`
  * `lib/dll/ipod-drvr-iap2.so`
  * `etc/mm/iap2_device_static.cfg`
  * `etc/system/config/ss_launch_config.cfg`
  * `Version.inf`（或系统版本文件）
* 同时输出各二进制的精确 `size` 与 POSIX `cksum`，供 `ps_layout.h` 直接使用。

---

### Phase 2：离线反汇编与协议逆向（零车机风险）

对 Phase 1 提取出的核心二进制进行 ARM32 反汇编与控制流分析，产出《逆向分析报告》并锁定最终架构：

1. **`VS_ClusterProxyServer` 逆向**：
   * 还原 `0x5002`（`Cluster_ProxyServerHandleNavManagerResponse`）下 **`0x5009`（原厂图标）、`0x500B`（ActiveStatus）、`0x500A`（NextStreet）、`0x500F`（DistTimetoDest）、`0x5007`（DestInfo）** 的精确结构体偏移与校验条件；
   * 对比 `0x4007`（`HandleProjectionGalNavigation`）与 `0x4005`（投屏导航状态），确认大陆 `434E` / AA 开关是否在此层被门控，以及 `0x4005` 对 `0x5002` 原厂导航画面的优先级仲裁逻辑；
   * 确认 `0x500A`（`SendNavGuidanceNextStreetInfoToCluster`）对 **中文 UTF-8 / UTF-16** 的转码与截断规则。
2. **`MM_ProjectionService` & `MM_GalService` 逆向**：
   * 核实 `gClusterInfo` 符号与 `SendNaviStatus` 状态偏移（`+0x848`），更新 `ps_layout.h` 白名单；
   * 确认 `434E` 下禁用 AA 的确切位置及 CarLife 是否存在 `DeviceType` 通道；
   * 核实 `ipod-drvr-iap2.so` 是否会把 `SourceName`（如 `"高德地图"` / `"百度地图"` / `"Apple Maps"`）发布到 `/pps/services/multimedia/ipod-cp/guidance`。

---

### Phase 3：定制 `cpnav`（原厂 `0x5002` + 直连 `0x4007` 双通道 + 高德/百度/中文适配）

基于 `eliant-code/sync3-carplay-cluster`（遵循其 MIT + 非商用许可并保留原作者署名）改造：

#### [MODIFY] `src/cpnav.c`
* 新增 `--transport native`（主攻，全量 `0x5002`）与 `--transport direct-gal`（备选对照，直连 `VS_CLUSTER_PROXY` `0x4007`）；
* 增加 UTF-8 中文安全截断（不破坏多字节汉字边界）；
* 按 `SourceName` 支持高德地图（环岛无角度补偿、`CP28/29/30` 修正）与百度地图的 `ManeuverType` 映射；
* 按 Phase 2 反汇编结果精确实现 `0x4005` 投屏状态挂起/恢复逻辑。

#### [MODIFY] `src/ps_layout.h`
* 注册本车 SYNC 3.4 构建对应的 `MM_ProjectionService` 指纹与地址。

#### [NEW] `tests/mkz_cn_tests.c`
* 覆盖 `native (0x5002)` / `direct-gal (0x4007)` 报文编码、状态机恢复、中文 UTF-8 截断以及高德/百度/苹果三套导航事件回放测试。

---

### Phase 4：纯内存实车验证棒 → 正式可逆 FMods 安装包

#### [NEW] `mod/mkz-ram-test/SyncMyMod/autoinstall.sh`
* **不写 `/fs/mp` 只读分区**：纯内存运行：
  1. 驻车 Demo 对比 `native (0x5002)` 与 `direct-gal (0x4007)` 在 MKZ 10.1 寸仪表上的箭头、中文路名、近景放大和到达画面；
  2. 临时开启 `/tmp/iap2_device.cfg` RouteGuidance，在实车 CarPlay 下分别启动**高德地图**和**百度地图**导航并完整录制 PPS 原始字段与桥接日志到 U 盘，便于做最后一轮精准微调；
  3. 熄火重启即 100% 恢复原厂状态。

#### [MODIFY] `mod/install/` & `mod/uninstall/`
* 纯内存测试通过后，打包正式的 FMods 可逆安装棒与一键卸载棒。

---

## Verification Plan

### 1. 离线与主机端测试
* Python 解包脚本在目标 `NU5T-14G381-xx.tar.gz` 上成功提取并验证 ELF 头与 `cksum`；
* 运行 `sh tests/run.sh`（含新增的 `native`/`direct-gal`/UTF-8 中文/高德百度映射用例）100% 通过；
* 使用 QNX 6.5 ARMv7 工具链交叉编译并通过依赖检查（仅依赖 `libNS_FrameworkUnified.so` 与 `libc.so.3`）。

### 2. 2017 MKZ 实车验证
* 纯内存测试棒驻车验证 MKZ 全液晶仪表中文路名、箭头、环岛、近景放大与到达画面；
* 实车路测高德地图与百度地图导航全流程（启动、连续转向、环岛、重算、中途拔线、到达恢复），确认原厂导航、收音机、语音、CarLife 及区域码 `434E` 零副作用。
