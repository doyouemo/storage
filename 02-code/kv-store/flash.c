/*
 * flash.c — 文件模拟 NOR flash（第 3 周骨架，已实现）
 *
 * 8 KB 镜像 = 2 个 4 KB 扇区。语义：
 *   - flash_program 只能把位 1 写成 0（NOR 物理约束），违反返回 -EINVAL
 *   - flash_erase_sector 整扇区置 0xFF
 *   - 每个操作直接 pwrite 到镜像文件，进程被杀时已完成的写保留在文件里
 */
#define _POSIX_C_SOURCE 200809L
#include "flash.h"

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int g_fd = -1;
static uint32_t g_erase_count[2];

static int pread_full(int fd, void *buf, size_t len, off_t off)
{
    uint8_t *p = buf;
    while (len > 0) {
        ssize_t n = pread(fd, p, len, off);
        if (n < 0) return -errno;
        if (n == 0) return -EIO;
        p += n;
        off += n;
        len -= (size_t)n;
    }
    return 0;
}

static int pwrite_full(int fd, const void *buf, size_t len, off_t off)
{
    const uint8_t *p = buf;
    while (len > 0) {
        ssize_t n = pwrite(fd, p, len, off);
        if (n < 0) return -errno;
        if (n == 0) return -EIO;
        p += n;
        off += n;
        len -= (size_t)n;
    }
    return 0;
}

int flash_init(const char *image_path)
{
    if (image_path == NULL) return -EINVAL;
    if (g_fd >= 0) {
        close(g_fd);
        g_fd = -1;
    }

    int fd = open(image_path, O_RDWR | O_CREAT, 0644);
    if (fd < 0) return -errno;

    struct stat st;
    if (fstat(fd, &st) != 0) {
        int e = errno;
        close(fd);
        return -e;
    }

    /* 新建或尺寸不对：整片初始化为擦除态 0xFF */
    if ((uintmax_t)st.st_size != FLASH_SIZE) {
        uint8_t sector[FLASH_SECTOR_SIZE];
        memset(sector, 0xFF, sizeof sector);
        int err = 0;
        if (ftruncate(fd, (off_t)FLASH_SIZE) != 0) err = -errno;
        for (uint32_t off = 0; err == 0 && off < FLASH_SIZE; off += FLASH_SECTOR_SIZE)
            err = pwrite_full(fd, sector, sizeof sector, (off_t)off);
        if (err) {
            close(fd);
            return err;
        }
    }

    g_fd = fd;
    g_erase_count[0] = 0;
    g_erase_count[1] = 0;
    return 0;
}

void flash_close(void)
{
    if (g_fd >= 0) {
        close(g_fd);
        g_fd = -1;
    }
}

int flash_read(uint32_t addr, void *buf, size_t len)
{
    if (g_fd < 0) return -EIO;
    if (len == 0) return 0;
    if (buf == NULL) return -EINVAL;
    if ((uint64_t)addr + len > FLASH_SIZE) return -EINVAL;
    return pread_full(g_fd, buf, len, (off_t)addr);
}

int flash_program(uint32_t addr, const void *buf, size_t len)
{
    if (g_fd < 0) return -EIO;
    if (len == 0) return 0;
    if (buf == NULL) return -EINVAL;
    if ((uint64_t)addr + len > FLASH_SIZE) return -EINVAL;

    const uint8_t *src = buf;
    uint32_t off = addr;
    size_t left = len;

    /* 按 256 B 页分片编程 */
    while (left > 0) {
        uint32_t page_off = off % FLASH_PAGE_SIZE;
        size_t chunk = FLASH_PAGE_SIZE - page_off;
        if (chunk > left) chunk = left;

        uint8_t cur[FLASH_PAGE_SIZE];
        int err = pread_full(g_fd, cur, chunk, (off_t)off);
        if (err) return err;

        for (size_t i = 0; i < chunk; i++) {
            /* 1 -> 0 可以；目标位已是 0 却要写 1 不允许 */
            if ((cur[i] & src[i]) != src[i]) return -EINVAL;
        }

        err = pwrite_full(g_fd, src, chunk, (off_t)off);
        if (err) return err;

        src += chunk;
        off += (uint32_t)chunk;
        left -= chunk;
    }
    return 0;
}

int flash_erase_sector(uint32_t addr)
{
    if (g_fd < 0) return -EIO;
    if (addr % FLASH_SECTOR_SIZE != 0 || addr >= FLASH_SIZE) return -EINVAL;

    uint8_t ff[FLASH_SECTOR_SIZE];
    memset(ff, 0xFF, sizeof ff);
    int err = pwrite_full(g_fd, ff, sizeof ff, (off_t)addr);
    if (err == 0) g_erase_count[addr / FLASH_SECTOR_SIZE]++;
    return err;
}

uint32_t flash_erase_count(uint32_t addr)
{
    if (addr >= FLASH_SIZE) return 0;
    return g_erase_count[addr / FLASH_SECTOR_SIZE];
}
