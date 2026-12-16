#ifndef FLASH_H
#define FLASH_H

#include <stddef.h>
#include <stdint.h>

/* 文件模拟的 NOR flash：2 个 4 KB 扇区，共 8 KB */
#define FLASH_SECTOR_SIZE 4096u
#define FLASH_PAGE_SIZE   256u
#define FLASH_SIZE        (2u * FLASH_SECTOR_SIZE)

/*
 * flash_init: 打开镜像；不存在则创建 8 KB 全 0xFF 的镜像。
 * flash_close: 关闭镜像。
 */
int flash_init(const char *image_path);
void flash_close(void);

/*
 * flash_read: 任意偏移读。
 * flash_program: 写（编程），只允许 1 -> 0；跨页自动拆成 256 B 分片。
 *                目标位已有 0 却要写 1 时返回错误，不得静默跳过。
 * flash_erase_sector: 擦除 addr 所在扇区（整 4 KB 置 0xFF）；addr 需 4 KB 对齐。
 * 返回值：0 成功，负数错误（建议用 -EINVAL / -EIO）。
 */
int flash_read(uint32_t addr, void *buf, size_t len);
int flash_program(uint32_t addr, const void *buf, size_t len);
int flash_erase_sector(uint32_t addr);

/* 返回 addr 所在扇区自 flash_init 以来被擦除的次数（用于寿命估算）。 */
uint32_t flash_erase_count(uint32_t addr);

#endif /* FLASH_H */
