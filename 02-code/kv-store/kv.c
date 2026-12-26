/*
 * kv.c — 参数存储 KV（第 3 周）
 *
 * 设计见 DESIGN.md。带 TODO 的地方由你补全；其余是布局常量、内存表和字节序小工具。
 * 目标：把 DESIGN.md §3–§6 的协议翻译成 C。
 *
 * 槽在 flash 上的样子（addr 是槽起始地址，A=0，B=4096）：
 *
 *   addr+0              magic     4 B   "KV01"
 *   addr+4              slot_seq  4 B   小端，0xFFFFFFFF 表示未写
 *   addr+8              rec_len   4 B   小端，记录区字节数
 *   addr+12             records   rec_len 字节
 *   addr+12+rec_len     crc32     4 B   覆盖 [0, 12+rec_len)
 *   addr+16+rec_len     commit    4 B   最后写，值等于 slot_seq
 *
 * 一条记录在记录区里的样子（CRC 放最后，方便边读边算）：
 *
 *   key_len  1 B
 *   val_len  2 B  小端
 *   key      key_len 字节
 *   value    val_len 字节（允许 0）
 *   seq      4 B  小端，等于本快照的 slot_seq
 *   crc32    4 B  覆盖上面除 crc32 自己以外的全部字段
 *
 * 一条记录占用字节数 = REC_OVERHEAD + key_len + val_len
 *                    = 11 + key_len + val_len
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

/* 记录区最大长度：整槽 4096，扣掉头、crc、commit */
#define SLOT_REC_MAX     (SLOT_SIZE - SLOT_HDR_SIZE - SLOT_CRC_SIZE - SLOT_COMMIT_SIZE)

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

static uint32_t g_live_addr;   
static int      g_have_live;   

/*
 * TODO 6 会用到：记住"当前最新有效槽"。
 * 写/删时目标槽必须是另一个槽，这样擦写失败时旧快照还在。
 *
 * 建议在这里加两个 static：
 *   static uint32_t g_live_addr;   当前最新有效槽地址；两槽都无效时可以先记 SLOT_A_ADDR
 *   static int      g_have_live;   1 = 已有有效槽，0 = 首次上电空表
 *
 * 现在先别加：加了却没用，-Wall -Wextra 会报 unused。等写 TODO 5/6 时再加。
 */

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

/* TODO 1: CRC-32（反射多项式 0xEDB88320，初值 0xFFFFFFFF，结果异或 0xFFFFFFFF）
 *
 * 这就是 zip / PNG / Ethernet 用的那种 CRC-32（IEEE 802.3，反射实现）。
 * 按字节、按位算即可，不必查表。
 *
 */
static uint32_t crc32_calc(const void *data, size_t len)
{
    const uint8_t *p = data;
    uint32_t crc = 0xFFFFFFFF;
    size_t index = 0;
    while (index < len) {
        crc = crc ^ p[index];
        for (int i = 0; i < 8; i++) {
            if (crc & 0x00000001) {
                crc = (crc >> 1) ^ 0xEDB88320;
            } else {
                crc = crc >> 1;
            }
        }
        index++;
    }
    return crc ^ 0xFFFFFFFF;
}

/* TODO 2: 校验一个槽是否有效。
 * 返回 1 有效 / 0 无效；有效时 *slot_seq 带回槽序号。
 * 要查：magic、rec_len 合法、crc32(header+records)、slot_seq != NONE、commit == slot_seq。
 *
 * 任何一步失败都返回 0。flash_read 失败也当无效（返回 0），不要让错误往上冒。
 * slot_seq 指针在本函数里，调用方保证非 NULL 即可；有效时再写 *slot_seq。
 * 逐条记录的 CRC 留给 slot_read_records。
 */
static int slot_verify(uint32_t addr, uint32_t *slot_seq)
{
    uint8_t buf[SLOT_SIZE];                 /* 一整槽 4096 B，后面按 rec_len 读也不会越界 */
    uint8_t tail[8];                        /* CRC 和 commit 紧挨着，一次读 8 B 就够 */

    if (flash_read(addr, buf, SLOT_HDR_SIZE) != 0) return 0; /* 先只读 12 B 头，才能知道 rec_len */
    if (memcmp(buf, SLOT_MAGIC, 4) != 0) return 0;           /* 不是 "KV01" 就不是本格式的槽 */

    uint32_t seq = rd_u32(buf + 4);         /* 盘上是小端 4 字节，要先拼成整数再比较 */
    if (seq == SLOT_SEQ_NONE) return 0;     /* 0xFFFFFFFF 是擦除态，表示这槽从未提交过 */

    uint32_t rec_len = rd_u32(buf + 8);     /* 记录区长度也在头里，后面读多少字节靠它 */
    if (rec_len > SLOT_REC_MAX) return 0;   /* 再长就会超出 4 KB 槽，后面的读会越界 */

    if (flash_read(addr, buf, SLOT_HDR_SIZE + rec_len) != 0) return 0; /* CRC 覆盖头+记录，必须整段读进来 */
    if (flash_read(addr + SLOT_HDR_SIZE + rec_len, tail, 8) != 0) return 0; /* CRC/commit 在记录区后面，上次没读到 */

    uint32_t crc = rd_u32(tail);            /* tail 前 4 B 是盘上保存的 CRC */
    if (crc != crc32_calc(buf, SLOT_HDR_SIZE + rec_len)) return 0; /* 现算一遍，对不上说明头或记录坏了 */

    uint32_t commit = rd_u32(tail + 4);     /* tail 后 4 B 是提交标记，协议规定最后才写 */
    if (commit != seq) return 0;            /* 没写完或写到一半时对不上，这槽不能当有效快照 */

    *slot_seq = seq;                        /* 校验通过，把序号交给调用方，用来比较哪个槽更新 */
    return 1;                               /* 约定：1 有效，0 无效 */
}

/* TODO 3: 把已校验有效的槽里的记录读进 g_table（覆盖式重填）。
 *
 * 调用前提：slot_verify(addr, ...) 已经返回 1。
 * "覆盖式重填" = 先把 g_count 清 0，再按槽里的记录一条条填进去。
 *
 * 建议步骤：
 *   1. 读头，取出 rec_len 和 slot_seq（后面每条记录的 seq 应等于它）。
 *   2. 把记录区读进缓冲：flash_read(addr + SLOT_HDR_SIZE, recbuf, rec_len)。
 *   3. g_count = 0; 用游标 off = 0 在 recbuf 里往前走，直到 off == rec_len。
 *   4. 每条记录至少要有 REC_OVERHEAD 字节才能读出 key_len/val_len。
 *      若剩下的字节不够，说明记录区损坏，返回 -1。
 *   5. key_len = recbuf[off];  val_len = rd_u16(recbuf + off + 1);
 *      检查：key_len 在 1..KV_KEY_MAX，val_len 在 0..KV_VAL_MAX。
 *      本条总长 need = REC_OVERHEAD + key_len + val_len，
 *      若 off + need > rec_len，损坏，返回 -1。
 *   6. 字段位置（相对本条起点 off）：
 *        key   在 off + 3
 *        value 在 off + 3 + key_len
 *        seq   在 off + 3 + key_len + val_len          （4 字节）
 *        crc   在 off + 3 + key_len + val_len + 4      （4 字节）
 *      对 [off, off + need - 4) 算 crc32_calc，必须等于 rd_u32(crc 位置)。
 *      seq 建议也核对一下是否等于槽的 slot_seq。
 *   7. 若 g_count 已经 == KV_MAX_ENTRIES，表装不下，返回 -1。
 *   8. 把 key/val 拷进 g_table[g_count]：
 *        memcpy(g_table[g_count].key, key指针, key_len);
 *        g_table[g_count].key_len = key_len;
 *        memcpy(g_table[g_count].val, value指针, val_len);
 *        g_table[g_count].val_len = val_len;
 *        g_table[g_count].seq = seq;
 *        g_count++;
 *      key 在表里按长度存，不必强行补 '\0'；比较时用 key_len + memcmp。
 *   9. off += need; 继续下一条。
 *  10. 全部解析完且 off 正好等于 rec_len，返回 0；否则返回 -1。
 *
 * 返回值约定：0 成功，负数失败。kv_init 里失败可以当成"这个槽读不出来"。
 */
static int slot_read_records(uint32_t addr)
{
    uint8_t buf[SLOT_SIZE];
    uint8_t recbuf[SLOT_REC_MAX];
    uint8_t tail[8];
    if(flash_read(addr, buf, SLOT_HDR_SIZE) != 0) return -1;
    if(memcmp(buf, SLOT_MAGIC, 4) != 0) return -1;
    uint32_t seq = rd_u32(buf + 4);         
    uint32_t rec_len = rd_u32(buf + 8);     

    g_count = 0;
    size_t off = 0;
    while(off < rec_len){
        

    }

    if(flash_read(addr + SLOT_HDR_SIZE, recbuf, rec_len) != 0) return 0;
    
    (void)addr;
    return 0;
}

/* TODO 4: 把当前 g_table 写成一份新快照到 addr，最后写 commit。
 * 步骤：先 flash_erase_sector(addr) → 写 header+记录区 → 写 crc32 → 最后写 commit。
 * 成功返回 KV_OK；任何一步失败返回 KV_ERR_IO（此时旧槽仍未动）。
 *
 * 参数 seq 就是这次快照的 slot_seq，也是每条记录里要写入的 seq，
 * 也是最后 commit 要写入的值。调用方传入的是 g_next_seq。
 *
 * 建议步骤：
 *   1. 先算 rec_len：遍历 g_table[0 .. g_count)，
 *        rec_len += REC_OVERHEAD + key_len + val_len;
 *      若 rec_len > SLOT_REC_MAX，快照装不进一个槽，返回 KV_ERR_FULL
 *      （16 个满长度条目：16 * (11+64+1024) = 17584，远大于 4076，
 *       所以"表没满但槽装不下"是真实会发生的）。
 *   2. 在局部缓冲 buf[SLOT_SIZE] 里拼出整槽前半段（先在内存里拼，再一次写入）：
 *        memcpy(buf + 0, SLOT_MAGIC, 4);
 *        wr_u32(buf + 4, seq);
 *        wr_u32(buf + 8, rec_len);
 *        游标 off = SLOT_HDR_SIZE;
 *        对每条记录：
 *          buf[off] = (uint8_t)key_len;
 *          wr_u16(buf + off + 1, (uint16_t)val_len);
 *          memcpy key、value;
 *          wr_u32(seq 位置, seq);
 *          对本条 [起点, crc 之前) 算 crc32，wr_u32 写到 crc 位置;
 *          off += 本条长度;
 *   3. crc = crc32_calc(buf, SLOT_HDR_SIZE + rec_len);
 *      把 crc 用 wr_u32 写到 buf + SLOT_HDR_SIZE + rec_len。
 *      注意：crc 先放进缓冲，但写入 flash 时仍按协议分步：
 *        先写 header+records，再写 crc，最后写 commit。
 *   4. flash_erase_sector(addr);
 *      失败 → 返回 KV_ERR_IO。擦的是目标槽，旧槽没动。
 *   5. flash_program(addr, buf, SLOT_HDR_SIZE + rec_len);
 *      失败 → KV_ERR_IO。此时 commit 还是擦除态 0xFFFFFFFF，槽会被判无效。
 *   6. flash_program(addr + SLOT_HDR_SIZE + rec_len, crc 的 4 字节, 4);
 *      失败 → KV_ERR_IO。
 *   7. 最后才写 commit：把 seq 按小端写成 4 字节，
 *      flash_program(addr + SLOT_HDR_SIZE + rec_len + SLOT_CRC_SIZE, commit字节, 4);
 *      失败 → KV_ERR_IO。
 *      这一步成功，新槽才算提交完成。
 *   8. 全部成功返回 KV_OK。
 *
 * 掉电安全靠的就是第 7 步：commit 没写完，slot_verify 会因 commit != seq 丢掉这个槽。
 */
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
     * 并令 g_next_seq = max_seq + 1（都没有效槽时保持 1）。
     *
     * 建议步骤：
     *   1. uint32_t seq_a = 0, seq_b = 0;
     *      int ok_a = slot_verify(SLOT_A_ADDR, &seq_a);
     *      int ok_b = slot_verify(SLOT_B_ADDR, &seq_b);
     *   2. 选出 winner：
     *        仅 A 有效 → A
     *        仅 B 有效 → B
     *        两个都有效 → seq 更大的那个（正常运行时两者 seq 应不同）
     *        两个都无效 → 空表，g_count 保持 0，g_next_seq 保持 1，直接 return KV_OK
     *   3. 若 slot_read_records(winner) 失败：
     *        可以改试另一个有效槽；两个都读失败则当空表，仍返回 KV_OK
     *        （init 的职责是尽量恢复，首次上电本来就是空的）。
     *   4. g_next_seq = winner 的 slot_seq + 1;
     *   5. 记下当前最新有效槽地址（TODO 6 要用），例如 g_live_addr / g_have_live。
     *   6. return KV_OK;
     *
     * 上面已经把 g_count=0、g_next_seq=1 设好了，两槽都无效时什么都不用再做。
     */
    return KV_OK;
}

int kv_write(const char *key, const void *val, size_t len)
{
    (void)key;
    (void)val;
    (void)len;
    /* TODO 6: 校验参数 → 更新 g_table → slot_commit(目标槽, g_next_seq)。
     * 目标槽 = 当前"不是最新有效槽"的那个（都无效时选 SLOT_A_ADDR）。
     * 你需要自己记住"当前最新有效槽"（加一个 static 变量和一份 seq）。
     *
     * 建议步骤：
     *   1. 参数校验，失败返回 KV_ERR_INVAL：
     *        key == NULL
     *        key 是空串（key[0] == '\0'）
     *        strlen(key) > KV_KEY_MAX          （等于 64 合法）
     *        len > KV_VAL_MAX                  （等于 1024 合法）
     *        len > 0 且 val == NULL            （len==0 时 val 允许为 NULL）
     *   2. 在 g_table 里找同名 key（比较 key_len 和 memcmp，不要只比指针）：
     *        找到 → 覆盖它的 val / val_len / seq
     *        没找到 → 若 g_count == KV_MAX_ENTRIES，返回 KV_ERR_FULL
     *                 否则在 g_table[g_count] 新增一条，g_count++
     *      新写入的 seq 先填 g_next_seq。
     *   3. 选目标槽：
     *        还没有有效槽 → SLOT_A_ADDR
     *        当前最新是 A → 目标 B
     *        当前最新是 B → 目标 A
     *   4. rc = slot_commit(目标槽, g_next_seq);
     *      若 rc != KV_OK：
     *        内存表刚才已经改了，但 flash 上旧快照还在。
     *        简单做法：再 slot_read_records(旧的最新有效槽) 把内存表滚回去；
     *        若本来就没有有效槽，把 g_count 清 0。
     *        然后把 rc 返回给调用方。
     *   5. 提交成功：
     *        把"当前最新有效槽"改成刚才的目标槽；
     *        g_next_seq++;
     *        return KV_OK;
     *
     * 先改内存再写 flash，是因为快照内容就是"改完之后的整张表"。
     */
    return KV_ERR_IO;
}

int kv_read(const char *key, void *buf, size_t cap, size_t *out_len)
{
    (void)key;
    (void)buf;
    (void)cap;
    (void)out_len;
    /* TODO 7: 在 g_table 里找 key；buf/cap 不够返回 KV_ERR_FULL，
     * 并把需要的长度写进 *out_len（out_len 允许为 NULL）。
     *
     * 读路径只查内存表，不访问 flash。kv_init 已经把最新快照装进 g_table。
     *
     * 建议步骤：
     *   1. key == NULL 或 key 为空串 → KV_ERR_INVAL
     *   2. klen = strlen(key)；klen > KV_KEY_MAX → KV_ERR_INVAL
     *   3. 遍历 g_table[0 .. g_count)：
     *        若 g_table[i].key_len == klen 且 memcmp(g_table[i].key, key, klen)==0
     *        → 找到了，记下标 i，跳出循环
     *      找不到 → KV_ERR_NOTFOUND
     *   4. 若 out_len != NULL，先写 *out_len = g_table[i].val_len
     *      （即使后面因为缓冲不够返回 FULL，调用方也能知道该准备多大）
     *   5. 若 g_table[i].val_len > 0：
     *        buf == NULL 或 cap < val_len → KV_ERR_FULL
     *        否则 memcpy(buf, g_table[i].val, val_len)
     *      val_len == 0 时不必拷贝，直接成功。
     *   6. return KV_OK;
     */
    return KV_ERR_IO;
}

int kv_erase(const char *key)
{
    (void)key;
    /* TODO 8: 从 g_table 删掉 key，再走一遍 slot_commit；键不存在也返回 KV_OK。
     *
     * 删除 = 新快照里不再包含这个 key（DESIGN.md §5、§9），不写 tombstone。
     *
     * 建议步骤：
     *   1. key == NULL 或空串或过长 → KV_ERR_INVAL
     *   2. 在 g_table 里找 key。找不到 → 直接 return KV_OK（幂等，不必写 flash）。
     *   3. 找到下标 i：把后面的条目往前挪一格，g_count--。
     *        例如 for (j = i; j + 1 < g_count; j++) g_table[j] = g_table[j+1];
     *        然后 g_count--;
     *   4. 选目标槽、slot_commit、失败则回滚内存表、成功则更新最新槽和 g_next_seq。
     *      这几步和 kv_write 完全一样，可以抽一个内部函数，也可以先复制过去。
     *   5. return KV_OK;
     *
     * 删光最后一个 key 之后，rec_len 会变成 0，这是合法快照。
     */
    return KV_ERR_IO;
}

void kv_close(void)
{
    flash_close();
}
