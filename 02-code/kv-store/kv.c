/*
 * kv.c — 参数存储 KV（第 3 周）
 *
 * 设计见 DESIGN.md。带 TODO 的地方由你补全；其余是布局常量、内存表和字节序小工具。
 * 目标：把 DESIGN.md §3–§6 的协议翻译成 C。
 */
#include "kv.h"
#include "flash.h"

#include <stdint.h>
#include <string.h>

/* ===== 布局常量（DESIGN.md §3、§4） ===== */
#define SLOT_SIZE        FLASH_SECTOR_SIZE
#define SLOT_A_ADDR      0u
#define SLOT_B_ADDR      FLASH_SECTOR_SIZE
#define SLOT_HDR_SIZE    12u   /* magic(4) + slot_seq(4) + rec_len(4) */
#define SLOT_CRC_SIZE    4u
#define SLOT_COMMIT_SIZE 4u
#define REC_OVERHEAD     11u   /* key_len(1) + val_len(2) + seq(4) + crc(4) */
#define SLOT_SEQ_NONE    0xFFFFFFFFu

static const uint8_t SLOT_MAGIC[4] = {'K', 'V', '0', '1'};

/* ===== 内存表 ===== */
typedef struct {
    char     key[KV_KEY_MAX];
    uint32_t key_len;   /* 1..KV_KEY_MAX */
    uint8_t  val[KV_VAL_MAX];
    uint32_t val_len;   /* 0..KV_VAL_MAX */
    uint32_t seq;
} kv_entry_t;

static kv_entry_t g_table[KV_MAX_ENTRIES];
static uint32_t   g_count;
static uint32_t   g_next_seq = 1;

/* ===== 字节序小工具（小端） ===== */
static inline uint16_t rd_u16(const uint8_t *p)
{
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}

static inline uint32_t rd_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline void wr_u16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static inline void wr_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

/* TODO 1: CRC-32（反射多项式 0xEDB88320，初值 0xFFFFFFFF，结果异或 0xFFFFFFFF） */
static uint32_t crc32_calc(const void *data, size_t len)
{
    (void)data;
    (void)len;
    return 0;
}

/* TODO 2: 校验一个槽是否有效。
 * 返回 1 有效 / 0 无效；有效时 *slot_seq 带回槽序号。
 * 要查：magic、rec_len 合法、crc32(header+records)、slot_seq != NONE、commit == slot_seq。 */
static int slot_verify(uint32_t addr, uint32_t *slot_seq)
{
    (void)addr;
    (void)slot_seq;
    return 0;
}

/* TODO 3: 把已校验有效的槽里的记录读进 g_table（覆盖式重填）。 */
static int slot_read_records(uint32_t addr)
{
    (void)addr;
    return 0;
}

/* TODO 4: 把当前 g_table 写成一份新快照到 addr，最后写 commit。
 * 步骤：先 flash_erase_sector(addr) → 写 header+记录区 → 写 crc32 → 最后写 commit。
 * 成功返回 KV_OK；任何一步失败返回 KV_ERR_IO（此时旧槽仍未动）。 */
static int slot_commit(uint32_t addr, uint32_t seq)
{
    (void)addr;
    (void)seq;
    return KV_ERR_IO;
}

/* ===== 对外 API ===== */

int kv_init(const char *image_path)
{
    if (image_path == NULL) return KV_ERR_INVAL;
    g_count = 0;
    g_next_seq = 1;

    if (flash_init(image_path) != 0) return KV_ERR_IO;

    /* TODO 5: 扫 A、B 两槽，选有效且 slot_seq 最大的，读进 g_table，
     * 并令 g_next_seq = max_seq + 1（都没有效槽时保持 1）。 */
    return KV_OK;
}

int kv_write(const char *key, const void *val, size_t len)
{
    (void)key;
    (void)val;
    (void)len;
    /* TODO 6: 校验参数 → 更新 g_table → slot_commit(目标槽, g_next_seq)。
     * 目标槽 = 当前"不是最新有效槽"的那个（都无效时选 SLOT_A_ADDR）。
     * 你需要自己记住"当前最新有效槽"（加一个 static 变量和一份 seq）。 */
    return KV_ERR_IO;
}

int kv_read(const char *key, void *buf, size_t cap, size_t *out_len)
{
    (void)key;
    (void)buf;
    (void)cap;
    (void)out_len;
    /* TODO 7: 在 g_table 里找 key；buf/cap 不够返回 KV_ERR_FULL，
     * 并把需要的长度写进 *out_len（out_len 允许为 NULL）。 */
    return KV_ERR_IO;
}

int kv_erase(const char *key)
{
    (void)key;
    /* TODO 8: 从 g_table 删掉 key，再走一遍 slot_commit；键不存在也返回 KV_OK。 */
    return KV_ERR_IO;
}

void kv_close(void)
{
    flash_close();
}
