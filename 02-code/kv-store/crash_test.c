/*
 * crash_test.c — 第 3 周 KV 断电测试
 *
 * 用法：make crash_test && ./crash_test [迭代次数，默认 1000]
 *
 * 每轮：
 *   1. 删掉旧镜像，父进程 fork 子进程；
 *   2. 子进程 kv_init 后连续做确定性随机写/删，每成功一次把进度写进共享内存；
 *   3. 父进程随机等 0–50 ms，kill -9 子进程（模拟掉电）；
 *   4. 父进程 kv_init 重新加载，校验恢复出的状态必须等于：
 *        - 最后一次已成功的写之后的状态，或
 *        - 再多一次写之后的状态（kill 恰好落在写完成与进度更新之间的竞态）
 *
 * 通过标准：每一轮 kv_init 成功，且恢复状态是上面两者之一。
 */
#define _DEFAULT_SOURCE
#define _POSIX_C_SOURCE 200809L

#include "kv.h"

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define NKEYS    8
#define OPS_MAX  1000
#define VALMAX   64

static int key_index(int j) { return (j * 7 + 3) % NKEYS; }
static int is_erase(int j)  { return (j % 13) == 12; }

static int make_value(int seed, int j, char *buf)
{
    return snprintf(buf, VALMAX, "v%05d-%04d-%08x",
                    seed % 100000, j,
                    (unsigned)((seed * 2654435761u + (unsigned)j * 40503u) & 0xFFFFFFFFu));
}

typedef struct {
    char val[NKEYS][VALMAX];
    int  len[NKEYS];
    int  has[NKEYS];
} state_t;

static void state_apply(state_t *s, int seed, int j)
{
    int k = key_index(j);
    if (is_erase(j)) {
        s->has[k] = 0;
        s->len[k] = 0;
    } else {
        s->len[k] = make_value(seed, j, s->val[k]);
        s->has[k] = 1;
    }
}

static void state_after(int seed, int n, state_t *s)
{
    memset(s, 0, sizeof *s);
    for (int j = 0; j < n; j++) state_apply(s, seed, j);
}

static int state_matches(const state_t *s)
{
    char key[16];
    char buf[KV_VAL_MAX];
    size_t n = 0;

    for (int i = 0; i < NKEYS; i++) {
        snprintf(key, sizeof key, "k%d", i);
        if (!s->has[i]) {
            if (kv_read(key, buf, sizeof buf, &n) != KV_ERR_NOTFOUND) return 0;
        } else {
            if (kv_read(key, buf, sizeof buf, &n) != KV_OK) return 0;
            if (n != (size_t)s->len[i]) return 0;
            if (memcmp(buf, s->val[i], (size_t)s->len[i]) != 0) return 0;
        }
    }
    return 1;
}

/* 子进程：连续执行 OPS_MAX 个写/删，每成功一个更新 *progress */
static void child_run(const char *img, int seed, volatile int *progress)
{
    if (kv_init(img) != KV_OK) _exit(2);

    char key[16], val[VALMAX];
    for (int j = 0; j < OPS_MAX; j++) {
        snprintf(key, sizeof key, "k%d", key_index(j));
        int rc;
        if (is_erase(j)) {
            rc = kv_erase(key);
        } else {
            int len = make_value(seed, j, val);
            rc = kv_write(key, val, (size_t)len);
        }
        if (rc != KV_OK) _exit(3);
        *progress = j + 1;
    }
    _exit(0);
}

int main(int argc, char **argv)
{
    int iters = (argc > 1) ? atoi(argv[1]) : 1000;
    const char *img = (argc > 2) ? argv[2] : "crash.img";

    volatile int *progress = mmap(NULL, sizeof(int),
                                  PROT_READ | PROT_WRITE,
                                  MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    if (progress == MAP_FAILED) { perror("mmap"); return 1; }

    srand((unsigned)time(NULL) ^ (unsigned)getpid());

    int init_fail = 0, fail = 0, zero = 0;
    long total_ops = 0;

    for (int it = 1; it <= iters; it++) {
        remove(img);
        *progress = 0;
        int seed = it;

        pid_t pid = fork();
        if (pid < 0) { perror("fork"); return 1; }
        if (pid == 0) {
            child_run(img, seed, progress);
            _exit(4);
        }

        long us = (long)(rand() % 50000);   /* 0..49.999 ms */
        struct timespec ts = {0, us * 1000L};
        nanosleep(&ts, NULL);

        kill(pid, SIGKILL);
        int st;
        waitpid(pid, &st, 0);

        int k = *progress;
        total_ops += k;
        if (k == 0) zero++;

        if (kv_init(img) != KV_OK) {
            init_fail++;
            printf("iter %d: kv_init failed\n", it);
            kv_close();
            continue;
        }

        state_t s0, s1;
        state_after(seed, k, &s0);
        state_after(seed, (k + 1 < OPS_MAX) ? k + 1 : k, &s1);
        if (!state_matches(&s0) && !state_matches(&s1)) {
            fail++;
            if (fail <= 5) printf("iter %d: state mismatch after %d completed ops\n", it, k);
        }
        kv_close();
    }

    printf("\niterations=%d\n", iters);
    printf("successful_ops_before_kill=%ld\n", total_ops);
    printf("rounds_killed_before_first_op=%d\n", zero);
    printf("init_failures=%d\n", init_fail);
    printf("recovery_failures=%d\n", fail);
    printf("%s\n", (init_fail == 0 && fail == 0) ? "ALL PASS" : "FAILED");

    munmap((void *)progress, sizeof(int));
    return (init_fail == 0 && fail == 0) ? 0 : 1;
}
