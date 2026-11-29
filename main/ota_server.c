/* 设备端 OTA API（esp_http_server）：
 * GET  /api/info            -> 设备固件状态 JSON
 * POST /api/upgrade?file=x  -> 从 PC 服务器下载 x 并升级，成功后重启
 */
#include "ota_server.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_app_desc.h"
#include "esp_ota_ops.h"
#include "ota_client.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <string.h>

static const char *TAG = "ota_srv";

static const char *img_state_str(esp_ota_img_states_t st)
{
    switch (st) {
    case ESP_OTA_IMG_PENDING_VERIFY: return "pending_verify";
    case ESP_OTA_IMG_VALID:          return "valid";
    case ESP_OTA_IMG_INVALID:        return "invalid";
    case ESP_OTA_IMG_ABORTED:        return "aborted";
    default:                         return "undefined";
    }
}

static esp_err_t api_info_handler(httpd_req_t *req)
{
    const esp_app_desc_t *app = esp_app_get_description();
    const esp_partition_t *run = esp_ota_get_running_partition();
    esp_ota_img_states_t st = ESP_OTA_IMG_UNDEFINED;
    esp_ota_get_state_partition(run, &st);

    /* 全部应用槽位：[label, version, state]，回滚可见性（invalid 标记在非运行槽上） */
    char slots[384] = "";
    int off = 0;
    bool first = true;
    esp_partition_iterator_t it = esp_partition_find(ESP_PARTITION_TYPE_APP,
                                                     ESP_PARTITION_SUBTYPE_ANY, NULL);
    while (it) {
        const esp_partition_t *p = esp_partition_get(it);
        esp_app_desc_t desc;
        const char *ver = "-";
        if (esp_ota_get_partition_description(p, &desc) == ESP_OK) {
            ver = desc.version;
        }
        const char *state = "-";
        esp_ota_img_states_t s;
        if (esp_ota_get_state_partition(p, &s) == ESP_OK) {
            state = img_state_str(s);
        }
        off += snprintf(slots + off, sizeof(slots) - off,
                        "%s[\"%s\",\"%s\",\"%s\"]",
                        first ? "" : ",", p->label, ver, state);
        first = false;
        it = esp_partition_next(it);
    }
    esp_partition_iterator_release(it);

    char buf[640];
    snprintf(buf, sizeof(buf),
             "{\"version\":\"%s\",\"partition\":\"%s\",\"state\":\"%s\","
             "\"project\":\"%s\",\"build\":\"%s %s\",\"idf\":\"%s\",\"slots\":[%s]}",
             app->version, run->label, img_state_str(st),
             app->project_name, app->date, app->time, app->idf_ver, slots);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    httpd_resp_send(req, buf, HTTPD_RESP_USE_STRLEN);
    return ESP_OK;
}

static esp_err_t api_upgrade_handler(httpd_req_t *req)
{
    char query[96] = {0}, file[64] = {0};
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) != ESP_OK ||
        httpd_query_key_value(query, "file", file, sizeof(file)) != ESP_OK ||
        file[0] == '\0' || strchr(file, '/') || strchr(file, '\\')) {
        httpd_resp_set_type(req, "application/json");
        httpd_resp_send(req, "{\"ok\":false,\"msg\":\"bad file param\"}", HTTPD_RESP_USE_STRLEN);
        return ESP_OK;
    }
    ESP_LOGI(TAG, "web upgrade requested: %s", file);
    ota_result_t res;
    bool ok = ota_apply_from_server(file, &res);
    httpd_resp_set_type(req, "application/json");
    if (ok) {
        /* mode 带给网页展示：delta=差分 / fallback_full=差分基准不匹配回退整包 / full=整包 */
        const char *mode = (res.mode == OTA_MODE_DELTA) ? "delta"
                         : (res.mode == OTA_MODE_FALLBACK_FULL) ? "fallback_full"
                         : "full";
        char buf[160];
        snprintf(buf, sizeof(buf),
                 "{\"ok\":true,\"msg\":\"upgrade done, rebooting\",\"mode\":\"%s\","
                 "\"transferred\":%d,\"image\":%d}",
                 mode, res.transferred, res.image_bytes);
        httpd_resp_send(req, buf, HTTPD_RESP_USE_STRLEN);
    } else {
        httpd_resp_send(req,
                        "{\"ok\":false,\"msg\":\"upgrade failed, old firmware kept\"}",
                        HTTPD_RESP_USE_STRLEN);
    }
    if (ok) {
        ESP_LOGI(TAG, "rebooting to new firmware in 1s...");
        vTaskDelay(pdMS_TO_TICKS(1000));
        esp_restart();
    }
    return ESP_OK;
}

/* OPTIONS 预检：浏览器跨私网访问（Private Network Access）会先发预检请求 */
static esp_err_t cors_options_handler(httpd_req_t *req)
{
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Methods", "GET, POST, OPTIONS");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Headers", "*");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Private-Network", "true");
    httpd_resp_send(req, NULL, 0);
    return ESP_OK;
}

void ota_server_start(void)
{
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.stack_size = 16384;   /* 升级在 httpd 任务里执行（esp_http_client 需要较大栈） */
    httpd_handle_t server = NULL;
    if (httpd_start(&server, &cfg) == ESP_OK) {
        httpd_uri_t info        = { .uri = "/api/info",    .method = HTTP_GET,     .handler = api_info_handler };
        httpd_uri_t info_opt    = { .uri = "/api/info",    .method = HTTP_OPTIONS, .handler = cors_options_handler };
        httpd_uri_t upg         = { .uri = "/api/upgrade", .method = HTTP_POST,    .handler = api_upgrade_handler };
        httpd_uri_t upg_opt     = { .uri = "/api/upgrade", .method = HTTP_OPTIONS, .handler = cors_options_handler };
        httpd_register_uri_handler(server, &info);
        httpd_register_uri_handler(server, &info_opt);
        httpd_register_uri_handler(server, &upg);
        httpd_register_uri_handler(server, &upg_opt);
        ESP_LOGI(TAG, "http api ready on port %d (/api/info, /api/upgrade)", cfg.server_port);
    } else {
        ESP_LOGE(TAG, "httpd start failed");
    }
}
