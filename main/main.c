/* Stamp-P4 OTA Demo - T0 骨架：打印固件版本与运行分区 */
#include <stdio.h>
#include "esp_log.h"
#include "esp_app_desc.h"
#include "esp_ota_ops.h"
#include "led_effects.h"
#include "wifi_sta.h"
#include "ota_client.h"

static const char *TAG = "main";

void app_main(void)
{
    const esp_app_desc_t *app = esp_app_get_description();
    const esp_partition_t *run = esp_ota_get_running_partition();

    ESP_LOGI(TAG, "=============================================");
    ESP_LOGI(TAG, "Stamp-P4 OTA Demo (Funpack S5#6 task2)");
    ESP_LOGI(TAG, "firmware version : %s", app->version);
    ESP_LOGI(TAG, "project          : %s", app->project_name);
    ESP_LOGI(TAG, "build            : %s %s", app->date, app->time);
    ESP_LOGI(TAG, "IDF version      : %s", app->idf_ver);
    ESP_LOGI(TAG, "running partition: %s (offset 0x%06lx, size 0x%06lx)",
             run->label, (unsigned long)run->address, (unsigned long)run->size);
    ESP_LOGI(TAG, "=============================================");
    /* T1：WS2812 灯效（版本号决定灯效种类） */
    led_effects_init();
    led_effects_start();
    /* T2：WiFi 联网（C6 从机） */
    wifi_sta_init();
    if (wifi_sta_wait_ip(30)) {
        ESP_LOGI(TAG, "network ready, starting OTA client");
        ota_client_start();
    } else {
        ESP_LOGE(TAG, "wifi connect FAILED (timeout 30s)");
    }
}
