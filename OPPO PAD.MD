# OPPO PAD（OPD2515）iDroidCloud macOS 分支调试记录

- 日期：2026-12-22
- 作者：老梁&AI
- 项目路径：`/Users/lianxin/Desktop/iDroidCloud`
- 分支：`duo`（基于 `tiann/iDroid` 的 macOS-on-Android 分支）
- 执行主机：Kent's Mac mini4（macOS，环境 `client:582478:1106540712956268`）
- 目标设备：OPPO Pad Mini / OPD2515，Android 17（API 37）
- 无线 ADB：`192.168.101.207:45051`
- 应用包名：`dev.idroid.panel`

---

## 一、环境检查、全量重编译与安装

- 检查了仓库结构、构建脚本和本机 Android/NDK/Java/Go 环境。
- 配置并加载 `work/env.sh` 后执行全量编译：
  - `scripts/build.sh`：编译 ikernel 等目标。
  - `scripts/build-fwprep.sh`：编译 Android/host 版 fwprep。
  - `scripts/build-apk.sh`：生成 APK。
- APK 输出路径：`/Users/lianxin/Desktop/iDroidCloud/build/apk/idroid.apk`
- 通过 ADB 安装到平板，并先卸载重装一次；随后切换为覆盖安装（`adb install -r`）加启动：
  - `am start -n dev.idroid.panel/.MainActivity`
- 编译产物集中放在项目的 `build/` 下；重要交付文件同步到桌面目录。

## 二、OpalDesk 激活与“发送到 macOS”功能

- 在平板上执行 OpalDesk 桌面引擎激活命令。由于命令较长，屏幕上显示不完整，改为在云主机侧保存完整脚本：
  - `/home/user/opaldesk/activate_opaldesk.cmd.txt`
  - `/home/user/opaldesk/activate_opaldesk.sh`
  - 云主机没有 adb，实际执行时需在连接平板的电脑（如 Mac mini）上运行或复制文本过去。
- 激活后确认守护进程为 `app_process ... OpalDeskDaemon`，界面显示「引擎就绪」。
- 新增并测试通过「发送到 macOS」分享目标（提交 `a489bf8`）：
  - 共享面板中发送到 macOS 时，将文件写入 Mac 用户 Downloads 目录。
  - 已覆盖安装到平板并验证可用，后续保留这项功能。

## 三、切换到无线 ADB 调试

- 为给 Type-C 口外接显示器，从 USB ADB 切换到 Wi-Fi 无线调试。
- 查看平板「无线调试」页面得到 IP:端口 `192.168.101.207:45051`。
- 本机普通 `adb` 守护进程连接局域网时报 `No route to host`，改用常驻方式启动：
  - `nohup adb -P 5037 server nodaemon &`
  - 之后使用 `adb -s 192.168.101.207:45051 ...` 成功安装和调试。
- 注意：平板重启或切换网络后，无线调试端口可能变化，需要重新查看平板「无线调试」页面。

## 四、上游同步

- 抓取并合并了 `upstream/main`（合并提交 `abc1260`，上游最新为 `215a3b8`）。
- 合并前已先说明上游改动内容；按“以上游行为为准”的要求，曾用 `a503f97` 删除 Duo 自己的 Downloads 隔离豁免。
  - 该删除后来因 DMG 安装问题又通过 `a49a8e5` 恢复，详见第七节。
- 目前 Duo 保留的本地提交：
  - `a489bf8` app: share sheet target sends files to the Mac's Downloads folder
  - `432137b` kernel: reuse the host IO main port and accept token-only FileVault verify
  - `a49a8e5` Revert "kernel: drop Duo Downloads quarantine exemption (follow upstream)"

## 五、iCloud 登录异常：3 个 Bug 记录与修复

重启平板里的 macOS 并登录 Apple iCloud 后，出现三个问题：

### Bug 1：`ipc: out of ports`（kIoMain 端口泄漏）

- 现象：
  - `ikernel.log` 两次出现 `ikernel: fatal: ipc: out of ports`。
  - 调用方包括 `storagekitd`、`com.apple.WebKit` 等，伴随 `exit status 134`、`abort_with_payload`（`KERN_RESOURCE_SHORTAGE`）。
  - 日志统计 `ports kind 3 kobj 7: 45406`；kind 3 = `kKobj`，kobj 7 = `kIoMain`，端口表上限 `kMaxPorts = 65536`。
- 根因：
  - `kernel/mig.cpp` 中 `MIG_host_get_io_main` 和 `MIG_host_get_special_port_from_user`（which==3）每次调用都会 `ipc::kobject_port(Kobj::kIoMain, 0)` 新建端口。
  - 调用方缓存/不释放 send right 时持续堆积，与 XNU 返回同一 host io_main 端口 send right 的行为不符。
- 修复（`kernel/ipc.cpp`、`kernel/ipc.h`、`kernel/mig.cpp`）：
  - `struct Ipc` 新增 `uint32_t io_main_port`。
  - 新增 `host_io_main_port()`：在 IpcHold 下检查已缓存的 kIoMain 端口是否存活，存活则 `srights++` 并插入 R_SEND，重复调用复用同一 name；否则新建、设置 kobj 和 kobj_data=0、srights=1 并缓存。
  - 两处 MIG 入口改走 `host_io_main_port()`。
- 验证结果：
  - 重启后日志中 `out of ports` 计数为 0，未见新的 `exit status 134`、`abort_with_payload`、`fatal`。

### Bug 2：AppleKeyStore selector 75 返回 `0xe00002e2`（kIOReturnNotPermitted）

- 现象：
  - 登录 iCloud 时 `sepfv: AppleKeyStore 75 -> 0xe00002e2 (0 bytes)` 大量失败；selector 85 正常返回 0（176 bytes）。
- 诊断：
  - 在 selector 75 失败分支补诊断日志，实测请求为：
    - `items 5, verifier 1, token 1, password 0`
    - 明细 `0/0 0/0 105/1 57/2 0/0`：params 空、password 空、verifier 105 字节、access token 57 字节、ACM data 空。
  - 即 macOS 只是“询问”（空密码），只带 token；原实现因找不到密码直接返回 `kNotPermitted`。
- 修复（`kernel/sepfv.cpp` selector 75）：
  - 区分“未提供密码（password 字段为空）”与“提供了错误密码”：
    - 空密码且 access token 有效：返回由 token 派生的卷密钥（42 字节 DER SEQUENCE）。
    - 提供密码时仍严格校验 verifier，密码打不开则失败。
- 验证结果：
  - 重启后 `AppleKeyStore 75` 全部返回 `0 (42 bytes)`，成功 44 次以上，失败 0 次。
  - 该修复已合并到提交 `432137b`（原 `86c4e87` amend 后）。

### Bug 3：iCloud 设置页没有“选择要同步的 APP 和数据”页

- 现象：
  - 系统设置 iCloud 页只显示账号「梁连兴」、iCloud+，以及「已存至 iCloud」6 张卡片（照片/云盘/密码/备忘录/信息/邮件），看似缺少 iOS 那种勾选列表。
- 结论：**不是缺失 Bug，是 macOS 正常 UI**。
  - 点击 iCloud 页右上角「查看全部」后弹出「已存至 iCloud」窗口，标题下方写着「管理此 Mac 上的 App 和功能如何同步至 iCloud」。
  - 窗口内已有完整列表：照片、iCloud 云盘、密码与钥匙串、备忘录、iCloud 云端信息、iCloud 邮件、查找我的 Mac、联系人、iCloud 日历，并支持开关；联系人、日历当时已打开。
- 未改代码。

## 六、iCloud 注销后重新登录卡在转圈

- 用户注销 iCloud 后重新输入 Apple ID 和密码，点击「继续」后按钮一直转圈很久。
- 抓取登录期间日志（14:07–14:13）观察：
  - 只出现例行 `sepfv: AppleKeyStore 85 -> 0 (176 bytes)` 和 `AppleKeyStore 75 -> 0 (42 bytes)`，约每 30 秒一次，全部成功。
  - 登录期间 `out of ports` 为 0、AppleKeyStore 75 失败为 0、无新崩溃或 fatal。
  - 日志中的 `diagnostics_agent` 断点、`ScreenTimeWidgetExtension` 被 runningboardd 杀掉、widget jetsam 属于更早启动阶段（13:47 左右）的噪声，与此次登录无关。
  - 网络侧可 ping 通 `gsa.apple.com`，应用保持与 Apple 相关地址 443 端口的 TCP 连接。
- 判断：卡在 Apple 账号认证请求/认证守护进程等待阶段，不是前面两个内核 Bug 复发；内核日志层无更多线索。
- 状态：待进一步排查（需要时可加网络/认证路径诊断日志，或检查 `accountsd`/`akd` 等进程）。

## 七、下载的 DMG 仍无法安装（Gatekeeper 报“已损坏”）

- 现象：
  - 双击 Safari 下载的 `bili_mac.dmg`（191.8 MB）后成功挂载到 `/Volumes/哔哩哔哩`，日志：
    - `ikernel: disk image /Users/darwin/Downloads/bili_mac.dmg: unpacking`
    - `ikernel: disk image ... attached at /Volumes/哔哩哔哩`
  - 双击卷内「哔哩哔哩.app」弹出 2 个 Gatekeeper 错误框：
    - 「哔哩哔哩」已损坏，无法打开。你应该推出磁盘。
    - “Safari 浏览器”于今天 13:06 下载了此文件。
- 排查：
  - 上游修复 #3762（提交 `bfb3e0a`，修 FinderInfo detritus 导致 codesign 报损坏）**已在当前分支中**。
  - 用 xattr 检查工具确认解包后的 `.app` 与可执行文件已无 `user.com.apple.FinderInfo`，说明该修复生效。
  - 但文件仍带 `user.com.apple.quarantine`（值形如 `0003;...;Safari...`）：Safari 下载的 DMG 带 quarantine，`fwprep dmg` 挂载时把 quarantine 传播给卷内每个文件（检查出 280 个属性）。
  - guest macOS 里没有可信签名链评估能力，Gatekeeper 无法像真机那样给出「仍要打开」，直接把隔离的第三方 App 判成“已损坏”。
  - 根因关联：Duo 原先的提交 `ed6e288`（`kernel: leave files in a Mac user's Downloads unquarantined`）正是为这种情况加的 Downloads 隔离豁免；此前按“以上游行为为准”用 `a503f97` 删除，导致该问题复现。
- 处理：
  - 临时验证：清除了当前挂载卷 `/Volumes/哔哩哔哩` 下 280 个 `user.com.apple.quarantine`，并清除现有 `files/mac/root/Users/darwin/Downloads/bili_mac.dmg` 上的隔离属性。
  - 经确认恢复我们自己的改动：`git revert a503f97` 生成提交 `a49a8e5`。
  - 重新编译并无线 ADB 安装：`0.11.0-duo.1042-190-ga49a8e5`（versionCode 1523）。
  - 后续合并上游时，保留 `kernel/bsd_fs.cpp` 的 Downloads quarantine 豁免，不合并上游删除它的修改。

### 关于“guest macOS 没有可信签名链”

- 含义：
  - 真机 macOS 对带 quarantine 的 App 由 LaunchServices 触发 Gatekeeper 评估：校验 Mach-O 代码签名、Developer ID 证书链到 Apple Root CA、公证票据/在线检查，再决定提示打开或报损坏。
  - iDroid 的 `kernel/codesign.cpp` 只解析 Mach-O 内嵌签名，提供 identifier、team ID、entitlements、cdhash 给 `csops`，源码明确写着 “Nothing is verified”。
  - AMFI 相关 `__mac_syscall` 调用直接返回允许；`security.mac.amfi.developer_mode_status` 固定为 1；不实现真实密码学验签、公证查询、Library Validation。
- 影响范围：
  - 浏览器等下载到非 Downloads 目录的 `.dmg`/`.zip`/`.pkg` 可能触发 Gatekeeper 报“已损坏”；
  - 依赖真实签名/公证的 Sparkle/Squirrel 更新、App Store 收据/DRM（FairPlay、Apple Music/TV/Books）、部分反篡改/反作弊/license 校验、要求 Library Validation 的插件可能异常；
  - entitlements 未验签，TCC/securityd 无法区分原版与被改过的 App，安全性上不等同真机；
  - 不触发 quarantine 的本地文件、系统 App、无隔离属性的第三方 App 可正常运行。
- 修复思路：
  - 现实方案：保留 Downloads 隔离豁免（已执行）；Downloads 以外或旧文件可 `xattr -dr com.apple.quarantine <路径>`。
  - 彻底方案：在 guest 内实现完整代码签名验签、Developer ID 信任链、amfid/trustd 公证查询、syspolicyd 评估与“仍要打开”交互，成本很高，暂不做。
- 浏览器问题：
  - 换成 IE/Edge 不能绕开。macOS 上 IE 已不存在，Edge/Chrome/Firefox/Safari 下载都会写入 `com.apple.quarantine`；有效的是 Downloads 豁免而非浏览器品牌。

## 八、当前版本与提交汇总

| 提交 | 说明 |
| --- | --- |
| `abc1260` | Merge upstream/main（`215a3b8`） |
| `a489bf8` | App 分享面板「发送到 macOS」→ Mac Downloads |
| `432137b` | kernel: 复用 host IO main port；selector 75 接受 token-only FileVault verify |
| `a49a8e5` | Revert 删除 Downloads quarantine 豁免，恢复 Duo 自有行为 |

- 当前已安装到平板：`0.11.0-duo.1042-190-ga49a8e5`，versionCode 1523。
- APK 路径：`/Users/lianxin/Desktop/iDroidCloud/build/apk/idroid.apk`
- 平板日志读取：
  - `adb -s 192.168.101.207:45051 shell "run-as dev.idroid.panel sh -c 'tail -n 100 files/mac/ikernel.log'"`
- 平板型号/屏幕：OPD2515，macOS 显示分辨率 2520×1680（display id `4630947127336571795`）。

## 九、遗留事项

1. iCloud 重新输入密码后卡转圈的问题尚未定位，需要时可加认证/网络诊断或检查 `accountsd`、`akd` 等进程。
2. 后续合并上游时保留 `kernel/bsd_fs.cpp` 的 Downloads quarantine 豁免，不合并上游删除该行为的改动。
3. `bili_mac.dmg` 的隔离属性已手工清除，重新下载或换文件后走已恢复的 Downloads 豁免即可。
4. 若平板重启或切换网络，无线调试端口可能变化，需要重新确认。
## 十、2026-12-23 上游合并与重新安装

- 上游同步：`upstream/main` 更新到 `2774198`（`v0.12.0-39-g2774198`，自上次 `215a3b8` 共 52 个提交），合并提交为 `31d039c`（Merge remote-tracking branch 'upstream/main' into duo）。
- 主要改动：新增 tvOS / HomeView / CarPlay 支持、Settings M3E UI、多语言、IOKit main port 全局复用、APFS 容器空间信息、Mach/BSD/GPU/音频等修复。
- 冲突处理：
  - 采用上游 `ExternalDisplay` 统一实现、上游 `io_main_port` 和 HomeView/tvOS 设备分支；
  - 保留 Duo 的 `DUO` 设备与双屏/旋转/折叠屏逻辑、`Send to macOS`、AppleKeyStore selector 75 修复、Downloads quarantine 豁免。
- 编译安装：重新编译 `ikernel`、`fwprep` 和 APK，版本 `0.12.0-78-g31d039c`（versionCode 1576），已安装并在 OPPO Pad（OPD2515）前台运行。
- APK 路径：`/Users/lianxin/Desktop/iDroidCloud/build/apk/idroid.apk`
- ADB：USB `25aecedb` 安装完成后已切回无线调试，当前无线地址 `192.168.101.207:5555`。
- 作者：老梁&AI

## 十一、2026-12-23 iPad 右边缘回主屏开关

- 提交 `1b073b7`：把“右边缘返回手势回到主屏幕”开关开放给 iPad，默认开启；关闭时与 iPhone 一样把右边缘滑动交给 guest。
- 版本 `0.12.0-79-g1b073b7`（versionCode 1577），已通过无线 ADB 安装。
- 作者：老梁&AI

## 十二、2026-12-23 iPad 右边缘左滑回主屏排查与正式修复

### 现象与对比
- 现象：OPPO Pad Mini（OPD2515）上 iPadOS guest 中，从右边缘中部向左滑能看到 ColorOS 返回预预览箭头，但松手后 iPadOS 不回主屏；三星 Fold4 和 OPPO Find N5 上相同操作正常。
- 对照条件已统一：三台均为 iPadOS guest（`files/device` = `iPad14,1`，Device.PAD），OPPO Pad Mini 已转为竖屏 `ROTATION_0`；Find N5 与 Pad Mini 均为 ColorOS 17。

### 关键日志对比
- Find N5（正常）：
  - `CoreBackPreview: startBackNavigation ... mIsAnimationCallback=true`
  - 应用进程：`onBackStarted edge=1 ...` → `onBackInvoked wasFollowing=false wasFromEdge=false showsIos=true` → `backWithoutGesture` → `PanelView.home ... send USAGE_HOME`
- OPPO Pad Mini（异常）：
  - `CoreBackPreview: startBackNavigation ... mIsAnimationCallback=false`
  - `WindowOnBackDispatcher: predictive settings is disabled for ApplicationInfo{dev.idroid.panel}`
  - 系统走旧版 `KEYCODE_BACK` 路径；应用 `backUnseen()` 中 `panel.takenEdge()` 为 `EDGE_NONE`，且无返回键，原逻辑直接忽略，导致无反应。

### 根因
- 不是 iPadOS 不响应 Home，也不是 HID Home 链路问题：同版 APK 在两台设备直接触发 `panel.home()` 均能通过 `USAGE_HOME` 回 iPadOS 桌面。
- ColorOS 17 在平板（`ro.build.characteristics=tablet`）上禁用了该应用的预测返回回调（animation callback），将右边缘手势降级为不带边缘信息的旧版 Back；手机（Find N5 / Fold4）正常走预测返回回调。

### 修复
- 文件：`app/src/dev/idroid/panel/MainActivity.java` 的 `backUnseen()`。
- 为 `Device.PAD` 增加旧版返回兜底：当边缘未知（`EDGE_NONE`）且没有返回键时，直接执行 `backWithoutGesture()` → `panel.home()`；手机及正常预测返回路径不受影响。
- 保留此前移除 OPPO Pad 右上角灰色放大按钮的改动；之前单独为 iPad 尝试的右边缘预测回调改动已回退。
- 合并提交：
  - `0b1a044` app: route tablet legacy Back to Home for iPad guest
  - `6c493a0` app: clean up back diagnostics

### 验证与产物
- 正式版本：`0.12.0-86-g6c493a0`，versionCode `1584`。
- 已安装到 OPPO Pad Mini（无线 `192.168.101.207:5555`）和 OPPO Find N5（USB `bd0cabca`）。
- 用户确认 Pad Mini 右边缘左滑回 iPadOS 桌面已正常。
- APK 路径：`/Users/lianxin/Desktop/iDroidCloud/build/apk/idroid.apk`
- 作者：老梁&AI

## 十三、2026-12-23 悬浮 Home / 多任务按钮（iPhone、iPhone Duo、iPad 全支持）

- 需求：屏幕右下角增加半透明小圆按钮；短按回主屏幕，长按松开调出 iOS/iPadOS App 切换器（模拟底部上滑），按住拖动可改变位置并记住。
- 改动：
  - `app/src/dev/idroid/panel/PanelView.java`：新增 `FloatingHomeButton` 覆盖层；所有 iOS 目标（`Device.PHONE`、`Device.DUO`、`Device.PAD`）启用；默认位置为右下角（归一化 `0.95, 0.93`），横竖屏切换时按父容器新宽高重新定位；拖动后的位置保存到 `panel` prefs 的 `pad_home_x` / `pad_home_y`。
  - `app/src/dev/idroid/panel/MainActivity.java`：iPhone / iPhone Duo 也使用 `panel.withZoomButton()` 包装，并兼容 `aboveNavigationBar()` 的导航栏/手势留白容器。
  - `app/src/dev/idroid/panel/SettingsActivity.java`：在「导航与输入」（`settings_cat_controls`）中加入「悬浮主屏幕按钮」开关，默认开启，读写 `panel` prefs 的 `floating_home_button`，实时显示/隐藏按钮；同时加入搜索索引。
  - `app/res/values/strings.xml`、`values-zh`、`values-b+zh+Hant`：补充开关标题与开/关说明。
- 修复细节：`appSwitcher()` 的合成触摸坐标改为按 `quarterTurns` 从视图坐标转换到 guest 竖屏坐标，适配横竖屏旋转。
- 版本：`0.12.0-88-g9c30b56`（versionCode `1586`），提交 `9c30b56`（中间版 `cc027ee` / 1585 先加入 Pad 悬浮按钮并已安装）。
- 安装：已安装到 OPPO Pad Mini（无线 `192.168.101.207:5555`）和 OPPO Find N5（USB `bd0cabca`）；三星 Fold4 当时未连接，待接上后补装。
- 验证：设置页「导航与输入」中已看到「悬浮主屏幕按钮」开关且默认开启；用户已实机测试通过，确认按钮短按回主屏、长按多任务、拖动改位置以及横竖屏切换后右下角定位均正常，反馈“很好用”。
- APK：`/Users/lianxin/Desktop/iDroidCloud/build/apk/idroid.apk`
- 作者：老梁&AI

## 十四、2026-12-23 显示名称改为 Xpple，图标改为微信绿底白色 Apple

- 约束：保留包名 `dev.idroid.panel` 不变，避免清除应用私有 `files/` 中的 iOS 固件数据；无需重新下载/准备固件。
- 改动：
  - `app/AndroidManifest.xml`：`android:label` 由 `iDroid` 改为 `Xpple`。
  - `app/res/values/colors.xml`：`ic_launcher_background` 由 `#000000` 改为 `#07C160`（微信绿）。
  - `app/res/drawable/ic_launcher_foreground.xml`、`ic_launcher_monochrome.xml`：改为居中的白色 Apple 图案（含咬口、果柄、叶片），适配自适应图标安全区。
  - `app/res/values/strings.xml`、`values-zh`、`values-b+zh+Hant`：欢迎页标题/说明中的品牌名改为 Xpple。
  - `tools/gen_logo.py`：同步更新图标生成逻辑，避免以后重新生成时覆盖新图标。
- 版本：`0.12.0-89-g5a7ce0e`（versionCode `1587`），提交 `5a7ce0e`。
- 安装：已通过 USB 覆盖安装到 OPPO Find N5（`bd0cabca`），数据保留；OPPO Pad Mini 无线 ADB 当时未连接，待连上后补装同版。
- APK：`/Users/lianxin/Desktop/iDroidCloud/build/apk/idroid.apk`
- 作者：老梁&AI

## 十五、2026-12-23 Xpple 图标修正、关于页调整与取消自动检查更新

- 图标修正：
  - 绿色底色保持 `#07C160`，中间白色苹果改为右咬口 Apple 轮廓，去除旧机器人上的果柄与小叶子，重画独立叶片并调整居中位置。
  - 同步更新 `app/res/drawable/ic_launcher_foreground.xml`、`ic_launcher_monochrome.xml` 与 `tools/gen_logo.py`。
- 关于与更新页面：
  - 顶部图标使用新的 Xpple 图标；硬编码文字 `iDroid` 改为 `@string/app_name`（Xpple）。
  - 在「网站」上方新增「移植与适配」行，内容为「老梁和AI们」；并加入搜索索引。
  - 关于页正文、固件声明、商标声明中的品牌名同步改为 Xpple。
- 自动检查更新：
  - 删除 `MainActivity` 与 `SetupActivity` 启动时调用的 `UpdateCheck.onLaunch(this)`。
  - 移除 `UpdateCheck` 中启动自动检查、暂缓/跳过版本等逻辑；保留设置页「检查更新」手动入口与弹窗下载。
- 版本：`0.12.0-90-gf61e52f`（versionCode `1588`），提交 `f61e52f`。
- 安装：已通过 USB 覆盖安装到 OPPO Find N5（`bd0cabca`）；OPPO Pad Mini 无线 ADB 当时未连接，待连上后补装。
- APK：`/Users/lianxin/Desktop/iDroidCloud/build/apk/idroid.apk`
- 作者：老梁&AI

## 十六、2026-12-23 调整关于与更新页面顺序

- 页面顺序改为：顶部图标/名称/版本 → Xpple 介绍（`about_body`）→ 移植与适配、网站、源代码、所有版本、开源许可 → 检查更新、接收测试版及说明 → 固件与商标声明。
- 版本：`0.12.0-91-ga98f015`（versionCode `1589`），提交 `a98f015`。
- 安装：已通过 USB 覆盖安装到 OPPO Find N5（`bd0cabca`）与 OPPO Pad Mini（USB `25aecedb`，型号 OPD2515）；Pad Mini 已确认版本 `0.12.0-91-ga98f015`。
- APK：`/Users/lianxin/Desktop/iDroidCloud/build/apk/idroid.apk`
- 作者：老梁&AI

## 十七、2026-12-23 推送 Xpple 到 GitHub 与全新 clone 构建验证

- GitHub：公开仓库 `https://github.com/Kent-Paw/Xpple`，`main` 分支同步 Xpple 代码、README 版权致谢与测试设备列表；关于与更新页的「源代码」「所有版本」改为 `github.com/Kent-Paw/Xpple`。
- 新克隆验证：在 `test/` 重新 clone 仓库，按 `scripts/gpu-sources.sh` 拉取锁定版本的上游 GPU 源码，并重新构建 ikernel、GPU 库/bundle/gpu-host、Turnip 驱动、guest 组件与 APK。
- 修复记录：
  - `scripts/build-gpu.sh` / `scripts/build-installer.sh`：macOS 上 codesign 前清理扩展属性（`xattr -cr`），避免 `resource fork / FinderInfo detritus not allowed`。
  - `docs/building.md`：补齐 `build-duo-pose.sh` 与完整 guest 构建步骤，并补充本地调试签名 keystore 复用说明。
- 测试安装：全新构建的 `0.12.0-95-test`（versionCode `1593`）已安装到 OPPO Find N5（`bd0cabca`）与 OPPO Pad Mini（`25aecedb`），保留原应用数据；Find N5 已确认进入 iPadOS 桌面，GPU host 约 60 fps。
- 作者：老梁&AI
