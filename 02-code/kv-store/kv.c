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
 * 返回值约定：0 成功，负数失败。kv_init 里失败可以当成"这个槽读不出来"。
 */
static int slot_read_records(uint32_t addr)
{
    uint8_t buf[SLOT_SIZE];
    uint8_t recbuf[SLOT_REC_MAX];

    //1. 读头，取出 rec_len 和 slot_seq
    if(flash_read(addr, buf, SLOT_HDR_SIZE) != 0) return -1;
    
    uint32_t seq = rd_u32(buf + 4);         
    uint32_t rec_len = rd_u32(buf + 8);     
    if(rec_len > SLOT_REC_MAX) return -1;

    //2. 把记录区读进recbuf, rec_len == 0 是合法空快照， flash_read 允许读 0 字节

    if(flash_read(addr + SLOT_HDR_SIZE, recbuf, rec_len) != 0) return -1;
    
    //3. 覆盖式重填： 先清空内存表， 再用游标off扫记录区
    g_count = 0;
    uint32_t off = 0;
    while(off < rec_len){
        //4. 剩下的字节不够一条最短记录，记录区损坏
        if(rec_len - off < REC_OVERHEAD) return -1;

        //5. 读长度字段， 检查范围， 再确认本条完整落在 rec_len 内
        uint32_t key_len = recbuf[off];
        uint32_t val_len = rd_u16(recbuf + off + 1);
        if(key_len < 1 || key_len > KV_KEY_MAX) return -1;
        if(val_len > KV_VAL_MAX) return -1;

        uint32_t need = REC_OVERHEAD + key_len + val_len;
        if(off + need > rec_len) return -1;

        //6.按偏移取出各字段， 核对本条CRC 和 seq
        const uint8_t *key = recbuf + off + 3;
        const uint8_t *val = recbuf + off + 3 + key_len;
        uint32_t rec_seq = rd_u32(recbuf + off + 3 + key_len + val_len);
        uint32_t rec_crc = rd_u32(recbuf + off + 3 + key_len + val_len + 4);

        if(crc32_calc(recbuf + off, need - 4) != rec_crc) return -1;
        if(rec_seq != seq) return -1;

        //7. 表满则装不下
        if(g_count == KV_MAX_ENTRIES) return -1;

        //8.拷进g_table,key 按长度存， 不必补 '\0'
        memcpy(g_table[g_count].key, key, key_len);
        g_table[g_count].key_len = key_len;
        memcpy(g_table[g_count].val, val, val_len);
        g_table[g_count].val_len = val_len;
        g_table[g_count].seq = rec_seq;
        g_count++;

        //9.下一条
        off += need;
    }

    //10. 必须刚好走完整个记录区
    if(off != rec_len) return -1;
    return 0;
}

/* TODO 4: 把当前 g_table 写成一份新快照到 addr，最后写 commit。
 * 步骤：先 flash_erase_sector(addr) → 写 header+记录区 → 写 crc32 → 最后写 commit。
 * 成功返回 KV_OK；任何一步失败返回 KV_ERR_IO（此时旧槽仍未动）。
 *
 * 参数 seq 就是这次快照的 slot_seq，也是每条记录里要写入的 seq，
 * 也是最后 commit 要写入的值。调用方传入的是 g_next_seq。
 */
static int slot_commit(uint32_t addr, uint32_t seq)
{
    uint8_t buf[SLOT_SIZE];
    uint32_t rec_len = 0;
    uint32_t i;

    //1. 先算记录区总长， 表没满， 槽也可能装不下
    for(i = 0; i < g_count; i++){
        rec_len += REC_OVERHEAD + g_table[i].key_len + g_table[i].val_len;
    }
    if(rec_len > SLOT_REC_MAX) return KV_ERR_FULL;

    //2.在内存里拼槽头和记录区
    memcpy(buf + 0, SLOT_MAGIC, 4);
    wr_u32(buf + 4, seq);
    wr_u32(buf + 8, rec_len);

    uint32_t off = SLOT_HDR_SIZE;
    for(i = 0; i < g_count; i++){
        uint32_t key_len = g_table[i].key_len;
        uint32_t val_len = g_table[i].val_len;
        uint32_t need = REC_OVERHEAD + key_len + val_len;

        buf[off] = (uint8_t)key_len;
        wr_u16(buf + off + 1, (uint16_t)val_len);
        memcpy(buf + off + 3, g_table[i].key, key_len);
        memcpy(buf + off + 3 + key_len, g_table[i].val, val_len);
        wr_u32(buf + off + 3 + key_len + val_len, seq);

        //本条CRC覆盖crc自己之前的全部字段
        uint32_t rec_crc = crc32_calc(buf + off, need - 4);
        wr_u32(buf + off + need - 4, rec_crc);

        off += need;
    }

    //3.槽CRC 覆盖头+ 记录区，先放进缓冲，写 flash 时仍分步
    uint32_t crc = crc32_calc(buf, SLOT_HDR_SIZE + rec_len);
    wr_u32(buf + SLOT_HDR_SIZE + rec_len, crc);

    //4.擦目标槽， 旧槽不动
    if(flash_erase_sector(addr) != 0) return KV_ERR_IO;

    //5.先写头 + 记录， 此时 commit
    if(flash_program(addr, buf, SLOT_HDR_SIZE + rec_len) != 0) return KV_ERR_IO;

    //6.再写槽CRC
    if(flash_program(addr + SLOT_HDR_SIZE + rec_len, 
                    buf + SLOT_HDR_SIZE + rec_len, 4) != 0) return KV_ERR_IO;

    //7.最后写commit = seq, 这一步成功， 新槽才算完
    uint8_t commit[4];
    wr_u32(commit, seq);
    if(flash_program(addr + SLOT_HDR_SIZE + rec_len + SLOT_CRC_SIZE,
                    commit, 4) != 0) return KV_ERR_IO;

    //8. 成功
    return KV_OK;
}

/* ===== 对外 API ===== */

int kv_init(const char *image_path)
{
    if (image_path == NULL) return KV_ERR_INVAL;
    g_count = 0;
    g_next_seq = 1;
    g_have_live = 0;
    g_live_addr = SLOT_A_ADDR;

    if (flash_init(image_path) != 0) return KV_ERR_IO;

    /* TODO 5: 扫 A、B 两槽，选有效且 slot_seq 最大的，读进 g_table，
     * 并令 g_next_seq = max_seq + 1（都没有效槽时保持 1）。
     */

     //1.扫 A、B 两槽
     uint32_t seq_a = 0, seq_b = 0;
     int ok_a = slot_verify(SLOT_A_ADDR, &seq_a);
     int ok_b = slot_verify(SLOT_B_ADDR, &seq_b);

    //2.选出winner
    uint32_t winner = 0;
    if(ok_a && !ok_b)       winner = SLOT_A_ADDR;
    else if(!ok_a && ok_b)  winner = SLOT_B_ADDR;
    else if(ok_a && ok_b)   winner = (seq_a > seq_b) ? SLOT_A_ADDR : SLOT_B_ADDR;
    else                    return KV_OK;       //两槽都无效：空表，g_next_seq 保持 1

    //3. 读记录失败
    if(slot_read_records(winner) != 0){
        uint32_t other = (winner == SLOT_A_ADDR) ? SLOT_B_ADDR : SLOT_A_ADDR;
        int other_ok = (other == SLOT_A_ADDR) ? ok_a : ok_b;

        if(!other_ok || slot_read_records(other) != 0){
            g_count = 0;
            g_have_live = 0;
            g_next_seq = 1;
            return KV_OK;       //都读失败，当空表
        }
        winner = other;
    }

    //4. 成功
    uint32_t live_seq = (winner == SLOT_A_ADDR) ? seq_a : seq_b;
    g_next_seq = live_seq + 1;

    //5.记录有效地址
    g_live_addr = winner;
    g_have_live = 1;

    //6. 返回
    return KV_OK;
}

int kv_write(const char *key, const void *val, size_t len)
{
    /* TODO 6: 校验参数 → 更新 g_table → slot_commit(目标槽, g_next_seq)。
     * 目标槽 = 当前"不是最新有效槽"的那个（都无效时选 SLOT_A_ADDR）。
     * 你需要自己记住"当前最新有效槽"（加一个 static 变量和一份 seq）。
     */
     //1. 参数校验
     if(key == NULL || key[0] == '\0' || strlen(key) > KV_KEY_MAX) return KV_ERR_INVAL;
     if(len > KV_VAL_MAX) return KV_ERR_INVAL;
     if(len > 0 && val == NULL) return KV_ERR_INVAL;

     //2.在 g_table 里找同名 key
     size_t klen = strlen(key);
     int found = -1;
     for(uint32_t i = 0; i < g_count; i++){
        if(g_table[i].key_len == klen && memcmp(g_table[i].key, key, klen) == 0){
            found = (int)i;
            break;
        }
     }

     /* 3. 更新内存表：找到就覆盖，没找到就新增 */
    if (found >= 0) {
        if (len > 0) memcpy(g_table[found].val, val, len);
        g_table[found].val_len = (uint32_t)len;
        g_table[found].seq = g_next_seq;
    } else {
        if (g_count == KV_MAX_ENTRIES) return KV_ERR_FULL;
        memcpy(g_table[g_count].key, key, klen);
        g_table[g_count].key_len = (uint32_t)klen;
        if (len > 0) memcpy(g_table[g_count].val, val, len);
        g_table[g_count].val_len = (uint32_t)len;
        g_table[g_count].seq = g_next_seq;
        g_count++;
    }
    /* 4. 选目标槽：写到“不是当前最新有效槽”的那个 */
    uint32_t target;
    if (!g_have_live) target = SLOT_A_ADDR;
    else if (g_live_addr == SLOT_A_ADDR) target = SLOT_B_ADDR;
    else target = SLOT_A_ADDR;
    /* 5. 把改完后的整张表提交到目标槽 */
    int rc = slot_commit(target, g_next_seq);
    if (rc != KV_OK) {
        /* 内存表已经改了，但 flash 上旧快照还在，滚回去 */
        if (g_have_live) slot_read_records(g_live_addr);
        else g_count = 0;
        return rc;
    }
    /* 6. 提交成功：这个目标槽成为最新有效槽 */
    g_live_addr = target;
    g_have_live = 1;
    g_next_seq++;
    return KV_OK;
}

int kv_read(const char *key, void *buf, size_t cap, size_t *out_len)
{
    /* TODO 7: 在 g_table 里找 key；buf/cap 不够返回 KV_ERR_FULL，
     * 并把需要的长度写进 *out_len（out_len 允许为 NULL）。
     */

    //1.判断key合不合格
    if(key == NULL ||key[0] == '\0')    return KV_ERR_INVAL;
    uint32_t klen = (uint32_t)strlen(key);
    if(klen > KV_KEY_MAX) return KV_ERR_INVAL;

    //2.在 g_table 里找 key
    int found = -1;
    for(uint32_t i = 0; i < g_count; i++){
        if(g_table[i].key_len == klen && memcmp(g_table[i].key, key, klen) == 0){
            found = (int)i;
            break;
        }
    }
    if(found == -1) return KV_ERR_NOTFOUND;
    
    //3.若out_len != NULL，先写 *out_len = g_table[i].val_len,即使后面因为缓冲不够返回 FULL，调用方也能知道该准备多大
    if(out_len != NULL) *out_len = g_table[found].val_len;

    //5.
    if(g_table[found].val_len > 0){
        if(buf == NULL || cap < g_table[found].val_len) return KV_ERR_FULL;
        memcpy(buf, g_table[found].val, g_table[found].val_len);
    }
    //6
    return KV_OK;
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
    //1.判断key
    if(key == NULL || key[0] == '\0' || strlen(key) > KV_KEY_MAX) return KV_ERR_INVAL;

    //2.在 g_table 里找 key
    uint32_t klen = (uint32_t)strlen(key);
    int found = -1;
    for(uint32_t i = 0; i < g_count; i++){
        if(g_table[i].key_len == klen && memcmp(g_table[i].key, key, klen) == 0){
            found = (int)i;
            break;
        }
    }
    if(found == -1) return KV_OK;

    //3.把后面的条目往前挪一格
    for(uint32_t i = found; i + 1 < g_count; i++){
        g_table[i] = g_table[i + 1];
    }
    g_count--;

    //4.选目标槽
    uint32_t target;
    if (!g_have_live) target = SLOT_A_ADDR;
    else if (g_live_addr == SLOT_A_ADDR) target = SLOT_B_ADDR;
    else target = SLOT_A_ADDR;

    //提交
    int rc = slot_commit(target, g_next_seq);
    if (rc != KV_OK) {
        /* 内存表已经改了，但 flash 上旧快照还在，滚回去 */
        if (g_have_live) slot_read_records(g_live_addr);
        else g_count = 0;
        return rc;
    }

    //6.
    g_live_addr = target;
    g_have_live = 1;
    g_next_seq++;
    return KV_OK;
}

void kv_close(void)
{
    flash_close();
}
