/*
 * test_ota.c — A/B OTA 功能测试（第 4 周）
 *
 * 用法：make && ./test_ota [镜像路径]
 */
#include "ota.h"
#include "flash.h"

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

static void make_payload(uint8_t *buf, size_t len, unsigned seed)
{
    for (size_t i = 0; i < len; i++) buf[i] = (uint8_t)(seed + i * 7u + (i >> 3));
}

int main(int argc, char **argv)
{
    const char *img = (argc > 1) ? argv[1] : "ota.img";
    uint8_t pa[512], pb[1024];
    char dbuf[64];
    size_t dn = 0;
    int slot = -1;
    uint32_t ver = 0;

    make_payload(pa, sizeof pa, 0x11);
    make_payload(pb, sizeof pb, 0x22);

    remove(img);

    /* 1. 初始化 + boot 分区 */
    CHECK(ota_init(img) == OTA_OK, "ota_init fresh image");
    CHECK(ota_boot_region_check() == OTA_OK, "boot region valid after init");

    /* 2. 装 A 并启动 */
    CHECK(ota_install(OTA_SLOT_A, pa, sizeof pa, 1) == OTA_OK, "install A (v1)");
    CHECK(ota_slot_check(OTA_SLOT_A, &ver) == OTA_OK && ver == 1, "slot A version == 1");
    CHECK(ota_boot(&slot) == OTA_OK && slot == OTA_SLOT_A, "boot A");
    CHECK(ota_confirm(slot) == OTA_OK, "confirm A");

    /* 3. data 分区写读 */
    const char msg[] = "persist-me";
    CHECK(ota_data_write(msg, sizeof msg - 1) == OTA_OK, "data write");
    dn = 0;
    CHECK(ota_data_read(dbuf, sizeof dbuf, &dn) == OTA_OK &&
          dn == sizeof msg - 1 && memcmp(dbuf, msg, dn) == 0, "data read back");

    /* 4. 正常升级 A -> B -> 试运行 -> 确认 -> 启动 B */
    CHECK(ota_upgrade(pb, sizeof pb, 2) == OTA_OK, "upgrade to B (v2)");
    CHECK(ota_upgrade(pb, sizeof pb, 9) == OTA_ERR_STATE,
          "upgrade while trial pending -> STATE");
    CHECK(ota_boot(&slot) == OTA_OK && slot == OTA_SLOT_B, "trial boot B");
    CHECK(ota_boot_region_check() == OTA_OK, "boot region untouched by upgrade");
    CHECK(ota_confirm(slot) == OTA_OK, "confirm B");
    CHECK(ota_boot(&slot) == OTA_OK && slot == OTA_SLOT_B, "boot B after confirm");
    dn = 0;
    CHECK(ota_data_read(dbuf, sizeof dbuf, &dn) == OTA_OK &&
          dn == sizeof msg - 1 && memcmp(dbuf, msg, dn) == 0, "data survives upgrade");

    /* 5. 镜像损坏：B 坏掉，重启回 A */
    CHECK(ota_install(OTA_SLOT_A, pa, sizeof pa, 3) == OTA_OK, "re-install A (v3)");
    CHECK(ota_upgrade(pb, sizeof pb, 4) == OTA_OK, "upgrade to B again (v4)");
    flash_erase_sector(OTA_SLOT_B_ADDR);          /* 破坏 B 的镜像头 */
    CHECK(ota_boot(&slot) == OTA_OK && slot == OTA_SLOT_A, "bad B image -> rollback to A");

    /* 6. 不确认：试运行到上限，回滚 A */
    CHECK(ota_install(OTA_SLOT_A, pa, sizeof pa, 5) == OTA_OK, "re-install A (v5)");
    CHECK(ota_upgrade(pb, sizeof pb, 6) == OTA_OK, "upgrade to B for trial (v6)");
    for (int i = 0; i < OTA_MAX_BOOT; i++) {
        CHECK(ota_boot(&slot) == OTA_OK && slot == OTA_SLOT_B,
              "trial boot B (no confirm)");
    }
    CHECK(ota_boot(&slot) == OTA_OK && slot == OTA_SLOT_A,
          "boot count exceeded -> rollback A");
    CHECK(ota_boot(&slot) == OTA_OK && slot == OTA_SLOT_A, "stays on A");

    /* 7. 参数校验 */
    CHECK(ota_install(OTA_SLOT_A, pa, sizeof pa, 7) == OTA_OK, "install A (v7)");
    CHECK(ota_upgrade(NULL, 1, 1) == OTA_ERR_INVAL, "upgrade NULL payload -> INVAL");
    CHECK(ota_install(9, pa, sizeof pa, 1) == OTA_ERR_INVAL, "install bad slot -> INVAL");
    CHECK(ota_slot_check(9, NULL) == OTA_ERR_INVAL, "slot_check bad slot -> INVAL");
    CHECK(ota_upgrade(pb, OTA_SLOT_SIZE, 1) != OTA_OK, "payload too big -> rejected");

    ota_close();

    printf("\n%s (%d failure%s)\n", g_failures ? "FAILED" : "ALL PASS",
           g_failures, g_failures == 1 ? "" : "s");
    return g_failures ? 1 : 0;
}
