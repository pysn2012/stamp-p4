/* OTA 核心实现：
 * 1. 新固件 pending-verify 时，联网稳定 5 秒即确认（解除回滚保护）
 * 2. 下载文件按首字节自动分流：
 *    0xE9                     -> ESP 整包镜像（esp_ota_ops 三段式）
 *    10 DE CD FC + 64字节头   -> 差分包（esp_delta_ota 流式还原）
 *    差分包 64B 头 = magic(4) + 基准固件SHA256(32) + 保留(28)
 * 3. 差分基准 SHA256 不匹配 -> 自动回退下载对应版本整包（加分项）
 * 4. 收尾统一：esp_ota_end 校验 + esp_ota_set_boot_partition 切槽
 */
#include "ota_client.h"
#include "ota_server.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_delta_ota.h"
#include "esp_http_client.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <string.h>
#include <stdio.h>

/* PC 服务器地址来自 menuconfig：ESP-IDF → Open Project Configuration → 搜索 OTA_SERVER */
#define OTA_SERVER_URL   CONFIG_OTA_SERVER_URL

#define OTA_BUF_SIZE     8192
#define DELTA_HDR_SIZE   64

static const char *TAG = "ota";
static char s_buf[OTA_BUF_SIZE];
static const esp_partition_t *s_src_part;   /* 差分还原底稿：当前运行分区 */
static esp_ota_handle_t s_ota_handle;
static int s_merged_bytes;                  /* 差分还原出的新固件字节数 */

/* ---- esp_delta_ota 回调：底稿直接读运行分区，零额外存储 ---- */
static esp_err_t delta_read_cb(uint8_t *buf, size_t size, int src_offset)
{
    return esp_partition_read(s_src_part, src_offset, buf, size);
}

static esp_err_t delta_write_cb(const uint8_t *buf, size_t size)
{
    s_merged_bytes += size;
    if (s_merged_bytes / 65536 > (s_merged_bytes - size) / 65536) {
        ESP_LOGI(TAG, "restored %d bytes of new image so far", s_merged_bytes);
    }
    return esp_ota_write(s_ota_handle, buf, size);
}

/* 差分包名 delta_<base>_to_<target>.bin -> 对应整包名 ota_led_<target>.bin */
static bool delta_full_fallback_name(const char *delta_file, char *out, size_t out_sz)
{
    const char *to = strstr(delta_file, "_to_");
    if (!to) {
        return false;
    }
    const char *target = to + 4;
    const char *dot = strstr(target, ".bin");
    if (!dot) {
        return false;
    }
    snprintf(out, out_sz, "ota_led_%.*s.bin", (int)(dot - target), target);
    return true;
}

/* 下载 file 并应用（整包/差分自动分流）。成功后由调用方重启。
   res 可为 NULL；成功时填入升级方式与字节数 */
static bool ota_download_and_apply(const char *file, ota_result_t *res)
{
    bool ok = false;
    bool is_delta = false;
    bool in_ota = false;                    /* esp_ota_begin 已调用 */
    bool delta_inited = false;
    esp_delta_ota_handle_t dh = NULL;
    esp_http_client_handle_t client = NULL;
    char url[192];
    int total = 0;

    if (res) {
        res->mode = OTA_MODE_FULL;
        res->transferred = 0;
        res->image_bytes = 0;
    }

    const esp_partition_t *upd = esp_ota_get_next_update_partition(NULL);
    if (!upd) {
        ESP_LOGE(TAG, "no update partition found");
        return false;
    }
    snprintf(url, sizeof(url), OTA_SERVER_URL "/%s", file);
    ESP_LOGI(TAG, "upgrade: %s -> %s (offset 0x%06lx)", file, upd->label,
             (unsigned long)upd->address);

    esp_http_client_config_t cfg = { .url = url, .timeout_ms = 8000 };
    client = esp_http_client_init(&cfg);
    if (!client || esp_http_client_open(client, 0) != ESP_OK) {
        ESP_LOGE(TAG, "HTTP open failed");
        goto out;
    }
    int clen = esp_http_client_fetch_headers(client);
    int status = esp_http_client_get_status_code(client);
    ESP_LOGI(TAG, "HTTP %d, content-length=%d", status, clen);
    if (status != 200 || clen <= 0) {
        ESP_LOGE(TAG, "bad HTTP response");
        goto out;
    }

    /* 读第一块并按首字节分流 */
    int r = esp_http_client_read(client, s_buf, OTA_BUF_SIZE);
    if (r <= 0) {
        ESP_LOGE(TAG, "no data received");
        goto out;
    }
    total = r;

    if (s_buf[0] == 0xE9) {
        /* ---------- 整包镜像 ---------- */
        ESP_LOGI(TAG, "file type: FULL image (%d bytes)", clen);
        if (esp_ota_begin(upd, OTA_WITH_SEQUENTIAL_WRITES, &s_ota_handle) != ESP_OK) {
            ESP_LOGE(TAG, "esp_ota_begin failed");
            goto out;
        }
        in_ota = true;
        if (esp_ota_write(s_ota_handle, s_buf, r) != ESP_OK) {
            ESP_LOGE(TAG, "esp_ota_write failed");
            goto out;
        }
    } else if (r >= DELTA_HDR_SIZE && s_buf[0] == 0x10 && s_buf[1] == 0xDE &&
               s_buf[2] == 0xCD && s_buf[3] == 0xFC) {
        /* ---------- 差分包 ---------- */
        is_delta = true;
        ESP_LOGI(TAG, "file type: DELTA patch (%d bytes, %d-byte header skipped)", clen, DELTA_HDR_SIZE);
        s_src_part = esp_ota_get_running_partition();
        uint8_t cur[32];
        if (esp_partition_get_sha256(s_src_part, cur) != ESP_OK) {
            ESP_LOGE(TAG, "compute running image sha256 failed");
            goto out;
        }
        if (memcmp(cur, s_buf + 4, 32) != 0) {
            /* 基准不匹配：自动回退下载对应版本整包（加分项） */
            ESP_LOGW(TAG, "delta base SHA256 MISMATCH -> fallback to full package");
            char full_file[96];
            if (delta_full_fallback_name(file, full_file, sizeof(full_file))) {
                esp_http_client_close(client);
                esp_http_client_cleanup(client);
                ESP_LOGI(TAG, "auto fallback: download %s", full_file);
                bool fb_ok = ota_download_and_apply(full_file, res);
                if (fb_ok && res) {
                    res->mode = OTA_MODE_FALLBACK_FULL;   /* 标记：本次实际走了整包回退 */
                }
                return fb_ok;
            }
            ESP_LOGE(TAG, "cannot derive full package name from %s, abort", file);
            goto out;
        }
        ESP_LOGI(TAG, "delta base SHA256 match, applying patch on running image...");
        if (esp_ota_begin(upd, OTA_SIZE_UNKNOWN, &s_ota_handle) != ESP_OK) {
            ESP_LOGE(TAG, "esp_ota_begin failed");
            goto out;
        }
        in_ota = true;
        s_merged_bytes = 0;
        esp_delta_ota_cfg_t dcfg = { .read_cb = delta_read_cb, .write_cb = delta_write_cb };
        dh = esp_delta_ota_init(&dcfg);
        if (!dh) {
            ESP_LOGE(TAG, "esp_delta_ota_init failed");
            goto out;
        }
        delta_inited = true;
        /* 喂入第一块（跳过 64 字节头） */
        if (esp_delta_ota_feed_patch(dh, (const uint8_t *)s_buf + DELTA_HDR_SIZE,
                                     r - DELTA_HDR_SIZE) != ESP_OK) {
            ESP_LOGE(TAG, "feed_patch failed");
            goto out;
        }
    } else {
        ESP_LOGE(TAG, "unknown file type (head %02x %02x %02x %02x)",
                 s_buf[0], s_buf[1], s_buf[2], s_buf[3]);
        goto out;
    }

    /* 继续读剩余数据流式写入/还原 */
    while ((r = esp_http_client_read(client, s_buf, OTA_BUF_SIZE)) > 0) {
        if (total / 65536 != (total + r) / 65536) {
            ESP_LOGI(TAG, "downloaded %d / %d bytes (%d%%)", total + r, clen, (total + r) * 100 / clen);
        }
        total += r;
        if (is_delta) {
            if (esp_delta_ota_feed_patch(dh, (const uint8_t *)s_buf, r) != ESP_OK) {
                ESP_LOGE(TAG, "feed_patch failed at %d", total);
                goto out;
            }
        } else {
            if (esp_ota_write(s_ota_handle, s_buf, r) != ESP_OK) {
                ESP_LOGE(TAG, "esp_ota_write failed at %d", total);
                goto out;
            }
        }
    }
    if (total != clen) {
        ESP_LOGE(TAG, "short read: %d / %d", total, clen);
        goto out;
    }

    /* 收尾：差分先 finalize 还原器，再统一 esp_ota_end 校验 + 切槽 */
    if (is_delta) {
        if (esp_delta_ota_finalize(dh) != ESP_OK) {
            ESP_LOGE(TAG, "delta finalize FAILED");
            goto out;
        }
        esp_delta_ota_deinit(dh);
        dh = NULL;
        delta_inited = false;
        ESP_LOGI(TAG, "delta restore complete: %d patch bytes -> %d bytes new image",
                 total, s_merged_bytes);
        if (res) {
            res->mode = OTA_MODE_DELTA;
            res->image_bytes = s_merged_bytes;
        }
        /* 任务要求 4：传输量对比。还原出的新镜像字节数 = 整包大小 */
        int pm = (s_merged_bytes > 0) ? total * 1000 / s_merged_bytes : 0;
        ESP_LOGW(TAG, "[传输量对比] 差分 %d B / 整包 %d B = %d.%d%% (节省 %d.%d%%)",
                 total, s_merged_bytes,
                 pm / 10, pm % 10, (1000 - pm) / 10, (1000 - pm) % 10);
    }
    if (esp_ota_end(s_ota_handle) != ESP_OK) {
        ESP_LOGE(TAG, "esp_ota_end validate FAILED (image corrupted?)");
        goto out;
    }
    in_ota = false;
    if (esp_ota_set_boot_partition(upd) != ESP_OK) {
        ESP_LOGE(TAG, "set_boot_partition failed");
        goto out;
    }
    ok = true;
    if (res) {
        res->transferred = total;
    }
    ESP_LOGI(TAG, "=== %s OTA OK: %d bytes transferred -> %s ===",
             is_delta ? "DELTA" : "FULL", total, upd->label);

out:
    if (client) {
        esp_http_client_close(client);
        esp_http_client_cleanup(client);
    }
    if (delta_inited || dh) {
        esp_delta_ota_deinit(dh);
    }
    if (!ok && in_ota) {
        esp_ota_abort(s_ota_handle);
        ESP_LOGW(TAG, "upgrade aborted, old firmware untouched");
    }
    return ok;
}

bool ota_apply_from_server(const char *file, ota_result_t *res)
{
    return ota_download_and_apply(file, res);
}

/* 回滚确认任务：新固件联网稳定运行 5 秒即解除 pending-verify */
static void confirm_task(void *arg)
{
    const esp_partition_t *run = esp_ota_get_running_partition();
    esp_ota_img_states_t st;
    if (esp_ota_get_state_partition(run, &st) == ESP_OK && st == ESP_OTA_IMG_PENDING_VERIFY) {
        ESP_LOGI(TAG, "running %s is pending-verify, confirm after 5s stable...", run->label);
        vTaskDelay(pdMS_TO_TICKS(5000));
        esp_ota_mark_app_valid_cancel_rollback();
        ESP_LOGI(TAG, "firmware confirmed (rollback cancelled) -> valid");
    }
    vTaskDelete(NULL);
}

void ota_client_start(void)
{
    xTaskCreate(confirm_task, "ota_cnf", 4096, NULL, 5, NULL);
    ota_server_start();
    ESP_LOGI(TAG, "ota ready, firmware server=%s", OTA_SERVER_URL);
}
