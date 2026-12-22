# SYNC 3.4.26057 (`NU5T-14G381-AE`) 离线逆向分析报告（2017 林肯 MKZ 大陆版 `434E`）

## 1. 固件样本指纹（`extracted/fingerprints.txt`）

| 文件路径 | 字节大小 (`size`) | POSIX `cksum` | 备注 |
| --- | ---: | ---: | --- |
| `apps/VS_ClusterProxyServer` | `530600` | `3130996800` | 仪表网关服务（`Launch91`） |
| `apps/MM_ProjectionService` | `610796` | `1049643778` | 与上游 `ps_layout.h` 白名单完全一致（`gClusterInfo = 0x198620`, 状态缓存 `+0x848 = 0x198ea8`） |
| `apps/MM_GalService` | `1395604` | `1056739043` | Android Auto 服务（`Launch142`） |
| `apps/MM_GalCarLifeService` | `597148` | `4158648894` | 百度 CarLife 服务 |
| `apps/MM_DioCarLifeService` | `720680` | `3475076785` | CarLife DIO 服务 |
| `lib/dll/ipod-drvr-iap2.so` | `786984` | `3132956948` | CarPlay iAP2 协议驱动 |

---

## 2. 原版 `cpnav` 在中国大陆（`434E`）失效的确切根因

1. `etc/system/config/ss_launch_config.cfg` 在系统启动时正常拉起 `VS_ClusterProxyServer`（`Launch91`）、`MM_ProjectionService`（`Launch141`）与 `MM_GalService`（`Launch142`）。
2. **`MM_GalService` 启动即自退**：反汇编确认 `MM_GalService` 在初始化阶段读取 APIM 国家代码，命中 `434E`（China）时打印 `.rodata` `0x0021d64c` 处的 `"China contry code detected! Exiting MM_GalService"` 并立即退出。
3. 原版 `cpnav` 依赖 `McOpenSender("GAL Application")` 发送 `0x3018` 消息给 `MM_GalService`，再由 `MM_GalService` 中转给 `MM_ProjectionService::SendGalNavData`（`0x138430`）。由于 `MM_GalService` 已退出，`"GAL Application"` 队列根本不存在，导致原版方案在 `434E` 车机上必然失败。

---

## 3. 绕过 `MM_GalService` 的双通道无门控验证（无需修改 `434E`）

### 3.1 `MM_ProjectionService::SendGalNavData` (`0x138430`) 的真实行为
* `SendGalNavData` 不做任何业务逻辑转换，仅将 280 字节（`0x118`）负载原样通过 `McSend(clusterProxyHandle, "ProjectionManager", 0x4007, 280, buf)` 转发给 `"VS_CLUSTER_PROXY"`。
* 在 `VS_ClusterProxyServer` 的协议注册代码（`0x140d18..0x140d64`）中，`0x4005`（`HandleProjectionNaviStatus` @ `0x13ca18`）与 `0x4007`（`HandleProjectionGalNavigation` @ `0x13d3a8`）共同注册在 `"ProjectionManager"` 的 `Cluster_ProxyServer_Projection_Protocol_Handlers` 表下。
* 因为 `MM_ProjectionService` 在 `434E` 车机上正常运行并在开机时建立 `"ProjectionManager"` 会话，`VS_ClusterProxyServer` 对 `0x4005` 与 `0x4007` 始终处于监听就绪状态。

### 3.2 零区域码 / 零 AA 门控验证
* **`0x4007` (`HandleProjectionGalNavigation` @ `0x13d3a8`)**：仅校验 `len == 280 (0x118)`，**无任何 `434E`、Android Auto 开关或 `NavAppEnable` 检查**。
* **`0x5002` (`Cluster_ProxyServerHandleNavManagerResponse` @ `0x13e64c`)**：源队列为 `NS_ANY_SRC`，仅校验 `len == 6792 (0x1a88)`，**无任何区域或开关限制**。
* **`0x500B` (`SendNavRouteGuidanceActiveStatus` @ `0x1283a8`)**：仅检查代客泊车模式 `valetMode != 1`。

---

## 4. `0x4007`（直连 GAL 通道）与 `0x5002`（原厂导航通道）指令级对比

在 `VS_ClusterProxyServer` 内部，两条通道针对绝大多数子命令调用**完全相同的 C++ 成员函数**（`g_poCluster_ProxyServer`）：

| 子命令 | 用途 | `0x4007` (280 B) 调用目标 | `0x5002` (6792 B) 调用目标 | 行为差异 |
| --- | --- | --- | --- | --- |
| `0x5007` | 目的地信息 (`DestInfo`) | `0x120668(this, h, msg+8)` | `0x120668(this, h, msg+8)` | **完全一致**（`char name[256]` @ `+8`, `u32 dist_m` @ `+0x108`, `u32 secs` @ `+0x10c`） |
| `0x5008` | 当前道路 (`CurrStreet`) | `0x1228d4(this, h, msg+8)` | `0x1228d4(this, h, msg+8)` | **完全一致**（非空会触发弹窗，保持不发或置空） |
| `0x500A` | 下一条道路 (`NextStreet`) | `0x128710(this, h, msg+8)` | `0x128710(this, h, msg+8)` | **完全一致**（UTF-8 转 UTF-16BE，发 CAN TP `0xC0`） |
| `0x500B` | 引导激活状态 (`ActiveStatus`) | `0x1283a8(this, h, active)` | `0x1283a8(this, h, active)` | `0x5002` 会同步更新 `g_bIsEmbedNAVRouteGuidanceActive`；`0x4007` 在 `active=1` 且原厂导航未激活时额外发一次 `0x11a040(0,0)`，`active=0` 时回退到原厂导航激活标志 |
| `0x500F` | 剩余距离与时间 (`DistTimetoDest`) | 不支持（`default` 丢弃） | `0x11a040(this, h, *(u64*)(msg+8), *(u64*)(msg+16))` | 仅 `0x5002` 支持（`u32 secs` @ `+8`, `u64 dist_m` @ `+16`） |
| `0x5009` | 转向图标与距离 (`TurnSymbol`) | `SendGalNavGuidanceSymInfoToCluster` (`0x11d8e0`, 40 B) | `SendNavGuidanceSymInfoToCluster` (`0x11df10`, 32 B) | 见下节详细对比；最终组装**完全相同的 CAN TP `0xC0` (`0x22,...`) 与 `0x41` 报文** |

### `0x5009` 转向图标处理差异细节
* 公共字段偏移完全相同：`+0x08 u64 dist_m`、`+0x14 u8 seg`、`+0x15 u8 dir`、`+0x18 u32 code`、`+0x1c u8 exitb`、`+0x1d u8 kind`、`+0x24 u32 side`。
* **`0x4007 -> 0x11d8e0`**：由发送方直接指定 `+0x28`（英制标志）、`+0x29`（`unit_property`：`1`=km，`5`=m 常规，**`4`=m 路口近景放大视图**）与 `+0x2a`（`u16` 显示数值）。`cpnav` 可在接近路口（如 `< 150m`）时精确切入 `unit_property = 4` 触发林肯全液晶仪表近景倒计进度条。
* **`0x5002 -> 0x11df10`**：由 `VS_ClusterProxyServer` 读取车机公英制配置 `[this + 1596]`，自动调用 `GetUnitOfLengthInKM`（`0x118a20`，阈值 `0.95 km`）或 `GetUnitOfLengthInMiles`（`0x118b58`）。但 `0x118a20` 仅在全局变量 `g_junctionView`（`0x17bd18`，由 PAS NP `"NAV/NTFY_NavIVJVStatus"` @ `0x13ed08 -> 0x11c65c` 置位）非零时才会把 `unit_property` 从 `5` 切换为 `4`。
* **架构决策**：在 `cpnav` 中同时实现 `--transport direct-gal`（`0x4007` 发图标/路名/激活 + `0x5002` 发 `0x500F` 剩余时间距离与停止清场）与 `--transport native`（100% 纯 `0x5002`），并支持 `--proj-mode aa|clear|off` 控制 `0x4005` 投屏状态仲裁（其中 `clear` 在 CarPlay 导航激活时临时发送 `active=0` 解除 CGEA 1.3 仪表对 CarPlay 的流媒体占屏锁，导航结束后从 `MM_ProjectionService` `gClusterInfo+0x848` 精确恢复原状态）。

---

## 5. 中文路名 UTF-8 -> UTF-16BE 转码规则（`0x128710` -> `0x119460`）

1. `SendNavGuidanceNextStreetInfoToCluster`（`0x128710`）在 `0x12880c` 处最多扫描 **254 字节**（`mov r1, #254`）UTF-8 字符串，调用 `Convert_UTF8_to_UTF16`（`0x119460`）原生转换为 **UTF-16BE**。
2. 转换后通过两条 CAN TP `0xC0` 帧发往全液晶仪表：
   * `0x20` 头短帧：最多 40 字节 UTF-16BE（**20 个汉字**），超长时自动追加 `0x2026`（`…`）；
   * `0xAC` 头长帧：最多 160 字节 UTF-16BE（**80 个汉字**）。
3. **截断约束**：若 `strncpy` 在第 254/255 字节处把 3 字节中文 UTF-8 截断成半个字符，`Convert_UTF8_to_UTF16` 会打印 `'%d Invalid\n'` 并损坏末尾字符。因此 `cpnav` 必须按 UTF-8 码点边界安全截断且总字节数 `<= 254`。

---

## 6. `ipod-drvr-iap2.so` (`3.4.26057`) 逆向结论

1. **发布的 PPS 字段**：
   * `/pps/services/multimedia/ipod-cp/guidance`：`RouteGuidanceState`、`ManeuverState`、`CurrentRoadName`、`DestinationName`、`ETA`、`TimeRemainingToDestination`、`DistanceRemaining`、`DistanceRemainingDisplayStr`、`DistanceRemainingDisplayUnits`、`DistanceToNextManeuver`、`DistanceToNextManeuverDisplayStr`、`DistanceToNextManeuverDisplayUnits`、`RouteGuidanceManeuverCurrentList`、`RouteGuidanceManeuverCount`、`RouteGuidanceVisibleInApp`（注：福特驱动**未**将 iAP2 `SourceName` 写入 PPS）。
   * `/pps/services/multimedia/ipod-cp/guidance_maneuver`：`Index`、`ManeuverDescription`、`ManeuverType`、`AfterManeuverRoadName`、`DistanceBetweenManeuver`、`DistanceBetweenManeuverDisplayStr`、`DistanceBetweenManeuverDisplayUnits`、`DrivingSide`、`JunctionType`、`JunctionElementAngle`、`JunctionElementExitAngle`。
2. **`RouteGuidanceManeuverCurrentList` 单字符截断 Bug 依然存在**：
   * 在 `0x0000fca8`（`strbhi r12, [r5, #1]` 写入 `','`）处，福特驱动仍将 `>= 10` 的机动索引截断为首数字（如 `10..19` 均变成 `"1"`），必须保留 `trk_step` 索引追踪算法。
3. **无 `SourceName` 下的高德地图环岛兼容策略**：
   * 苹果地图发送环岛机动（`ManeuverType` `28..46`）时会附带 `JunctionType` 与 `JunctionElementExitAngle`（`have_angle == 1`）；
   * 高德地图在环岛转向时发送 `ManeuverType` `28/29/30`、`JunctionType = 0` 且**不提供** `JunctionElementExitAngle`（`have_angle == 0`）。原版 `cpnav` 在 `!have_angle` 时把 `s.dir` 一律设为 `0`（直行），导致所有环岛出口方向丢失。可在 `!have_angle` 时对 `28/29/30` 按出口序号提供合理的方向回退（并根据驾驶侧区分左右转/直行），同时在纯内存实车测试棒中开启 `--dump-pps` 录制高德与百度地图的真实 PPS 样本。
