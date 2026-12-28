# 第 4 周：分区表与 A/B OTA

## 设计

见 `02-code/ota/DESIGN.md`：48 KB 镜像 = boot 4K / env 8K（两份 4K）/ A 16K / B 16K / data 4K；env 双份 + 最后写 commit；`max_boot=3`。

## 状态机

（待画：A 运行 → 升级中（写 B）→ 试运行 B → 确认 → B 运行；B 校验失败或试运行超限 → 回滚 A）

## 功能测试（test_ota）

```bash
cd /mnt/d/project/storage/02-code/ota
make
./test_ota
```

结果（待填）：

## 断电测试（ota_crash_test）

```bash
./ota_crash_test 1000
```

结果（待填）：iterations / boots_total / failures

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

（待写）
