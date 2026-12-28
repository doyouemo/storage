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
    //6.读payload。头和 payload 必须用两个缓冲，否则后面会把 hdr 冲掉
    uint8_t payload[IMG_MAX_PAYLOAD];
    if(flash_read(addr + 16, payload, payload_len) != 0) return OTA_ERR_BADIMAGE;
    //7.算CRC，和头里保存的 payload_crc 比
    uint32_t crc = crc32_calc(payload, payload_len);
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
     *
     * 建议：
     * 1. 若 len > IMG_MAX_PAYLOAD → OTA_ERR_INVAL 或按调用方约定失败。
     *    payload == NULL 且 len > 0 → 失败。
     * 2. addr = slot_addr(slot);
     * 3. for (i = 0; i < OTA_SLOT_SIZE / OTA_SECTOR_SIZE; i++)
     *      flash_erase_sector(addr + i * OTA_SECTOR_SIZE);
     *    任一失败 → OTA_ERR_IO。
     * 4. 拼 16 字节头：
     *      magic "OTA1"
     *      version
     *      payload_len = len
     *      payload_crc = crc32_calc(payload, len)
     * 5. flash_program(addr, 头, 16);
     * 6. 若 len > 0：flash_program(addr + 16, payload, len);
     * 7. 读回校验：image_check(slot, NULL)。
     *    失败说明写进去的内容不对，返回它的错误码（通常是 OTA_ERR_BADIMAGE）。
     * 8. 成功返回 OTA_OK。
     * 本函数只写槽，不要改 env。env 由 install/upgrade 在镜像成功后再改。
     */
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
    /* 建议：
     * 1. 读 16 字节头 + 64 字节 blob。
     * 2. magic 必须是 "BOOT"。
     * 3. version 可用固定值，例如 1；len 必须等于 BOOT_BLOB_LEN（64）。
     * 4. 按同样规则生成一份期望 blob，和盘上读出的 64 字节 memcmp。
     * 5. crc32_calc(blob, 64) 必须等于头里的 crc。
     * 6. 全过返回 OTA_OK，否则 OTA_ERR_BADIMAGE。
     */
    return OTA_ERR_BADIMAGE;
}

static int boot_region_write(void)
{
    /* 建议：
     * 1. 生成同样的 64 字节 blob，crc = crc32_calc(blob, 64)。
     * 2. 拼 16 字节头：magic "BOOT"、version=1、len=64、crc。
     * 3. flash_erase_sector(OTA_BOOT_ADDR);
     * 4. flash_program(OTA_BOOT_ADDR, 头, 16);
     * 5. flash_program(OTA_BOOT_ADDR + 16, blob, 64);
     * 6. 失败返回 OTA_ERR_IO，成功返回 OTA_OK。
     * check 和 write 必须用同一套 blob 规则，否则 init 写完后 check 会对不上。
     */
    return OTA_ERR_IO;
}

/* ===== 对外 API ===== */

int ota_init(const char *image_path)
{
    if (image_path == NULL) return OTA_ERR_INVAL;
    if (flash_init(image_path) != 0) return OTA_ERR_IO;
    /* TODO 8: boot 分区无效则 boot_region_write()；然后 env_load()。 */
    /* 建议：
     * 1. 若 boot_region_check() != OTA_OK：
     *      全新镜像或 boot 坏了，调用 boot_region_write()。
     *      写失败 → OTA_ERR_IO。
     * 2. env_load();   把 env 读进 g_env。没有有效 env 时它会填默认值。
     * 3. return OTA_OK;
     */
    return OTA_OK;
}

int ota_install(int slot, const void *payload, size_t len, uint32_t version)
{
    /* TODO 9: 校验参数（slot 合法、payload/len 合法）→ image_write(slot,...) →
     * g_env.active = slot; g_env.trial = OTA_TRIAL_NONE; g_env.boot_count = 0; env_save()。
     * 成功返回 OTA_OK。 */
    /* 建议：
     * 1. slot 不是 A/B → OTA_ERR_INVAL
     * 2. payload == NULL 或 len == 0 或 len > IMG_MAX_PAYLOAD → OTA_ERR_INVAL
     * 3. rc = image_write(slot, payload, len, version);
     *    失败就把 rc 返回，此时不要改 env。
     * 4. 镜像成功后再改内存里的 g_env：
     *      g_env.active = (uint8_t)slot;
     *      g_env.trial = OTA_TRIAL_NONE;
     *      g_env.boot_count = 0;
     *      g_env.max_boot = OTA_MAX_BOOT;
     * 5. return env_save();
     */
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
    /* 建议：
     * 1. payload == NULL 或 len == 0 或 len > IMG_MAX_PAYLOAD → OTA_ERR_INVAL
     * 2. 若 g_env.trial != OTA_TRIAL_NONE → OTA_ERR_STATE
     *    试运行还没 confirm，不允许再升一次。
     * 3. target = (g_env.active == OTA_SLOT_A) ? OTA_SLOT_B : OTA_SLOT_A;
     *    永远写当前 active 的另一槽，active 槽升级期间不许擦。
     * 4. rc = image_write(target, payload, len, version);
     *    失败直接 return rc，g_env 和 flash 上的 env 都不要动。
     * 5. 镜像成功后：
     *      g_env.trial = (uint8_t)target;
     *      g_env.boot_count = 0;
     *      active 保持不变
     *    然后 return env_save();
     *    这一步才是“下次启动去试新槽”的开关。
     */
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
    /* 建议：
     * 1. slot_out == NULL → OTA_ERR_INVAL
     * 2. 先 env_load();  保证看到 flash 上最新的 env。
     * 3. 若 g_env.trial != OTA_TRIAL_NONE：
     *      a. image_check(g_env.trial, NULL) 失败：
     *           g_env.trial = OTA_TRIAL_NONE;
     *           g_env.boot_count = 0;
     *           env_save();          失败 → OTA_ERR_IO
     *           chosen = g_env.active;
     *      b. 否则若 g_env.boot_count >= g_env.max_boot：
     *           同样清 trial、boot_count=0、env_save()，chosen = active。
     *           这就是回滚。比较必须在 ++ 之前。
     *           测试会先成功试运行 OTA_MAX_BOOT 次，第 4 次才回滚。
     *      c. 否则：
     *           g_env.boot_count++;
     *           env_save();
     *           chosen = g_env.trial;
     * 4. 若没有 trial：chosen = g_env.active;
     * 5. image_check(chosen, NULL) 失败 → OTA_ERR_BADIMAGE
     * 6. *slot_out = chosen; return OTA_OK;
     */
    (void)slot_out;
    return OTA_ERR_IO;
}

int ota_confirm(int running_slot)
{
    /* TODO 12: running_slot == trial → 转正（active=running_slot、trial=无、boot_count=0、env_save）；
     * running_slot == active → OTA_OK（幂等）；其余 → OTA_ERR_STATE。 */
    /* 建议：
     * 1. running_slot 不是 A/B → OTA_ERR_INVAL
     * 2. 若 g_env.trial != OTA_TRIAL_NONE 且 running_slot == g_env.trial：
     *      g_env.active = (uint8_t)running_slot;
     *      g_env.trial = OTA_TRIAL_NONE;
     *      g_env.boot_count = 0;
     *      return env_save();
     * 3. 若 running_slot == g_env.active：
     *      已经是确认态，直接 return OTA_OK，不必再写 flash。
     * 4. 其他情况 → OTA_ERR_STATE
     *    例如正在试 B，却拿 A 来 confirm，且 A 也不是“已经 active 且无 trial”的幂等路径时，
     *    按上面 2、3 的顺序判断即可。
     */
    (void)running_slot;
    return OTA_ERR_IO;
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
    (void)data;
    (void)len;
    return OTA_ERR_IO;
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
