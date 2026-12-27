/*
 * test_kv.c — KV 功能测试（第 3 周）
 *
 * 用法：make && ./test_kv [镜像路径]
 * 默认镜像 kv.img（每次运行前删除，从全新镜像开始）。
 */
#include "kv.h"

#include <stdio.h>
#include <string.h>

static int g_failures = 0;

#define CHECK(cond, msg)                                              \
    do {                                                              \
        if (cond) {                                                   \
            printf("ok    %s\n", msg);                                \
        } else {                                                      \
            printf("FAIL  %s  (line %d)\n", msg, __LINE__);           \
            g_failures++;                                             \
        }                                                             \
    } while (0)

int main(int argc, char **argv)
{
    const char *img = (argc > 1) ? argv[1] : "kv.img";
    char buf[KV_VAL_MAX];
    uint8_t big[KV_VAL_MAX + 1];
    size_t out = 0;
    int rc;

    remove(img);

    /* 1. 全新镜像：空表 */
    CHECK(kv_init(img) == KV_OK, "kv_init on fresh image");
    CHECK(kv_read("missing", buf, sizeof buf, &out) == KV_ERR_NOTFOUND,
          "read missing key -> NOTFOUND");

    /* 2. 写 / 读 */
    CHECK(kv_write("boot_count", "42", 2) == KV_OK, "write boot_count");
    out = 0;
    CHECK(kv_read("boot_count", buf, sizeof buf, &out) == KV_OK, "read boot_count");
    CHECK(out == 2 && memcmp(buf, "42", 2) == 0, "value == 42");

    /* 3. 覆盖 */
    CHECK(kv_write("boot_count", "43", 2) == KV_OK, "overwrite boot_count");
    out = 0;
    CHECK(kv_read("boot_count", buf, sizeof buf, &out) == KV_OK &&
          out == 2 && memcmp(buf, "43", 2) == 0, "value == 43");

    /* 4. 重上电后仍在 */
    kv_close();
    CHECK(kv_init(img) == KV_OK, "re-init after close");
    out = 0;
    CHECK(kv_read("boot_count", buf, sizeof buf, &out) == KV_OK &&
          out == 2 && memcmp(buf, "43", 2) == 0, "value persisted across re-init");

    /* 5. 删除 */
    CHECK(kv_erase("boot_count") == KV_OK, "erase boot_count");
    CHECK(kv_read("boot_count", buf, sizeof buf, &out) == KV_ERR_NOTFOUND,
          "erased key -> NOTFOUND");
    CHECK(kv_erase("boot_count") == KV_OK, "erase missing key is idempotent");
    kv_close();
    CHECK(kv_init(img) == KV_OK, "re-init after erase");
    CHECK(kv_read("boot_count", buf, sizeof buf, &out) == KV_ERR_NOTFOUND,
          "erase persisted across re-init");

    /* 6. 参数校验 */
    memset(big, 0x5A, sizeof big);
    CHECK(kv_write("badval", big, KV_VAL_MAX + 1) == KV_ERR_INVAL,
          "value too long -> INVAL");
    {
        char longkey[KV_KEY_MAX + 2];
        memset(longkey, 'a', KV_KEY_MAX + 1);
        longkey[KV_KEY_MAX + 1] = '\0';
        CHECK(kv_write(longkey, "x", 1) == KV_ERR_INVAL, "key too long -> INVAL");
        CHECK(kv_write("", "x", 1) == KV_ERR_INVAL, "empty key -> INVAL");
    }

    /* 7. 读缓冲区不够 */
    CHECK(kv_write("smallbuf", "0123456789", 10) == KV_OK, "write 10-byte value");
    out = 0;
    CHECK(kv_read("smallbuf", buf, 4, &out) == KV_ERR_FULL,
          "small read buffer -> FULL");
    CHECK(out == 10, "out_len reports needed size");

    /* 8. 容量：填满 KV_MAX_ENTRIES 个 key，再写一个 -> FULL */
    kv_close();
    remove(img);
    CHECK(kv_init(img) == KV_OK, "fresh image for capacity test");
    rc = 0;
    for (unsigned i = 0; i < KV_MAX_ENTRIES; i++) {
        char k[16];
        snprintf(k, sizeof k, "k%02u", i);
        if (kv_write(k, "x", 1) == KV_OK) rc++;
    }
    CHECK(rc == (int)KV_MAX_ENTRIES, "fill table to KV_MAX_ENTRIES");
    CHECK(kv_write("overflow", "x", 1) == KV_ERR_FULL, "17th key -> FULL");
    CHECK(kv_erase("k00") == KV_OK, "erase one key");
    CHECK(kv_write("overflow", "x", 1) == KV_OK, "write succeeds after erase");

    kv_close();

    printf("\n%s (%d failure%s)\n", g_failures ? "FAILED" : "ALL PASS",
           g_failures, g_failures == 1 ? "" : "s");
    return g_failures ? 1 : 0;
}
