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
| 写满到 ENOSPC | | | |
| 删一半 | | | |
| 再写同样多 | | | |
| 卸载后重挂 | | | 数据是否还在 |

## 掉电测试

- 脚本：`02-code/littlefs-demo/`（待写）
- 方法：写文件 → `kill -9` 掉 FUSE 进程 → 重新挂载 → 校验
- 100 次结果：丢失 __ 次 / 损坏 __ 次 / 需要 fsck __ 次

## 为什么掉电后不用 fsck

（自己的话，写完再对照 `DESIGN.md`）

## 验收自检

- [ ] 能解释 littlefs 为什么掉电后不需要 fsck
- [ ] 能说清 COW、原子 rename、CRC 各自防的是什么
