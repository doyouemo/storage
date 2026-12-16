#ifndef KV_H
#define KV_H

#include <stddef.h>
#include <stdint.h>

/* 表容量上限（固定大小，避免动态分配） */
#define KV_KEY_MAX      64u
#define KV_VAL_MAX      1024u
#define KV_MAX_ENTRIES  16u

/* 返回值：0 成功，负数为错误 */
#define KV_OK           0
#define KV_ERR_NOTFOUND -1
#define KV_ERR_INVAL    -2
#define KV_ERR_FULL     -3
#define KV_ERR_IO       -4

/*
 * kv_init: 打开/初始化镜像并扫描两个槽，恢复到最后一次有效提交。
 *          image_path 不存在时创建全 0xFF 的 8 KB 镜像。首次上电空表返回 OK。
 */
int kv_init(const char *image_path);

/*
 * kv_write: 写入或覆盖一个 key。返回 KV_OK 之后，该写入必须在任何掉电后都能读回。
 *           key/len 非法返回 KV_ERR_INVAL；表满或快照装不下返回 KV_ERR_FULL。
 */
int kv_write(const char *key, const void *val, size_t len);

/*
 * kv_read: 读 key。buf/cap 不够时返回 KV_ERR_FULL 并把所需长度写进 *out_len（可传 NULL）。
 */
int kv_read(const char *key, void *buf, size_t cap, size_t *out_len);

/*
 * kv_erase: 删除 key。key 不存在也返回 KV_OK（幂等）。
 */
int kv_erase(const char *key);

/* kv_close: 关闭镜像（可选；测试里用于模拟重上电前收尾）。 */
void kv_close(void);

#endif /* KV_H */
