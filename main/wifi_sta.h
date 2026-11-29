/* WiFi STA 模块：P4 通过 esp_hosted 驱动 C6 从机联网 */
#pragma once
#include <stdint.h>
#include <stdbool.h>

void wifi_sta_init(void);                 /* 初始化 + 发起连接（异步） */
bool wifi_sta_wait_ip(uint32_t timeout_s); /* 阻塞等待拿到 IP */
