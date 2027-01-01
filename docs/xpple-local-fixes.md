# Xpple 本地修复记录

Author: 老梁&AI

这份记录跟踪 Xpple 相对 `tiann/iDroid` 上游 main 额外保留的本地修复。每次合并上游代码前先看这里；如果上游已经正式合并同类修复，核对后改用上游提交，避免丢失或重复应用。

## 新 Data 卷 iPadOS 卡白苹果：`securityd` 每 10 秒 `exit(1)`

- **状态**：上游已合并 PR [#5446](https://github.com/tiann/iDroid/pull/5446)（提交 `57da992`，2026-12-29 同步上游 `e4d1fbb` 时确认）；`kernel/kevent.cpp` 与 `tests/host/keventvnodetest.cpp` 现已与上游一致。
- **本地提交**：`8ed2826` (`kernel/kevent: report NOTE_LINK only when link count changes`)；同步后采用上游 `57da992` 的正式实现（与本地修复等价）。
- **上游根因提交**：PR [#5385](https://github.com/tiann/iDroid/pull/5385) 引入的 `EVFILT_VNODE` 事件映射。
- **触发条件**：全新 iOS/iPadOS Data 卷首次启动。已有 Data 卷通常不触发，因为 `keychain-2.db` 已经存在，`securityd` 不会新建数据库后再 `chmod`。
- **症状**：画面停在白苹果；`securityd` 每次启动约 0.1 秒即 `exit(1)`，约每 10 秒重试；`cloudd`、`PerfPowerServices` 等随后失败；`/private/var/Keychains/` 出现 `keychain-2.db-iscorrupt`，corruption log 记录 `origin=migrationFailure`、`sqliteErrmsg=disk I/O error`、`BEGIN EXCLUSIVE` 失败。
- **原因**：`kernel/kevent.cpp` 把任何 `IN_ATTRIB`（包括 `chmod`、`chown`、时间戳、xattr 变化）都映射成 `NOTE_ATTRIB | NOTE_LINK`。SQLite 监视数据库时收到 `NOTE_LINK` 会认为文件被硬链接篡改，于是把刚创建的 `keychain-2.db` 标记为损坏；`securityd` 删除数据库并退出。`PerfPowerServices` 的 `CurrentPowerlog.PLSQL` 同样会触发。
- **修复**：`EVFILT_VNODE` 记录被监视文件上次的链接数 `vnode_links`，只有链接数变化时才发 `NOTE_LINK`；链接数降到 0 时补发 `NOTE_DELETE | NOTE_LINK`。`IN_ATTRIB` 事件本身只产生 `NOTE_ATTRIB`，并为删除监听补上 `NOTE_ATTRIB` 的 inotify mask。上游 PR 同时增加 `tests/host/keventvnodetest.cpp`。
- **合并提醒**：不要重新接受 `if (mask & IN_ATTRIB) notes |= NOTE_ATTRIB | NOTE_LINK;` 这种映射。上游已正式合并 #5446，后续合并保持采用上游实现和 `tests/host/keventvnodetest.cpp`。
- **验证**：APK `0.12.0-105-upstream-84f5bd0`（versionCode 1604）安装到红魔 10 Pro+（NX789J），全新 iPad14,1 / 24B156 Data 卷可正常进入 iPadOS 主屏；`keychain-2.db` 保持健康，`securityd` 不再退出。

## 红魔 10 Pro+ 主屏图标花屏：设备侧旁路加载 OPPO Adreno 驱动

- **状态**：设备侧本地规避已验证（2026-12-28），**不涉及仓库代码改动**；未修改红魔系统分区，也没有提交厂商驱动二进制。
- **症状**：红魔 10 Pro+（NX789J，Android 16，Adreno 830）上，无论 iPhone 还是 iPadOS 固件，主屏部分 App 图标渲染成彩色块状花屏（如「无边记」「提示」、FaceTime 等）；每次清空重建 `IconsCache` 后花屏的图标会变化。同一颗 Adreno 830 的 OPPO Find N5（PKH110，Android 17）未出现该问题。日志中可见 `os_fault_with_payload ... Flattened representation is seemingly a fully transparent image`，问题发生在图标 flatten/离屏渲染路径。
- **原因排查**：两机同为 Adreno 830，但 OEM 驱动栈版本不同：红魔 OpenGL ES `V@0800.72`、Vulkan driverInfo 编译版本 `E031.47.18.49`（驱动日期 2026-02-12）；OPPO Find N5 OpenGL ES `V@0800.80.1`、编译版本 `E031.47.18.56`（驱动日期 2026-09-28）。目前确认换用 OPPO 驱动后花屏消失，具体驱动内部触发点未继续深挖。
- **设备侧规避方案**（不改系统 `/vendor`、无需 root）：
  1. 从 OPPO Find N5 的 `/vendor/lib64` 复制 `vulkan.adreno.so`、`libgsl.so`、`libllvm-glnext.so`、`libadreno_utils.so`、`libllvm-qcom.so` 到红魔 app 私有目录 `/data/user/0/dev.idroid.panel/files/pad/gpu-oppo/`。
  2. 在红魔的三份 `files/gpu-host.args`（`files/gpu-host.args`、`files/pad/gpu-host.args` 与 `files/mac/gpu-host.args`）写入：
     ```
     --driver
     /data/user/0/dev.idroid.panel/files/pad/gpu-oppo
     --env
     IDROID_VULKAN_DRIVER_NAME=vulkan.adreno.so
     ```
  3. 将两套固件的 `com.apple.IconsCache` 备份为 `com.apple.IconsCache.bak-before-oppo-driver`，重启应用让图标缓存重新生成。
  4. `gpu-host` 日志确认加载 `libidroid_vulkan: the driver .../gpu-oppo/vulkan.adreno.so`；子进程 `/proc/<pid>/maps` 确认加载了该目录下的 `vulkan.adreno.so`、`libgsl.so`、`libllvm-glnext.so`、`libadreno_utils.so`（系统 `/vendor/lib64` 的部分依赖库仍会被框架侧加载）。
- **验证**：红魔上 iPhone 固件和 iPadOS（`files/device=iPad14,1`，iPad14,1 / 24B156）主屏图标均不再花屏，FaceTime、文件、提醒事项、地图、家庭、相机、App Store、图书、游戏、TV、设置等图标显示正常。
- **macOS 同源问题**：红魔 macOS（MacBookAir10,1）使用系统驱动时，登录后 WindowServer 停止提交画面（`files/mac/gpu-host.log` 的 `reims-vgpu: passes over 60.0 s` 恒为 0，菜单栏时钟停在启动时间），表现为触摸无反应、触屏模拟鼠标点击无反应，手机旋转后 `idroid-mac-rotation` 请求已写入但 `idroid-mac-rotation-applied` 不更新，桌面不旋转且分辨率不变。给 `files/mac/gpu-host.args` 写入同样的 OPPO 驱动参数并重启后，桌面持续刷新；直接触摸模式（`mac_touch_mouse=false`）和触屏模拟鼠标模式（`mac_touch_mouse=true`）均可点击 Finder 等界面；强制切换横竖屏验证 `idroid-mac-rotation` 请求 0°/270° 能应用到 `idroid-mac-rotation-applied`，画面在 1216x2688 与 2688x1216 间切换并保持正向。因此这三个症状不是触摸/旋转代码失效，而是系统 Adreno 驱动导致 macOS WindowServer 停摆的下游表现；`files/mac/gpu-host.args` 应保留。
- **限制与回退**：OPPO 驱动属于厂商闭源文件，不能提交到仓库或重新分发；跨 OEM/跨 Android 版本组合只作为红魔本机实验性规避，存在其他兼容性风险。需要恢复系统驱动时，删除三份 `gpu-host.args` 并重启应用即可；旧图标缓存备份可保留或恢复。
## Adreno（OPPO Pad Mini）Metal 翻译兼容：打包 10-bit 格式、imageblock 长度与无格式存储纹理

- **状态**：本地修复，已包含在 `gpu/patches/metal2vulkan/Support-iOS-packed-10-bit-formats-and-formatless-sto.patch`；对应 `work/src/metal2vulkan` 提交 `098093a`（2026-12-30 同步上游 pin `9d1c797` 后以 `ca82dd01` 重放）。
- **症状**：OPPO Pad Mini（OPD2515，Android 16 / API 37，Adreno）启动 iPadOS 27.2.1 时，`gpu-host.log` 出现相机渲染管线拒绝：
  - `fragmentTransformYUV` 的格式 `546`（`RGB10_XR_sRGB` 的打包双胞胎）报 `NotImplemented(Format)`；
  - imageblock 像素格式 `588`/`589` 报 `imageblockSampleLength` 无法计算；
  - 相机 compute kernel `rwppCornerResponseShort` 报 `NeedsInput(StorageTextureFormat { stage: Kernel, class: Texture, index: 1 })`。
- **修复**：
  1. `ycbcr_convert.rs` 的 `YCbCrCodes::of` 增加 `(Codes, 10, true) => YCbCrOutput::Codes`，把 iOS 独有的 `RGB10_*_2P_PACKED` 双胞胎按解包 10-bit codes 处理，`fragmentTransformYUV` 管线可正常创建。
  2. `metal/format/mod.rs` 的 `color_record` 将 `R10UnormPACKED => R16Float`、`RG10UnormPACKED => RG16Float` 后再计算 block 大小，使格式 `588` 的 `imageblockSampleLength` 为 2 字节、`589` 为 4 字节。
  3. 运行时在设备缺少 storage access-without-format 时，对需要格式的存储纹理槽位用 `RGBA32Float/Uint/Sint` 依次试探 `kernel_inputs_read` 与函数 lowering，把成功覆盖的槽位记录到 `Compiled::storage_inputs`，dispatch 时再按实际绑定纹理的格式生成 variant（`pipeline.rs`、`encoder.rs`）。
- **验证**：APK `0.12.0-110-gpu-storage-probe`（versionCode 1609）安装到 OPPO Pad Mini；日志中 `546`/`588`/`589` 拒绝与 `fragmentTransformYUV` 报错全部消失，`rwppCornerResponseShort` 的 `StorageTextureFormat` 拒绝消失。
- **仍存在的限制**：`rwppCornerResponseShort` 随后被翻译器以 `Imageblocks` 功能 `NotImplemented, cause SliceWrite` 拒绝，相机该 compute 管线仍未创建；这是 imageblock 切片写入支持问题，与上面三类格式问题无关。

## Android 隐藏 API 豁免与 OPPO Wi-Fi 扫描节流

- **状态**：本地修复（`app/src/dev/idroid/panel/HiddenApis.java`、`IdroidApp.java`、`WifiLink.java`、`SetupActivity.java`），已包含在 versionCode 1609 APK。
- **症状**：OPPO 平板启动日志出现 `HostPrivilege ... IWifiManager ... using linking: denied` 等隐藏 API 拒绝，以及 `OplusWifiLimitScanForApp` / `WifiService: Failed to start scan` 约每 6 秒一次的扫描节流日志。
- **修复**：
  1. 新增 `HiddenApis.unlock()`，在 `IdroidApp.onCreate()` 中、`HostPrivilege.init(this)` 之前调用 `HiddenApiBypass.addHiddenApiExemptions("L")`，覆盖链接隐藏 API 的类加载。
  2. `WifiLink` 限制主动 `startScan()` 最短间隔 30 秒，不再因 `startScan()` 返回 `false` 清 gate 或立刻重试；缓存扫描结果仍可返回；`SecurityException` 继续走 `scanGate.onDenied` 路径。
  3. `SetupActivity.firmware()` 对 `ConnectivityManager.isActiveNetworkMetered()` 捕获 `SecurityException`，避免 OEM 未授予 `ACCESS_NETWORK_STATE` 时固件页崩溃。
- **验证**：安装 1609 后重新启动 iPadOS 进入主屏，logcat 中未再出现 `hiddenapi ... denied`、`OplusWifiLimitScanForApp`、`Failed to start scan` 或 `scan request is throttled`。
- **安装注意**：OPPO 上必须用 `adb install -r --no-streaming` 保留 `files/pad` 数据；流式安装曾触发安装器清理应用数据。


## 2026-12-30 同步上游 `69c19c9c`

- **同步范围**：从上游 `e4d1fbb` 合并到 `69c19c9c`（53 个提交），主要包括 visionOS 27.2.1 设备支持、GPU 同步到 `reims-vgpu 54088c0` / `metal2vulkan 9d1c797`（PanVK / 低内存 / 60Hz / metal2vulkan 系列更新）、app 手机显示默认 Auto 与中低端 2×/60Hz、Mac 鼠标/触控板/键盘输入修复、kernel BSD/kevent/ACL/sandbox/swap/YCbCr WiFi 修复、fwprep 固件保留/xattr/mode/vision、installer 安全修复等。
- **合并时保留的 Xpple 本地逻辑**：
  - macOS 运行时旋转：`MacRotation.java`、`MainActivity.syncGuestDisplay` 的 `FULL_SENSOR` + `syncMacRotation()`、`PanelView` 的 `displayQuarterTurns`/`macQuarterTurns`、`Device.macPanelGeometry` 按当前显示尺寸；不采用上游静态 `MacOrientation` 设置。
  - `Device.listed()` 保留 `DUO` 并加入上游 `VISION`；`Gpu.java` SYSTEM 条件包含 `PHONE/DUO/PAD/VISION`；`GuestFiles.registry` 保留 `Device.DUO` 环境变量逻辑。
  - `kernel/iokit.cpp` swap blank 逻辑保留 `if (swap.display != g_active_display) continue;` 后再处理 `g_shared_front`。
  - `tools/fwprep/cache.go` 同时保留 `duoCodePatches` 与上游 `visionCodePatches`；`install.go` 保留 Xpple `firmwareSet` 的 `exclaveOSImage/exclaveOSSize` 字段；`registry.go` 保留 `iPhone19,4` duo fills 和 `Device.DUO` 双 shim 逻辑。
  - GPU 补丁 `Support-iOS-packed-10-bit-formats-and-formatless-sto.patch` 追加到上游 `metal2vulkan` series 末尾，并按上游 `9d1c797` 新编译架构重接：`pipeline.rs` 的 provisional storage format 探测与 `Compiled::storage_inputs`，`encoder.rs` 按实际纹理格式向 `Aliases`/`SlotForm` 注入 `AliasForm::Choice` 并在 `lowered` 中参与 variant 选择。
- **移除过时测试**：删除 Xpple 自有 `tools/fwprep/mac_quarantine_agent_test.go`。上游 `macCoreAgents` 处理策略已改为保留 core agent 的 `RunAtLoad`，`com.apple.coreservices.uiagent` 仍保留在 `macCoreAgents` 中，原测试断言“必须去掉 RunAtLoad”已与当前行为不符；`bash tools/fwprep/with-apfs.sh test ./...` 全部通过。

## 2027-01-01 同步上游 `bf683c6f`（v0.15.1）

- **同步范围**：从上游 `69c19c9c` 合并到 `bf683c6f`（v0.15.1，298 个提交），主要包括：
  - UI 全面改为 Kotlin + Jetpack Compose：新增 `SettingsActivity.kt`、`SetupActivity.kt`、`SettingsPage.kt`、`DisplayPage.kt`、`ControlsPage.kt`、`MacDesktopPage.kt`、`AboutPage.kt`、`HardwarePage.kt` 等，删除旧 Java `SettingsActivity.java`/`SetupActivity.java`；
  - GPU 新增 11 个 `metal2vulkan` 补丁与 3 个 `reims-vgpu` 补丁（有序输入/反馈回路回退、scissor 裁剪、Mali/PowerVR/Adreno 修复等），`gpu/sources.lock` pin 不变（`reims-vgpu 54088c08`、`metal2vulkan 9d1c797`）；
  - kernel 增加 LSE 原子指令模拟、`IOMobileFramebuffer` 虚拟 framebuffer 与 AppleTV selector 23/79/57、`corecrypto_trap`、`plain_forms` 等；
  - app 增加 6GB RAM 门槛、启动时更新检查（Xpple 关闭启动自动检查，仅保留设置页手动检查）。
- **合并时保留的 Xpple 本地逻辑**：
  - macOS 运行时旋转：`MacRotation`、`MainActivity.syncGuestDisplay` 的 `FULL_SENSOR`、`PanelView.macQuarterTurns()` 与 `Device.macLocalDisplayMetrics/macPanelGeometry`；不采用上游静态 `Device.MacOrientation`，`DisplayPage` 不提供静态方向设置。
  - MacDesktop 自定义分辨率上限保持 `5120×3840`，并保留 Xpple 的渲染模式设置（`settings_render_mode`）。
  - 保留 DUO/PAD 支持：`Device.DUO` 双屏、外屏满屏/内屏固定横屏、`PAD_DISPLAY_ZOOM` 1.0×–1.4×、手机拉伸填充、浮动 Home 开关。
  - 保留内存信息页（`MemoryPage.kt`，从旧 Java 页面移植到 Compose，显示系统内存、ZRAM、ION、macOS 虚拟机、Top 进程、GPU 帧时间与缓存峰值）。
  - `GuestFiles.java` 保留 DUO 环境变量逻辑；`MacMenuBar.java`/`PanelView.java` 保留 Xpple 旋转坐标换算、Send-to-Mac、悬浮菜单与触控缩放/滚动逻辑。
  - `kernel/iokit.cpp` 保留 Xpple `d->main` 多显示逻辑；`kernel/isa_compat.cpp/.h` 保留 Xpple `g_pauth_lr/g_cpa/g_cssc/g_wfxt` 与 `stubs_needed()`；`kernel/loader.cpp` 保留 `dyld_shared_cache_arm64e`/`dyld_shared_cache_arm64e_x1` 两个缓存名。
  - `tools/fwprep/registry.go` 保留 `iPhone19,4` DUO 双 shim（`disp0` 主 / `dispsec` 副、UUID、尺寸、touchscreen UUID、drop `dispsext0` 与 `dart-dispext0`）；`tools/fwprep/cache.go` 缓存补丁版本更新为 `phone-18`。
  - GPU 补丁 `Support-iOS-packed-10-bit-formats-and-formatless-sto.patch` 继续追加在 `gpu/patches/metal2vulkan/series` 末尾；`metal2vulkan` 129 个补丁、`reims-vgpu` 73 个补丁已按新 series 重放并保存。
- **新 UI 适配**：`SetupPictures.kt` 补上 `Device.DUO` 轮廓分支；`AboutPage` 标题/源码链接指向 `Kent-Paw/Xpple`；`SetupActivity.kt` 删除启动自动 `UpdateCheck.onLaunch` 调用。
- **验证**：Kotlin `:app:compileReleaseKotlin` 通过；`bash tools/fwprep/with-apfs.sh test ./...` 全部通过（fwprep、aea、lzraven）；`scripts/build.sh`、`scripts/build-fwprep.sh`、`scripts/build-gpu.sh lib host bundle`、`scripts/build-hooks.sh`、`scripts/build-installer.sh` 均构建成功。
