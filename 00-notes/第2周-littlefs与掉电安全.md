# 第 2 周：littlefs 与掉电安全

## 环境与镜像参数

| 项 | 值 |
|---|---|
| lfs 工具 | `02-code/littlefs-fuse/lfs`（FUSE 2） |
| 镜像 | `02-code/littlefs-demo/flash.img`，2 MiB |
| 几何 | block_size 512 B × 4096 块（littlefs-fuse 默认 `prog_size=block_size`，**不是真实 NOR 的 4K/256**） |
| 挂载点 | `02-code/littlefs-demo/lfs-mnt` |
| 挂载命令 | `../littlefs-fuse/lfs -b=512 --block_count=4096 flash.img lfs-mnt` |

## 已跑通（2026-12-15）

- `--format` 成功，`mount | grep lfs-mnt` 显示 `type fuse.lfs`
- 写入 `hi.txt` → 读回 `hi` → `fusermount -u` 成功
- 结论：WSL2 上 FUSE 可用，不需要退 `emubd`

## 过程记录

- 2026-12-16 手工粘贴循环时 `$i` 被敲成 `f&i`，`&` 截断命令 → 写满只成了一个文件 `f`，`i` 为空 → 删一半实际删了 0 个 → 再写直接 ENOSPC，最后 450 个文件占满镜像。
- 改为脚本 `02-code/littlefs-demo/fill_test.sh`，每次从重建镜像开始，避免粘贴出错。

## 写满 / 删除 / 再写

| 步骤 | 文件数 | `df -h lfs-mnt` | 结果 |
|---|---|---|---|
| 写满到 ENOSPC | `wrote=447`，`files=448`（多一个半截的 f447） | 2.0M / 2.0M，100% | 符合预期 |
| 删一半 | 225 | 1.1M 已用，51% | 空间释放约一半 |
| 再写同样多 | `rewrote=222` | 2.0M，100% | 能写回 |
| 卸载后重挂 | 448 | 2.0M，100% | 数据都在 |

原始日志：`03-tests/week2-fill.log`（不入库）

## 掉电测试

- 脚本：`02-code/littlefs-demo/powerloss_test.sh`
- 方法：每次从干净镜像开始 → 后台连续写 4 KB 文件 → 随机时刻 `kill -9` FUSE 进程 → 重新挂载 → 校验已关闭文件的 md5
- 100 次结果：**丢失 0 次 / 损坏 0 次 / 挂载失败 0 次**
  - 每次 kill 前已写完并关闭的文件合计 1437 个，全部可读且 md5 一致
  - 4 轮在写完第一个文件前就被 kill，`committed=0`，无数据可校验，属正常
  - 单轮最多写完 57 个文件
- 原始数据：`03-tests/week2-powerloss.csv`（不入库）
- 备注：kill 后写入方会出现 `Transport endpoint is not connected` / `Software caused connection abort`，这是连接被掐断的正常现象，不是失败

## 为什么掉电后不用 fsck

（对照 `02-code/littlefs-fuse/littlefs/DESIGN.md`）

**一句话**：littlefs 不靠“坏了再修”，而是保证磁盘上始终保留一个可回退的完整提交，用户可见状态始终对应某个完整提交。掉电后挂载只需选择最后一个有效提交；没有 FAT 那种需要全盘对账的中间态。

- **FAT 为什么需要 fsck**：FAT 链、目录项和空闲簇是分散的全局结构，更新时原地改写；掉电可能留下“簇已分配但没有目录指向”“两个目录项指向同一簇”等状态，必须全盘扫描重建。
- **littlefs 怎么避免这种中间态**：
  - 元数据用 **metadata pair（两个块）**：新提交追加到日志，或压缩到另一个块，不原地覆盖唯一有效副本；每个 commit 末尾有 CRC，块头有 revision。掉电后只认 CRC 正确、revision 最新的完整提交，写到一半的 commit 因 CRC 不通过被忽略，退回上一个有效提交。
  - 文件数据用 **COW**：先写新数据块，最后通过元数据提交切换文件指针；提交前旧数据仍有效。提交未完成时新块只是孤儿，旧文件仍可读。
  - 文件和目录操作在元数据 commit 点原子生效；跨目录 rename 这类跨 metadata pair 的操作，用 global state 记录“正在移动”，掉电后恢复时据此收尾，避免用户同时看到两个文件名。
- 因此用户可见状态只有两种：新提交未完成 → 回旧状态；新提交已完成 → 用新状态。挂载时仍会做 CRC 校验、选择有效 revision、处理孤儿块和未完成的 move，但这是内建的局部恢复，不是独立 fsck。
- **掉电安全 ≠ 不丢最后一次写**：尚未同步（sync）或关闭（close）的操作可以整体消失、回到上一个提交，但不会留下半更新的文件系统。

### COW、原子 rename、CRC 各自防什么

| 机制 | 防什么 | 不负责什么 |
|---|---|---|
| **COW** | 防原地覆盖把最后一份旧数据写坏：新数据写新块，旧块保留到提交时切换引用。 | 本身不判断哪份最新、哪份完整，也不保证目录操作全有或全无；需要 CRC、revision 和 commit 配合。 |
| **原子 rename** | 防命名空间“改一半”：用户看到旧文件或完整的新文件，不会新旧并存或两者都不在。 | 不保证数据已落盘（先 `lfs_file_sync()` 或 close），也不等于多步事务，不防内容损坏。 |
| **CRC** | 防写了一半或位翻转的**元数据提交**被当成有效，使挂载忽略它并退回旧提交。 | 只检错不纠错；主要保护 metadata commit，不等于每个文件数据块都有端到端校验。两份都坏时仍会失败。 |

三者配合：COW 留旧副本，CRC 和 revision 选出完整的最新提交，commit 负责一次切换引用；rename 只是使用这个原子切换的一个操作。littlefs 不是纯 COW：文件数据是 COW，元数据是“双块日志式 metadata pair”。

测试边界：`kill -9` FUSE 更接近进程崩溃，不等价于硬件瞬间掉电；真实掉电还需在块设备/缓存层验证未刷盘写。

## 验收自检

- [ ] 能解释 littlefs 为什么掉电后不需要 fsck
- [ ] 能说清 COW、原子 rename、CRC 各自防的是什么
