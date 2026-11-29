/* OTA 客户端：固件下载/写槽/回滚确认 + 网页 API 入口 */
#pragma once
#include <stdbool.h>

/* 升级方式（供网页展示） */
typedef enum {
    OTA_MODE_FULL = 0,        /* 整包镜像 */
    OTA_MODE_DELTA = 1,       /* 差分还原 */
    OTA_MODE_FALLBACK_FULL = 2, /* 差分基准不匹配，自动回退整包 */
} ota_mode_t;

typedef struct {
    ota_mode_t mode;
    int transferred;   /* 实际传输字节数（差分=补丁大小） */
    int image_bytes;   /* 新固件镜像字节数（整包大小） */
} ota_result_t;

void ota_client_start(void);  /* 启动回滚确认 + 网页 API 服务 */
/* 从 PC 服务器下载 file 并升级（同步，成功后由调用方重启）。
   res 可为 NULL；成功时填入升级方式与字节数 */
bool ota_apply_from_server(const char *file, ota_result_t *res);
