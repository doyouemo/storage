/*
 * wear_test.c — 统计擦除次数、估算寿命（第 3 周）
 *
 * 用法：make wear_test && ./wear_test [写入次数，默认 1000] [镜像路径]
 */
#define _POSIX_C_SOURCE 200809L

#include "kv.h"
#include "flash.h"

#include <stdio.h>
#include <stdlib.h>

int main(int argc, char **argv)
{
    int n = (argc > 1) ? atoi(argv[1]) : 1000;
    const char *img = (argc > 2) ? argv[2] : "wear.img";

    remove(img);
    if (kv_init(img) != KV_OK) { printf("kv_init failed\n"); return 1; }

    char val[64];
    for (int i = 1; i <= n; i++) {
        int len = snprintf(val, sizeof val, "value-%d", i);
        if (kv_write("k0", val, (size_t)len) != KV_OK) {
            printf("write %d failed\n", i);
            kv_close();
            return 1;
        }
    }

    uint32_t ea = flash_erase_count(0);
    uint32_t eb = flash_erase_count(FLASH_SECTOR_SIZE);
    printf("writes=%d\n", n);
    printf("erase_A=%u erase_B=%u total=%u\n", ea, eb, ea + eb);
    printf("erases_per_write=%.2f\n", (double)(ea + eb) / (double)n);
    printf("P/E_budget_per_sector=100000, sectors=2 -> max_writes_estimate=200000\n");

    kv_close();
    return 0;
}
