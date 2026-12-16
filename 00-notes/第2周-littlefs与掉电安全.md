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

（自己的话，写完再对照 `DESIGN.md`）

## 验收自检

- [ ] 能解释 littlefs 为什么掉电后不需要 fsck
- [ ] 能说清 COW、原子 rename、CRC 各自防的是什么
