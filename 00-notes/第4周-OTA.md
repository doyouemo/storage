# 第 4 周：分区表与 A/B OTA

## 设计

见 `02-code/ota/DESIGN.md`：48 KB 镜像 = boot 4K / env 8K（两份 4K）/ A 16K / B 16K / data 4K；env 双份 + 最后写 commit；`max_boot=3`。

## 状态机

见文末「验收自答」。

## 功能测试（test_ota）

```bash
cd /mnt/d/project/storage/02-code/ota
make
./test_ota
```

结果（2026-12-29）：`ALL PASS（0 failures，30 项检查）` —— 装 A → 升级 B → 试运行 B → 确认 → 启动 B；B 镜像损坏回 A；不确认 3 次后回滚 A；data 分区保留；参数校验都通过。

## 断电测试（ota_crash_test）

```bash
./ota_crash_test 1000
```

结果（2026-12-29）：

| 指标 | 值 |
|---|---|
| iterations | 1000 |
| boots_total | 1699 |
| failures | 0 |
| 结果 | ALL PASS |

1000 轮全部通过，每轮 data 分区内容都校验过、保持不变。`boots_total = 1699` 的构成：767 轮在升级中被打断后直接启动 A（每轮 1 次 boot），233 轮 env 里已经写入了有效的 `trial=B`，于是试运行 B 3 次后按 `max_boot=3` 回滚到 A（每轮 4 次 boot）；767×1 + 233×4 = 1699。

原始日志：`03-tests/week4-ota-crash.log`（不入库）

## 整区备份 vs 差分升级

| 维度 | 整区备份 | 差分升级 |
|---|---|---|
| 传输体积 | | |
| 写入时间 / 擦写量 | | |
| 实现复杂度 | | |
| 风险（版本不匹配、掉电、校验） | | |
| 适用场景 | | |

## 验收自答：画出状态机（A 运行 → 升级中 → 试运行 → 确认/回滚）
A已确认 - ota_upgrade - 升级中(写B)
升级中 - 镜像失败/断电 - A已确认
升级中 - 写env:trial=B - 待试运行
待试运行 - ota_boot, count < 3 - 试运行B
试运行B - ota_confirm ->  B已确认
试运行B - 镜像坏 or count>=3 - A已确认
试运行B - 同时ota_upgrade - 拒绝，仍试运行

升级期间 active 槽从不被擦，所以失败或断电至少还能回 A。
真正让系统改去试新固件的，是 env 的 trial 提交，不是镜像写完本身。镜像写完但 env 没提交，重启仍走旧 active。