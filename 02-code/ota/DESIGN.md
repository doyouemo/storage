# 分区表与 A/B OTA — 设计稿（第 4 周）

状态：**设计已确认（2026-12-28，按推荐默认）**；flash/测试框架/头文件已建，`ota.c` 待实现。

## 1. 目标与验收

- 固件有两个槽 A/B：A 在跑时，把新固件写到 B；校验通过后设"试运行"标志；重启后尝试启动 B；B 自检通过 **confirm** 后转正；B 校验失败或试运行次数超限则自动回滚到 A。
- 升级过程中**任意时刻断电**，重启后必须能进入可用系统（至少 A 仍然可启动）。
- 分区表固定偏移，**每个分区的内容都带 CRC**。
- 验收：能画出状态机（A 运行 → 升级中 → 试运行 → 确认/回滚）。

## 2. 介质模型

沿用第 3 周的 NOR 语义（写只能 1→0，擦整扇区 0xFF，文件模拟）。

| 参数 | 值 |
|---|---|
| 镜像文件 | `ota.img`，48 KB（12 个 4 KB 扇区） |
| 扇区（最小擦除单位） | 4096 B |
| 页（编程单位） | 256 B |

## 3. 分区布局

| 分区 | 偏移 | 大小 | 用途 |
|---|---:|---:|---|
| `boot` | 0x0000 | 4 KB | 引导程序描述（magic + version + CRC；不参与 OTA） |
| `env` | 0x1000 | 8 KB | 启动环境，两份 4 KB（env0=0x1000，env1=0x2000）轮换 |
| `A` | 0x3000 | 16 KB | 固件槽 A |
| `B` | 0x7000 | 16 KB | 固件槽 B |
| `data` | 0xB000 | 4 KB | 用户数据，**升级不得碰** |

合计 48 KB，12 个扇区。分区表用固定常量定义（`ota.h`），每个分区自己的内容里带 magic + CRC。

## 4. 固件镜像格式（A / B 槽）

| 偏移 | 大小 | 字段 | 说明 |
|---:|---:|---|---|
| 0 | 4 | `magic` | ASCII `OTA1` |
| 4 | 4 | `version` | u32 LE，单调递增 |
| 8 | 4 | `payload_len` | u32 LE，≤ 16 KB − 16 |
| 12 | 4 | `payload_crc32` | 覆盖 payload |
| 16 | `payload_len` | `payload` | 固件内容 |

校验：magic 正确、`payload_len` 合法、读回 payload 算 CRC == `payload_crc32`。校验不过不许改 env。

## 5. 启动环境（env）格式

每个 env 占 4 KB 扇区，内容只有 24 字节，其余 0xFF：

| 偏移 | 大小 | 字段 | 说明 |
|---:|---:|---|---|
| 0 | 4 | `magic` | ASCII `ENV1` |
| 4 | 4 | `seq` | u32 LE，每次写 env +1；`0xFFFFFFFF` 保留为未写 |
| 8 | 1 | `active` | 已确认可启动的槽：0=A，1=B |
| 9 | 1 | `trial` | 正在试运行的槽：0=A，1=B，`0xFF`=无 |
| 10 | 1 | `boot_count` | trial 已尝试启动次数 |
| 11 | 1 | `max_boot` | 试运行上限（建议 3） |
| 12 | 4 | `reserved` | 0 |
| 16 | 4 | `crc32` | 覆盖 [0, 16) |
| 20 | 4 | `commit` | **最后写**，值 = `seq` |

有效条件：magic、CRC、`seq != 0xFFFFFFFF`、`commit == seq`。两份都有效时取 `seq` 大的；都无效时视为首次上电（active=A、trial=none、boot_count=0，不写 flash）。

env 写协议与第 3 周 KV 相同：擦"非最新有效"的那份 → 写 magic/seq/字段 → 写 CRC → **最后写 commit**；只有 commit 写入是提交点。

## 6. 启动流程（bootloader 模拟）

```c
int ota_boot(int *slot_out);
```

1. 读 env 两份，选有效且 `seq` 最大的；都无效则用默认值（A、无 trial）。
2. 若 `trial != 0xFF`：
   - 校验 trial 槽镜像：
     - 校验失败 → 清 `trial`（写 env），启动 `active`；
     - 校验通过但 `boot_count >= max_boot` → 回滚：清 `trial`（写 env），启动 `active`；
     - 否则 `boot_count++` 写 env，启动 trial 槽。
3. 否则启动 `active` 槽（同样先校验 CRC；失败则报启动失败）。
4. `*slot_out` 返回本次实际启动的槽。

应用自检通过后调用：

```c
int ota_confirm(int running_slot);
```

- 若 `running_slot == trial`：`active = running_slot`、`trial = 0xFF`、`boot_count = 0`，写 env。
- 若 `running_slot == active`：幂等，直接返回。

## 7. 升级流程

```c
int ota_upgrade(const uint8_t *image, size_t len, uint32_t version);
```

1. 目标槽 = `active` 的另一槽（只在已确认态升级；若正在 trial 先要求先 confirm）。
2. 擦目标槽 → 写镜像头 + payload → 读回校验 CRC。失败：返回错误，**env 不动**。
3. 写 env：`trial = 目标槽`、`boot_count = 0`，`active` 不变。这一步是"启动标志"。
4. 重启（重新调 `ota_boot`）→ 走第 6 节流程。

## 8. 掉电时序分析

| 断电时刻 | 磁盘状态 | 重启结果 |
|---|---|---|
| 写目标槽（镜像）中 | env 还是旧状态；active 槽未动 | 启动 active（A） |
| 写 env（设 trial）中 | env 另一份仍有效，commit 未写 | 启动 A；目标槽可能写好了但不会被尝试 |
| 写 env commit 中 | commit ≠ seq → 新 env 无效 | 启动 A；如果 commit 写成则下一次进入 trial |
| trial 启动计数更新中 | env 双份：旧或新 | 最多少试/多试一次 |
| confirm 写 env 中 | 旧 env 仍指向 trial | 下次继续 trial，直到确认或超限回滚 |
| 回滚写 env 中 | 旧 env 仍是 trial 且计数到上限 | 下次再尝试回滚 |

关键不变量：**active 槽在升级期间从不被擦**；env 两份中总有一份有效旧值。

## 9. 测试计划

1. **正常升级**：A 运行 → `ota_upgrade` 写 B → `ota_boot` 启动 B → `ota_confirm` → active=B。
2. **镜像损坏**：升级前/后人为破坏 B 的 CRC → `ota_boot` 回 A。
3. **不确认**：B 连续试运行到 `max_boot` 次 → 自动回滚 A。
4. **掉电注入**：在升级、启动、确认、回滚的每个 flash 操作点或随机时刻 `kill -9` / 注入失败 → 重新 `ota_boot` 必须能启动，`data` 分区不被更改。
5. **数据分区**：升级前后写入 `data`，验证校验和不变。
6. **对比**（写成笔记，不写代码）：整区备份 vs 差分升级的体积、时间、风险。

## 10. 设计选择（已确认，按推荐默认）

- [x] 分区大小：boot 4K / env 8K（两份 4K）/ A 16K / B 16K / data 4K，总 48K
- [x] `max_boot` 试运行上限 = 3
- [x] env 格式与 KV 一样用"双份 + 最后写 commit"
- [x] "重启"先用函数 `ota_boot()` 模拟（不真的重启进程），掉电测试用 kill 注入
- [x] 代码分工：我写 flash/测试框架 + 头文件，`ota.c` 的核心由你实现
