/*
 * ota.c — A/B OTA（第 4 周）
 *
 * 设计见 DESIGN.md。带 TODO 的地方由你补全；其余是布局常量、结构体和小工具。
 */
#include "ota.h"
#include "flash.h"

#include <stdint.h>
#include <string.h>

/* ===== 布局常量（DESIGN.md §4、§5） ===== */
#define ENV_MAGIC        "ENV1"
#define ENV_HDR_SIZE     16u   /* magic(4)+seq(4)+active(1)+trial(1)+boot_count(1)+max_boot(1)+reserved(4) */
#define ENV_SERIAL_SIZE  24u   /* 16 头 + crc(4) + commit(4) */
#define ENV_SEQ_NONE     0xFFFFFFFFu

#define IMG_MAGIC        "OTA1"
#define IMG_HDR_SIZE     16u   /* magic(4) + version(4) + payload_len(4) + payload_crc(4) */
#define IMG_MAX_PAYLOAD  (OTA_SLOT_SIZE - IMG_HDR_SIZE)

#define DATA_MAGIC       "DATA"
#define DATA_HDR_SIZE    12u   /* magic(4) + len(4) + crc(4) */
#define DATA_MAX_LEN     (OTA_DATA_SIZE - DATA_HDR_SIZE)

#define BOOT_MAGIC       "BOOT"
#define BOOT_HDR_SIZE    16u   /* magic(4) + version(4) + len(4) + crc(4) */
#define BOOT_BLOB_LEN    64u

typedef struct {
    uint32_t seq;
    uint8_t  active;      /* 0=A, 1=B */
    uint8_t  trial;       /* 0=A, 1=B, OTA_TRIAL_NONE=无 */
    uint8_t  boot_count;
    uint8_t  max_boot;
} env_t;

static env_t    g_env;
static uint32_t g_env_addr;   /* 当前最新有效 env 的地址 */
static int      g_env_have;   /* 1 = 镜像里已有有效 env */

/* ===== 字节序小工具（小端） ===== */
static inline uint32_t rd_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline void wr_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

/* TODO 1: CRC-32，和第 3 周 kv.c 里的一样（反射多项式 0xEDB88320）。 */
static uint32_t crc32_calc(const void *data, size_t len)
{
    (void)data;
    (void)len;
    return 0;
}

static uint32_t slot_addr(int slot)
{
    return (slot == OTA_SLOT_A) ? OTA_SLOT_A_ADDR : OTA_SLOT_B_ADDR;
}

/* TODO 2: 校验并读出一份 env（addr = OTA_ENV0_ADDR 或 OTA_ENV1_ADDR）。
 * 返回 1 有效（填好 *out）/ 0 无效。
 * 布局：0 magic(4) | 4 seq(4) | 8 active | 9 trial | 10 boot_count | 11 max_boot |
 *       12 reserved(4) | 16 crc32(4) | 20 commit(4)
 * 有效条件：magic == "ENV1"、seq != ENV_SEQ_NONE、crc32([0,16)) 匹配、commit == seq。 */
static int env_verify(uint32_t addr, env_t *out)
{
    (void)addr;
    (void)out;
    return 0;
}

/* TODO 3: 读两份 env，选有效且 seq 最大的载入 g_env（记下 g_env_addr / g_env_have）。
 * 都没有效时用默认：active=A、trial=无、boot_count=0、max_boot=OTA_MAX_BOOT、seq=0、g_env_have=0。 */
static void env_load(void)
{
    g_env.seq = 0;
    g_env.active = OTA_SLOT_A;
    g_env.trial = OTA_TRIAL_NONE;
    g_env.boot_count = 0;
    g_env.max_boot = OTA_MAX_BOOT;
    g_env_addr = OTA_ENV0_ADDR;
    g_env_have = 0;
    /* TODO */
}

/* TODO 4: 把 g_env 写成一份新 env。
 * seq 先 +1；目标 = 非最新有效的那份（g_env_have==0 时选 ENV0）；
 * 擦目标扇区 → 写 0..16 → 写 crc32(0..16) → 最后写 commit = seq。
 * 成功更新 g_env.seq / g_env_addr / g_env_have，返回 OTA_OK；失败 OTA_ERR_IO。 */
static int env_save(void)
{
    return OTA_ERR_IO;
}

/* TODO 5: 校验槽镜像：magic "OTA1"、payload_len 合法、payload CRC 匹配。
 * 有效返回 OTA_OK（*version_out 可为 NULL）；否则 OTA_ERR_BADIMAGE。 */
static int image_check(int slot, uint32_t *version_out)
{
    (void)slot;
    (void)version_out;
    return OTA_ERR_BADIMAGE;
}

/* TODO 6: 擦整个目标槽（OTA_SLOT_SIZE / OTA_SECTOR_SIZE 个扇区）→ 写镜像头 →
 * 写 payload → 读回校验（image_check）。成功 OTA_OK；失败 OTA_ERR_IO / OTA_ERR_BADIMAGE。 */
static int image_write(int slot, const void *payload, size_t len, uint32_t version)
{
    (void)slot;
    (void)payload;
    (void)len;
    (void)version;
    return OTA_ERR_IO;
}

/* TODO 7: boot 分区 = magic "BOOT" | version(4) | len(4) | crc32(4) | 64 字节固定 blob。
 * 固定 blob 自己定一个确定字节序列（例如 blob[i] = 0xA5 ^ (i*13)）。
 * boot_region_check 校验它；boot_region_write 擦 boot 扇区并写入它。 */
static int boot_region_check(void)
{
    return OTA_ERR_BADIMAGE;
}

static int boot_region_write(void)
{
    return OTA_ERR_IO;
}

/* ===== 对外 API ===== */

int ota_init(const char *image_path)
{
    if (image_path == NULL) return OTA_ERR_INVAL;
    if (flash_init(image_path) != 0) return OTA_ERR_IO;
    /* TODO 8: boot 分区无效则 boot_region_write()；然后 env_load()。 */
    return OTA_OK;
}

int ota_install(int slot, const void *payload, size_t len, uint32_t version)
{
    /* TODO 9: 校验参数（slot 合法、payload/len 合法）→ image_write(slot,...) →
     * g_env.active = slot; g_env.trial = OTA_TRIAL_NONE; g_env.boot_count = 0; env_save()。
     * 成功返回 OTA_OK。 */
    (void)slot;
    (void)payload;
    (void)len;
    (void)version;
    return OTA_ERR_IO;
}

int ota_upgrade(const void *payload, size_t len, uint32_t version)
{
    /* TODO 10: 校验；g_env.trial != OTA_TRIAL_NONE → OTA_ERR_STATE；
     * target = (active == A) ? B : A；
     * image_write(target,...) 成功后再 g_env.trial = target; g_env.boot_count = 0; env_save()。
     * 镜像失败时 env 必须保持原样。 */
    (void)payload;
    (void)len;
    (void)version;
    return OTA_ERR_IO;
}

int ota_boot(int *slot_out)
{
    /* TODO 11: 按 DESIGN.md §6：
     *   - 有 trial：image_check(trial) 失败 → 清 trial（写 env）启 active；
     *               否则 boot_count >= max_boot → 清 trial 启 active（回滚）；
     *               否则 boot_count++ 写 env 启 trial。
     *   - 无 trial：启 active。
     *   - 启动前 image_check(选的槽)，失败返回 OTA_ERR_BADIMAGE。
     *   - *slot_out = 选的槽，返回 OTA_OK。
     * 注意 count 比较在自增之前（上限 = max_boot 次试运行）。 */
    (void)slot_out;
    return OTA_ERR_IO;
}

int ota_confirm(int running_slot)
{
    /* TODO 12: running_slot == trial → 转正（active=running_slot、trial=无、boot_count=0、env_save）；
     * running_slot == active → OTA_OK（幂等）；其余 → OTA_ERR_STATE。 */
    (void)running_slot;
    return OTA_ERR_IO;
}

int ota_data_write(const void *data, size_t len)
{
    /* TODO 13: 擦 data 扇区，写 magic "DATA" | len(4) | crc32(4) | payload，
     * 读回校验；长度上限 DATA_MAX_LEN。 */
    (void)data;
    (void)len;
    return OTA_ERR_IO;
}

int ota_data_read(void *buf, size_t cap, size_t *out_len)
{
    /* TODO 14: 校验 magic/len/CRC；cap 不够返回 OTA_ERR_FULL 并填 *out_len；
     * 没有有效 data → OTA_ERR_NOTFOUND。 */
    (void)buf;
    (void)cap;
    (void)out_len;
    return OTA_ERR_IO;
}

int ota_slot_check(int slot, uint32_t *version_out)
{
    if (slot != OTA_SLOT_A && slot != OTA_SLOT_B) return OTA_ERR_INVAL;
    return image_check(slot, version_out);
}

int ota_boot_region_check(void)
{
    return boot_region_check();
}

void ota_close(void)
{
    flash_close();
}
