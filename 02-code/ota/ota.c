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
    const uint8_t *p = data;
    uint32_t crc = 0xFFFFFFFF;
    size_t index = 0;
    while(index < len){
        crc = crc ^ p[index];
        for(int i = 0; i < 8; i++){
            if(crc & 0x0000001){
                crc = (crc >> 1) ^ 0xEDB88320;
            }else{
                crc = crc >> 1;
            }
        }
        index++;
    }
    return crc ^ 0xFFFFFFFF;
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
    uint8_t buf[ENV_SERIAL_SIZE];
    if(flash_read(addr, buf, ENV_SERIAL_SIZE) != 0) return 0;
    if(memcmp(buf, ENV_MAGIC, 4) != 0) return 0;
    uint32_t seq = rd_u32(buf + 4);
    if(seq == ENV_SEQ_NONE) return 0;
    if(crc32_calc(buf, 16) != rd_u32(buf + 16)) return 0;
    if(seq != rd_u32(buf + 20)) return 0;
    if(buf[8] != OTA_SLOT_A && buf[8] != OTA_SLOT_B) return 0;
    if(buf[9] != OTA_SLOT_A && buf[9] != OTA_SLOT_B && buf[9] != OTA_TRIAL_NONE) return 0;
    out->seq            = seq;
    out->active         = buf[8];
    out->trial          = buf[9];
    out->boot_count     = buf[10];
    out->max_boot       = buf[11];
    return 1;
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

    env_t e0, e1;
    int ok0 = env_verify(OTA_ENV0_ADDR, &e0);
    int ok1 = env_verify(OTA_ENV1_ADDR, &e1);
    if(ok0 && !ok1){
        g_env = e0;
        g_env_addr = OTA_ENV0_ADDR;
        g_env_have = 1;
    }else if(!ok0 && ok1){
        g_env = e1;
        g_env_addr = OTA_ENV1_ADDR;
        g_env_have = 1;
    }else if(ok0 && ok1){
        if(e0.seq > e1.seq){
            g_env = e0;
            g_env_addr = OTA_ENV0_ADDR;
            g_env_have = 1;
        }else{
            g_env = e1;
            g_env_addr = OTA_ENV1_ADDR;
            g_env_have = 1;
        }
    }
    return;
}

/* TODO 4: 把 g_env 写成一份新 env。
 * seq 先 +1；目标 = 非最新有效的那份（g_env_have==0 时选 ENV0）；
 * 擦目标扇区 → 写 0..16 → 写 crc32(0..16) → 最后写 commit = seq。
 * 成功更新 g_env.seq / g_env_addr / g_env_have，返回 OTA_OK；失败 OTA_ERR_IO。 */
static int env_save(void)
{
    //1.先算新序号,不要一上来就改 g_env.seq。写失败时内存里的 seq 应保持原样。
    uint32_t new_seq = g_env.seq + 1;
    uint32_t target;
    //2.选目标地址。先放局部变量，写失败时不要改 g_env_addr。
    if(g_env_have == 0){
        target = OTA_ENV0_ADDR;
    }else{
        target = (g_env_addr == OTA_ENV0_ADDR) ? OTA_ENV1_ADDR : OTA_ENV0_ADDR;
    }
    //3.在buf按布局打包
    uint8_t buf[ENV_SERIAL_SIZE];
    memcpy(buf + 0, ENV_MAGIC, 4);
    wr_u32(buf + 4, new_seq);
    buf[8] = g_env.active;
    buf[9] = g_env.trial;
    buf[10] = g_env.boot_count;
    buf[11] = g_env.max_boot;
    wr_u32(buf + 12, 0);

    //4.算 CRC，覆盖前 16 字节头
    uint32_t crc = crc32_calc(buf, 16);
    wr_u32(buf + 16, crc);
    wr_u32(buf + 20, new_seq);
    //5.擦目标扇区
    if(flash_erase_sector(target) != 0) return OTA_ERR_IO;
    //6.写0..16
    if(flash_program(target, buf, 16) != 0) return OTA_ERR_IO;
    //7.写crc
    if(flash_program(target + 16, buf + 16, 4) != 0) return OTA_ERR_IO;
    //8.最后写commit
    if(flash_program(target + 20, buf + 20, 4) != 0) return OTA_ERR_IO;
    //9.全部成功后才更新内存
    g_env.seq = new_seq;
    g_env_addr = target;
    g_env_have = 1;
    return OTA_OK;
}

/* TODO 5: 校验槽镜像：magic "OTA1"、payload_len 合法、payload CRC 匹配。
 * 有效返回 OTA_OK（*version_out 可为 NULL）；否则 OTA_ERR_BADIMAGE。 */
static int image_check(int slot, uint32_t *version_out)
{
    //1. slot 是编号 0/1，不是地址；既不是 A 也不是 B 才非法
    if(slot != OTA_SLOT_A && slot != OTA_SLOT_B)  return OTA_ERR_BADIMAGE;
    //2.
    uint32_t addr = slot_addr(slot);
    //3.读头
    uint8_t hdr[IMG_HDR_SIZE];
    if(flash_read(addr, hdr, IMG_HDR_SIZE) != 0) return OTA_ERR_BADIMAGE;
    //4.magic
    if(memcmp(hdr, IMG_MAGIC, 4) != 0) return OTA_ERR_BADIMAGE;
    //5.payload_len
    uint32_t payload_len = rd_u32(hdr + 8);
    if(payload_len > IMG_MAX_PAYLOAD) return OTA_ERR_BADIMAGE;
    //6.按块读 payload 并逐步算 CRC，避免在栈上开整段 16 KB 缓冲
    uint8_t chunk[OTA_PAGE_SIZE];
    uint32_t crc = 0xFFFFFFFF;
    uint32_t off = 0;
    while(off < payload_len){
        uint32_t n = payload_len - off;
        if(n > OTA_PAGE_SIZE) n = OTA_PAGE_SIZE;
        if(flash_read(addr + 16 + off, chunk, n) != 0) return OTA_ERR_BADIMAGE;
        for(uint32_t i = 0; i < n; i++){
            crc = crc ^ chunk[i];
            for(int b = 0; b < 8; b++){
                if(crc & 0x0000001){
                    crc = (crc >> 1) ^ 0xEDB88320;
                }else{
                    crc = crc >> 1;
                }
            }
        }
        off += n;
    }
    crc ^= 0xFFFFFFFF;
    //7.CRC 和头里保存的 payload_crc 比
    if(crc != rd_u32(hdr + 12)) return OTA_ERR_BADIMAGE;
    //8.版本从头部取
    if(version_out != NULL) *version_out = rd_u32(hdr + 4);
    return OTA_OK;
}

/* TODO 6: 擦整个目标槽（OTA_SLOT_SIZE / OTA_SECTOR_SIZE 个扇区）→ 写镜像头 →
 * 写 payload → 读回校验（image_check）。成功 OTA_OK；失败 OTA_ERR_IO / OTA_ERR_BADIMAGE。 */
static int image_write(int slot, const void *payload, size_t len, uint32_t version)
{
    /* 一个槽 16 KB = 4 个 4 KB 扇区。flash_erase_sector 一次只擦 1 个扇区，
     * 所以要循环擦 4 次：addr, addr+4096, addr+8192, addr+12288。
     */
    if(slot != OTA_SLOT_A && slot != OTA_SLOT_B) return OTA_ERR_INVAL;
    if(len > IMG_MAX_PAYLOAD) return OTA_ERR_INVAL;
    if(payload == NULL && len > 0) return OTA_ERR_INVAL;
    
    uint32_t addr = slot_addr(slot);
    for(uint32_t i = 0; i < OTA_SLOT_SIZE / OTA_SECTOR_SIZE; i++){
        if(flash_erase_sector(addr + i * OTA_SECTOR_SIZE) != 0) return  OTA_ERR_IO;
    }
    // 拼16字节头
    uint8_t hdr[IMG_HDR_SIZE];
    memcpy(hdr + 0, IMG_MAGIC, 4);
    wr_u32(hdr + 4, version);
    wr_u32(hdr + 8, (uint32_t)len);
    wr_u32(hdr + 12, crc32_calc(payload, len));

    if(flash_program(addr, hdr, 16) != 0) return OTA_ERR_IO;

    if(len > 0){
        if(flash_program(addr + 16, payload, len) != 0) return OTA_ERR_IO;
    }

    /* image_check 成功返回 OTA_OK(0)，失败返回负数。成功时不能当成坏镜像。 */
    if(image_check(slot, NULL) != OTA_OK) return OTA_ERR_BADIMAGE;
    return OTA_OK;
}

/* TODO 7: boot 分区 = magic "BOOT" | version(4) | len(4) | crc32(4) | 64 字节固定 blob。
 * 固定 blob 自己定一个确定字节序列（例如 blob[i] = 0xA5 ^ (i*13)）。
 * boot_region_check 校验它；boot_region_write 擦 boot 扇区并写入它。 */
static int boot_region_check(void)
{
    uint8_t hdr[BOOT_HDR_SIZE];
    uint8_t disk_blob[BOOT_BLOB_LEN];
    uint8_t expect_blob[BOOT_BLOB_LEN];

    if(flash_read(OTA_BOOT_ADDR, hdr, BOOT_HDR_SIZE) != 0) return OTA_ERR_BADIMAGE;
    if(memcmp(hdr, BOOT_MAGIC, 4) != 0) return OTA_ERR_BADIMAGE;
    //版本号不一定是1， 跳过
    if(rd_u32(hdr + 8) != BOOT_BLOB_LEN) return OTA_ERR_BADIMAGE;

    if(flash_read(OTA_BOOT_ADDR + BOOT_HDR_SIZE, disk_blob, BOOT_BLOB_LEN) != 0) {
        return OTA_ERR_BADIMAGE;
    }

    for(uint8_t i = 0; i < BOOT_BLOB_LEN; i++){
        expect_blob[i] = 0xA5 ^ (i * 13);
    }
    if(memcmp(disk_blob, expect_blob, BOOT_BLOB_LEN) != 0) return OTA_ERR_BADIMAGE;
    if(crc32_calc(disk_blob, BOOT_BLOB_LEN) != rd_u32(hdr + 12)) return OTA_ERR_BADIMAGE;
    return OTA_OK;
}

static int boot_region_write(void)
{
    uint8_t expect_blob[BOOT_BLOB_LEN];
    uint8_t hdr[BOOT_HDR_SIZE];
    for(uint8_t i = 0; i < BOOT_BLOB_LEN; i++){
        expect_blob[i] = 0xA5 ^ (i * 13);
    }
    memcpy(hdr, BOOT_MAGIC, 4);
    wr_u32(hdr + 4, 1);
    wr_u32(hdr + 8, BOOT_BLOB_LEN);
    wr_u32(hdr + 12, crc32_calc(expect_blob, BOOT_BLOB_LEN));
    if(flash_erase_sector(OTA_BOOT_ADDR) != 0) return OTA_ERR_IO;
    if(flash_program(OTA_BOOT_ADDR, hdr, 16) != 0) return OTA_ERR_IO;
    if(flash_program(OTA_BOOT_ADDR + 16, expect_blob, BOOT_BLOB_LEN) != 0) return OTA_ERR_IO;
    if(boot_region_check() != OTA_OK) return OTA_ERR_BADIMAGE;
    return OTA_OK;
}

/* ===== 对外 API ===== */

int ota_init(const char *image_path)
{
    if (image_path == NULL) return OTA_ERR_INVAL;
    if (flash_init(image_path) != 0) return OTA_ERR_IO;

    /* 空白芯片允许出厂写入 boot；boot 已有内容但校验失败则报错，不悄悄修好 */
    if (boot_region_check() != OTA_OK) {
        uint8_t chunk[OTA_PAGE_SIZE];
        int blank = 1;
        for(uint32_t off = 0; off < OTA_BOOT_SIZE; off += OTA_PAGE_SIZE){
            if(flash_read(OTA_BOOT_ADDR + off, chunk, OTA_PAGE_SIZE) != 0) return OTA_ERR_IO;
            for(uint32_t i = 0; i < OTA_PAGE_SIZE; i++){
                if(chunk[i] != 0xFF) blank = 0;
            }
        }
        if(!blank) return OTA_ERR_BADIMAGE;
        int rc = boot_region_write();
        if (rc != OTA_OK) return rc;
    }

    env_load();
    return OTA_OK;
}

int ota_install(int slot, const void *payload, size_t len, uint32_t version)
{
    /* TODO 9: 校验参数（slot 合法、payload/len 合法）→ image_write(slot,...) →
     * g_env.active = slot; g_env.trial = OTA_TRIAL_NONE; g_env.boot_count = 0; env_save()。
     * env_save 失败则 env_load() 把内存拉回 flash 上的旧 env。
     * 成功返回 OTA_OK。
     */
    if(slot != OTA_SLOT_A && slot != OTA_SLOT_B) return OTA_ERR_INVAL;
    if(payload == NULL && len > 0) return OTA_ERR_INVAL;
    if(len > IMG_MAX_PAYLOAD) return OTA_ERR_INVAL;
    int rc = image_write(slot, payload, len, version);
    if(rc != OTA_OK) return rc;
    g_env.active = (uint8_t)slot;
    g_env.trial = OTA_TRIAL_NONE;
    g_env.boot_count = 0;
    g_env.max_boot = OTA_MAX_BOOT;
    rc = env_save();
    if(rc != OTA_OK){
        env_load();
        return rc;
    }
    return OTA_OK;
}

int ota_upgrade(const void *payload, size_t len, uint32_t version)
{
    /* TODO 10: 校验；g_env.trial != OTA_TRIAL_NONE → OTA_ERR_STATE；
     * target = (active == A) ? B : A；
     * image_write(target,...) 成功后再 g_env.trial = target; g_env.boot_count = 0; env_save()。
     * 镜像失败时 env 必须保持原样。env_save 失败则 env_load() 把内存拉回 flash 上的旧 env。 */
    if(payload == NULL || len == 0 || len > IMG_MAX_PAYLOAD) return OTA_ERR_INVAL;
    if(g_env.trial != OTA_TRIAL_NONE) return OTA_ERR_STATE;
    uint8_t target = (g_env.active == OTA_SLOT_A) ? OTA_SLOT_B : OTA_SLOT_A;
    int rc = image_write(target, payload, len, version);
    if(rc != OTA_OK) return rc;

    g_env.trial = (uint8_t)target;
    g_env.boot_count = 0;
    rc = env_save();
    if(rc != OTA_OK){
        env_load();
        return rc;
    }
    return OTA_OK;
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
     * 注意 count 比较在自增之前（上限 = max_boot 次试运行）。
     * 写 env 失败则 env_load() 把内存拉回 flash 上的旧 env。 */
    if(slot_out == NULL) return OTA_ERR_INVAL;
    env_load();
    int chosen;
    if(g_env.trial != OTA_TRIAL_NONE){
        if(image_check(g_env.trial, NULL) != OTA_OK){
            g_env.trial = OTA_TRIAL_NONE;
            g_env.boot_count = 0;
            int rc = env_save();
            if(rc != OTA_OK){
                env_load();
                return rc;
            }
            chosen = g_env.active;
        }else if(g_env.boot_count >= g_env.max_boot){
            g_env.trial = OTA_TRIAL_NONE;
            g_env.boot_count = 0;
            int rc = env_save();
            if(rc != OTA_OK){
                env_load();
                return rc;
            }
            chosen = g_env.active;
        }else{
            g_env.boot_count++;
            int rc = env_save();
            if(rc != OTA_OK){
                env_load();
                return rc;
            }
            chosen = g_env.trial;
        }
    }else{
        chosen = g_env.active;
    }
    if(image_check(chosen, NULL) != OTA_OK) return OTA_ERR_BADIMAGE;
    *slot_out = chosen;
    return OTA_OK;
}

int ota_confirm(int running_slot)
{
    /* TODO 12: running_slot == trial → 转正（active=running_slot、trial=无、boot_count=0、env_save）；
     * running_slot == active → OTA_OK（幂等）；其余 → OTA_ERR_STATE。 */
    if(running_slot != OTA_SLOT_A && running_slot != OTA_SLOT_B) return OTA_ERR_INVAL;
    if(g_env.trial != OTA_TRIAL_NONE && running_slot == g_env.trial){
        g_env.active = (uint8_t)running_slot;
        g_env.trial = OTA_TRIAL_NONE;
        g_env.boot_count = 0;
        int rc = env_save();
        if(rc != OTA_OK){
            env_load();
            return rc;
        }
        return OTA_OK;
    }else if(running_slot == g_env.active){
        return OTA_OK;
    }else return OTA_ERR_STATE;
}

int ota_data_write(const void *data, size_t len)
{
    /* TODO 13: 擦 data 扇区，写 magic "DATA" | len(4) | crc32(4) | payload，
     * 读回校验；长度上限 DATA_MAX_LEN。 */
    /* 建议：
     * 1. len > DATA_MAX_LEN → OTA_ERR_INVAL 或 OTA_ERR_FULL
     *    len > 0 且 data == NULL → OTA_ERR_INVAL
     * 2. 拼 12 字节头：magic "DATA"、len、crc32_calc(data, len)
     * 3. flash_erase_sector(OTA_DATA_ADDR);
     * 4. flash_program(OTA_DATA_ADDR, 头, 12);
     * 5. 若 len > 0：flash_program(OTA_DATA_ADDR + 12, data, len);
     * 6. 读回头和 payload，再算一遍 CRC，对不上 → OTA_ERR_IO
     * 7. 成功 OTA_OK。
     * 升级流程不许碰 data 分区，这个函数是单独给用户数据用的。
     */
    uint8_t hdr[DATA_HDR_SIZE];
    uint8_t disk_hdr[DATA_HDR_SIZE];
    uint8_t disk_payload[DATA_MAX_LEN];
    if(len > DATA_MAX_LEN) return OTA_ERR_INVAL;
    if(data == NULL && len > 0) return OTA_ERR_INVAL;
    memcpy(hdr, DATA_MAGIC, 4);
    wr_u32(hdr + 4, (uint32_t)len);
    wr_u32(hdr + 8, crc32_calc(data, len));
    if(flash_erase_sector(OTA_DATA_ADDR) != 0) return OTA_ERR_IO;
    if(flash_program(OTA_DATA_ADDR, hdr, 12) != 0) return OTA_ERR_IO;
    if(len > 0) if(flash_program(OTA_DATA_ADDR + 12, data, len) != 0) return OTA_ERR_IO;

    if(flash_read(OTA_DATA_ADDR, disk_hdr, DATA_HDR_SIZE) != 0) return OTA_ERR_IO;
    if(memcmp(disk_hdr, DATA_MAGIC, 4) != 0) return OTA_ERR_IO;
    if(rd_u32(disk_hdr + 4) != (uint32_t)len) return OTA_ERR_IO;

    if(len > 0){
        if(flash_read(OTA_DATA_ADDR + DATA_HDR_SIZE, disk_payload, len) != 0) return OTA_ERR_IO;
    }
    if(crc32_calc(disk_payload, len) != rd_u32(disk_hdr + 8)) return OTA_ERR_IO;
    return OTA_OK;
}

int ota_data_read(void *buf, size_t cap, size_t *out_len)
{
    /* TODO 14: 校验 magic/len/CRC；cap 不够返回 OTA_ERR_FULL 并填 *out_len；
     * 没有有效 data → OTA_ERR_NOTFOUND。 */
    /* 建议：
     * 1. 读 12 字节头。magic 不是 "DATA" → OTA_ERR_NOTFOUND（擦除态也走这里）。
     * 2. len = rd_u32(头 + 4);  len > DATA_MAX_LEN → OTA_ERR_NOTFOUND
     * 3. 读 payload，crc32_calc 必须等于头里的 crc，否则 OTA_ERR_NOTFOUND。
     * 4. 若 out_len != NULL，*out_len = len;  即使后面缓冲不够也要先填所需长度。
     * 5. 若 len > 0：
     *      buf == NULL 或 cap < len → OTA_ERR_FULL
     *      否则 memcpy(buf, payload, len)
     * 6. return OTA_OK;
     */
    uint8_t disk_hdr[DATA_HDR_SIZE];
    uint8_t disk_payload[DATA_MAX_LEN];
    if(flash_read(OTA_DATA_ADDR, disk_hdr, DATA_HDR_SIZE) != 0) return OTA_ERR_IO;
    if(memcmp(disk_hdr, DATA_MAGIC, 4) != 0) return OTA_ERR_NOTFOUND;
    uint32_t len = rd_u32(disk_hdr + 4);
    if(len > DATA_MAX_LEN) return OTA_ERR_NOTFOUND;
    if(flash_read(OTA_DATA_ADDR + DATA_HDR_SIZE, disk_payload, len) != 0) return OTA_ERR_IO;
    if(crc32_calc(disk_payload, len) != rd_u32(disk_hdr + 8)) return OTA_ERR_NOTFOUND;
    if(out_len != NULL) *out_len = len;
    if(len > 0){
        if(buf == NULL || cap < len) return OTA_ERR_FULL;
        memcpy(buf, disk_payload, len);
    }
    return OTA_OK;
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
