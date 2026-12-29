#ifndef OTA_H
#define OTA_H

#include <stddef.h>
#include <stdint.h>

/* ===== 介质 ===== */
#define OTA_SECTOR_SIZE   4096u
#define OTA_PAGE_SIZE     256u
#define OTA_FLASH_SIZE    (48u * 1024u)

/* ===== 分区表（固定偏移，见 DESIGN.md §3） ===== */
#define OTA_BOOT_ADDR     0x0000u
#define OTA_BOOT_SIZE     0x1000u
#define OTA_ENV0_ADDR     0x1000u
#define OTA_ENV1_ADDR     0x2000u
#define OTA_ENV_SIZE      0x1000u      /* 每份 env 占一个 4 KB 扇区 */
#define OTA_SLOT_A_ADDR   0x3000u
#define OTA_SLOT_B_ADDR   0x7000u
#define OTA_SLOT_SIZE     0x4000u
#define OTA_DATA_ADDR     0xB000u
#define OTA_DATA_SIZE     0x1000u

/* ===== 槽编号 / 状态 ===== */
#define OTA_SLOT_A        0
#define OTA_SLOT_B        1
#define OTA_TRIAL_NONE    0xFF
#define OTA_MAX_BOOT      3

/* ===== 返回码 ===== */
#define OTA_OK            0
#define OTA_ERR_INVAL    -1
#define OTA_ERR_IO       -2
#define OTA_ERR_FULL     -3
#define OTA_ERR_BADIMAGE -4
#define OTA_ERR_STATE    -5
#define OTA_ERR_NOTFOUND -6

/*
 * ota_init: 打开镜像、校验 boot 分区、读入 env（无有效 env 时用默认值）。
 *           boot 为空白擦除态时写出厂内容；boot 已损坏则返回 OTA_ERR_BADIMAGE。
 *           返回 OTA_OK / OTA_ERR_IO / OTA_ERR_INVAL / OTA_ERR_BADIMAGE。
 */
int ota_init(const char *image_path);
void ota_close(void);

/*
 * ota_install: 出厂烧录。把 payload 写成镜像写进 slot（擦整个槽 → 写头 → 写 payload
 *              → 读回校验），成功后 env 设为 active=slot、trial=无、boot_count=0。
 */
int ota_install(int slot, const void *payload, size_t len, uint32_t version);

/*
 * ota_upgrade: 升级。若正在试运行（trial != 无）返回 OTA_ERR_STATE；
 *              目标槽 = active 的另一槽；擦/写/校验镜像；成功后 env 设 trial=目标槽、
 *              boot_count=0（active 不变）。镜像失败时 env 必须保持原样。
 */
int ota_upgrade(const void *payload, size_t len, uint32_t version);

/*
 * ota_boot: 模拟 bootloader 选槽，*slot_out 返回本次启动的槽（OTA_SLOT_A/B）。
 *   trial 存在时：先校验 trial 镜像——坏 → 清 trial 启 active；
 *                 计数 >= max_boot → 清 trial 启 active（回滚）；
 *                 否则 boot_count++ 写 env 后启 trial。
 * 没有 trial 时启 active。启动前必须校验镜像（CRC），失败返回 OTA_ERR_BADIMAGE。
 */
int ota_boot(int *slot_out);

/*
 * ota_confirm: 应用自检通过后调用。running_slot == trial 时转正
 *              （active=running_slot、trial=无、boot_count=0 写 env）；
 *              running_slot == active 时幂等返回 OTA_OK；否则 OTA_ERR_STATE。
 */
int ota_confirm(int running_slot);

/* data 分区：magic "DATA" + len + crc + payload */
int ota_data_write(const void *data, size_t len);
int ota_data_read(void *buf, size_t cap, size_t *out_len);

/* 测试用 */
int ota_slot_check(int slot, uint32_t *version_out);   /* 校验槽镜像，带回版本号 */
int ota_boot_region_check(void);                        /* 校验 boot 分区 magic/version/CRC */

#endif /* OTA_H */
