/* OTA 客户端：固件下载/写槽/回滚确认 + 网页 API 入口 */
#pragma once
#include <stdbool.h>

void ota_client_start(void);                 /* 启动回滚确认 + 网页 API 服务 */
bool ota_apply_from_server(const char *file); /* 从 PC 服务器下载 file 并升级（同步，成功后由调用方重启） */
