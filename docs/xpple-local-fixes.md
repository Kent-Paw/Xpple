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