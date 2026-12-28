# Xpple 本地修复记录

Author: 老梁&AI

这份记录跟踪 Xpple 相对 `tiann/iDroid` 上游 main 额外保留的本地修复。每次合并上游代码前先看这里；如果上游已经正式合并同类修复，核对后改用上游提交，避免丢失或重复应用。

## 新 Data 卷 iPadOS 卡白苹果：`securityd` 每 10 秒 `exit(1)`

- **状态**：本地已修复并验证；上游修复 PR [#5446](https://github.com/tiann/iDroid/pull/5446) 仍为 open（截至 2026-12-28）。
- **本地提交**：`8ed2826` (`kernel/kevent: report NOTE_LINK only when link count changes`)
- **上游根因提交**：PR [#5385](https://github.com/tiann/iDroid/pull/5385) 引入的 `EVFILT_VNODE` 事件映射。
- **触发条件**：全新 iOS/iPadOS Data 卷首次启动。已有 Data 卷通常不触发，因为 `keychain-2.db` 已经存在，`securityd` 不会新建数据库后再 `chmod`。
- **症状**：画面停在白苹果；`securityd` 每次启动约 0.1 秒即 `exit(1)`，约每 10 秒重试；`cloudd`、`PerfPowerServices` 等随后失败；`/private/var/Keychains/` 出现 `keychain-2.db-iscorrupt`，corruption log 记录 `origin=migrationFailure`、`sqliteErrmsg=disk I/O error`、`BEGIN EXCLUSIVE` 失败。
- **原因**：`kernel/kevent.cpp` 把任何 `IN_ATTRIB`（包括 `chmod`、`chown`、时间戳、xattr 变化）都映射成 `NOTE_ATTRIB | NOTE_LINK`。SQLite 监视数据库时收到 `NOTE_LINK` 会认为文件被硬链接篡改，于是把刚创建的 `keychain-2.db` 标记为损坏；`securityd` 删除数据库并退出。`PerfPowerServices` 的 `CurrentPowerlog.PLSQL` 同样会触发。
- **修复**：`EVFILT_VNODE` 记录被监视文件上次的链接数 `vnode_links`，只有链接数变化时才发 `NOTE_LINK`；链接数降到 0 时补发 `NOTE_DELETE | NOTE_LINK`。`IN_ATTRIB` 事件本身只产生 `NOTE_ATTRIB`，并为删除监听补上 `NOTE_ATTRIB` 的 inotify mask。上游 PR 同时增加 `tests/host/keventvnodetest.cpp`。
- **合并提醒**：不要重新接受 `if (mask & IN_ATTRIB) notes |= NOTE_ATTRIB | NOTE_LINK;` 这种映射。上游正式合并 #5446 后，优先采用上游实现并保留测试。
- **验证**：APK `0.12.0-105-upstream-84f5bd0`（versionCode 1604）安装到红魔 10 Pro+（NX789J），全新 iPad14,1 / 24B156 Data 卷可正常进入 iPadOS 主屏；`keychain-2.db` 保持健康，`securityd` 不再退出。