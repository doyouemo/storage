# 固件存储实验（10 周）

偏软件的固件存储学习项目：从介质特性一路做到手写 FTL，目标是能胜任嵌入式存储驱动 / SSD 固件 / 存储测试方向的初级岗位。

学习计划、验收标准、15 个自查问题都在 **[固件存储学习清单.md](固件存储学习清单.md)**。这个 README 只说明仓库怎么用。

## 环境

| 项 | 取值 |
|---|---|
| 主机 | Windows 11 + WSL2 `Ubuntu-22.04`（V2，`D:\ubuntu`） |
| 代码位置 | 本仓库 `02-code/`，WSL 里走 `/mnt/d/project/storage/02-code/` |
| 实验位置 | 全部在本仓库里做，不另建 `~/flash-lab`；第 2 周用 `02-code/littlefs-demo/` |
| 性能测量 | 只有 fio 这类测吞吐/IOPS 的才需要换到 Linux 原生盘，`/mnt/d` 只跑功能测试 |
| 已知限制 | WSL2 内核没有 `nandsim` / `ubifs`，第 1、5 周按清单里的用户态替代方案走 |

进环境：

```bash
wsl -d Ubuntu-22.04
cd /mnt/d/project/storage
```

## 目录

| 目录 | 放什么 | 对应周次 |
|---|---|---|
| `00-notes/` | 每周笔记、面试问答整理 | 全程 |
| `01-datasheets/` | W25Q64 / MT29F / ONFI / JESD84 等数据手册（入库） | 1、5、9 |
| `02-code/kv-store/` | 双槽 + CRC 参数存储 | 3 |
| `02-code/ota/` | A/B 分区与回滚 | 4 |
| `02-code/littlefs-demo/` | littlefs 掉电测试脚本；镜像与挂载点也放这里（不入库） | 2 |
| `02-code/ftl/` | 用户态 NAND 模拟器 + 页映射 + GC + `ubi_lite` | 5、7、8 |
| `03-tests/` | 断电脚本、fio 配置、原始日志 | 2、3、6 |
| `04-reports/` | 测试报告、WA 曲线、图表 | 6、8、10 |

## 四个产出

- [ ] 掉电测试报告 → `04-reports/`
- [ ] 参数存储实现（双备份 + CRC + 版本号）→ `02-code/kv-store/`
- [ ] A/B 双分区 OTA demo（含断电与回滚）→ `02-code/ota/`
- [ ] FTL 实验（页映射 + GC + 写放大曲线）→ `02-code/ftl/`
- [ ] 3 篇笔记 + 仓库 README 数据齐全

## 约定

- 每周末更新清单 §7 的记录表，把卡点和下周调整写清楚。
- 测试数据必须能被别人复现：脚本、参数、原始输出一起进 `03-tests/`，结论进 `04-reports/`。
- 提交粒度按"一件能验证的事"来，别攒大的。
