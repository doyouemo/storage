/*
 * ota_crash_test.c — 第 4 周 OTA 断电测试
 *
 * 用法：make ota_crash_test && ./ota_crash_test [迭代次数，默认 1000]
 *
 * 每轮：
 *   1. 全新镜像，装 A，写 data 分区；
 *   2. fork 子进程执行 ota_upgrade(B 镜像)；
 *   3. 父进程随机等 0–50 ms 后 kill -9（模拟升级过程中掉电）；
 *   4. 父进程 ota_init 后模拟重启：连续 ota_boot（不 confirm，让 trial 走到回滚）；
 *   5. 校验：每次 ota_boot 都必须成功且返回的镜像通过 CRC；
 *            最终应回滚到 A；data 分区内容不变。
 */
#define _DEFAULT_SOURCE
#define _POSIX_C_SOURCE 200809L

#include "ota.h"
#include "flash.h"

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define PAYLOAD_LEN 1024

static void make_payload(uint8_t *buf, size_t len, unsigned seed)
{
    for (size_t i = 0; i < len; i++) buf[i] = (uint8_t)(seed + i * 7u + (i >> 3));
}

int main(int argc, char **argv)
{
    int iters = (argc > 1) ? atoi(argv[1]) : 1000;
    const char *img = (argc > 2) ? argv[2] : "ota_crash.img";
    uint8_t pa[512], pb[PAYLOAD_LEN];
    const char dmsg[] = "ota-data-unchanged";

    make_payload(pa, sizeof pa, 0x11);
    make_payload(pb, sizeof pb, 0x22);
    srand((unsigned)time(NULL) ^ (unsigned)getpid());

    int fail = 0;
    long boots_total = 0;

    for (int it = 1; it <= iters; it++) {
        remove(img);
        int bad = 0;
        if (ota_init(img) != OTA_OK) bad = 1;
        else if (ota_install(OTA_SLOT_A, pa, sizeof pa, 1) != OTA_OK) bad = 1;
        else if (ota_data_write(dmsg, sizeof dmsg - 1) != OTA_OK) bad = 1;
        ota_close();
        if (bad) {
            fail++;
            printf("iter %d: setup failed\n", it);
            continue;
        }

        pid_t pid = fork();
        if (pid < 0) { perror("fork"); return 1; }
        if (pid == 0) {
            if (ota_init(img) != OTA_OK) _exit(2);
            if (ota_upgrade(pb, sizeof pb, 2) != OTA_OK) _exit(3);
            _exit(0);
        }

        long us = (long)(rand() % 50000);   /* 0..49.999 ms */
        struct timespec ts = {0, us * 1000L};
        nanosleep(&ts, NULL);
        kill(pid, SIGKILL);
        int st;
        waitpid(pid, &st, 0);

        if (ota_init(img) != OTA_OK) {
            fail++;
            printf("iter %d: ota_init after kill failed\n", it);
            ota_close();
            continue;
        }

        int ok = 1, slot = -1, final_slot = -1;
        for (int b = 0; b <= OTA_MAX_BOOT + 1; b++) {
            if (ota_boot(&slot) != OTA_OK) { ok = 0; break; }
            if (ota_slot_check(slot, NULL) != OTA_OK) { ok = 0; break; }
            boots_total++;
            final_slot = slot;
            if (slot == OTA_SLOT_A) break;
        }
        if (final_slot != OTA_SLOT_A) ok = 0;

        char dbuf[64];
        size_t dn = 0;
        if (ota_data_read(dbuf, sizeof dbuf, &dn) != OTA_OK ||
            dn != sizeof dmsg - 1 || memcmp(dbuf, dmsg, dn) != 0) ok = 0;

        if (!ok) {
            fail++;
            if (fail <= 5) printf("iter %d: recovery check failed\n", it);
        }
        ota_close();
    }

    printf("\niterations=%d\n", iters);
    printf("boots_total=%ld\n", boots_total);
    printf("failures=%d\n", fail);
    printf("%s\n", fail == 0 ? "ALL PASS" : "FAILED");
    return fail ? 1 : 0;
}
