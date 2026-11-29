/* WS2812 灯效实现：RMT 驱动，按固件版本选择灯效 */
#include "led_effects.h"
#include "esp_log.h"
#include "esp_app_desc.h"
#include "led_strip.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <math.h>

#define WS2812_GPIO   17
#define WS2812_NUM    10      /* 灯带 10 颗 */
#define FRAME_MS      20      /* 帧间隔 20ms（50fps，无闪烁感） */

static const char *TAG = "led";
static led_strip_handle_t s_strip;

/* 按固件版本选择灯效：0.1 红呼吸 / 0.2 蓝扫描 / 0.3 彩虹跑马 / 0.4 流星拖尾
 * （任务1三种灯效 + 蓝扫描，OTA 换版本即换灯效）
 */
static void effect_red_breathe(uint32_t frame);   /* 0.1 */
static void effect_blue_scan(uint32_t frame);     /* 0.2 */
static void effect_rainbow(uint32_t frame);       /* 0.3 */
static void effect_comet(uint32_t frame);         /* 0.4 */

static void pick_effect(const char *version, void (**fx)(uint32_t), const char **name)
{
    /* version 形如 "0.3.0"，取第 3 个字符 */
    char minor = version[2];
    switch (minor) {
    case '1':  *fx = effect_red_breathe;  *name = "red breathing";   break;
    case '2':  *fx = effect_blue_scan;    *name = "blue scan";       break;
    case '3':  *fx = effect_rainbow;      *name = "rainbow marquee"; break;
    default:   *fx = effect_comet;        *name = "comet trail";     break;
    }
}

/* HSV 转 RGB（彩虹跑马用）：h 0~255，s/v 0~255 */
static void hsv2rgb(int h, int v, int *r, int *g, int *b)
{
    int region = h / 43;            /* 6 个色区 */
    int rem = (h % 43) * 255 / 43;  /* 区内渐变 0~255 */
    switch (region) {
    case 0: *r = v; *g = rem; *b = 0; break;
    case 1: *r = v - rem; *g = v; *b = 0; break;
    case 2: *r = 0; *g = v; *b = rem; break;
    case 3: *r = 0; *g = v - rem; *b = v; break;
    case 4: *r = rem; *g = 0; *b = v; break;
    default: *r = v; *g = 0; *b = v - rem; break;
    }
}

/* 彩虹跑马：HSV 色相沿灯带流转，整体缓慢滚动 */
static void effect_rainbow(uint32_t frame)
{
    int base = (frame * 2) & 255;   /* 每 2 帧色相推进 1 格 */
    for (int i = 0; i < WS2812_NUM; i++) {
        int r, g, b;
        hsv2rgb((base + i * 256 / WS2812_NUM) & 255, 255, &r, &g, &b);
        led_strip_set_pixel(s_strip, i, r, g, b);
    }
    led_strip_refresh(s_strip);
}

/* 流星拖尾：一颗高亮白色 LED 沿灯带移动（80ms/格），后方亮度逐级衰减成拖尾 */
static void effect_comet(uint32_t frame)
{
    int pos = (frame / 4) % (WS2812_NUM + 6);   /* 每 4 帧(80ms)移动一格，慢速流星 */
    static const int tail[6] = { 255, 180, 120, 70, 35, 12 };
    for (int i = 0; i < WS2812_NUM; i++) {
        int d = pos - i;                        /* 头部到本灯的距离 */
        if (d < 0) {
            d += WS2812_NUM + 6;
        }
        int v = (d < 6) ? tail[d] : 0;
        led_strip_set_pixel(s_strip, i, v, v, v);   /* 白色流星 */
    }
    led_strip_refresh(s_strip);
}

/* 红色呼吸：全灯同步 0 -> 255 -> 0 正弦渐变，周期 2s（100 帧） */
static void effect_red_breathe(uint32_t frame)
{
    float ph = (frame % 100) / 100.0f * 2 * M_PI;
    int r = (int)((sinf(ph) * 0.5f + 0.5f) * 255.0f);
    for (int i = 0; i < WS2812_NUM; i++) {
        led_strip_set_pixel(s_strip, i, r, 0, 0);
    }
    led_strip_refresh(s_strip);
}

/* 蓝色扫描：3 颗蓝灯组成光组，自灯带中部出发，左右往返扫描（跑马灯式） */
static void effect_blue_scan(uint32_t frame)
{
    const int group = 3;                    /* 光组宽度：3 颗 */
    const int max = WS2812_NUM - group;     /* 光组头部可达的最大位置 7 */
    int t = (frame / 6 + 3) % (2 * max);    /* 每 6 帧移动一格(120ms)；相位+3 使起始位在中部 */
    int head = (t < max) ? t : 2 * max - t; /* 三角波 0..7..0，往返扫描 */
    for (int i = 0; i < WS2812_NUM; i++) {
        int v = (i >= head && i < head + group) ? 200 : 0;
        led_strip_set_pixel(s_strip, i, 0, 0, v);
    }
    led_strip_refresh(s_strip);
}

static void led_task(void *arg)
{
    void (*fx)(uint32_t);
    const char *name;
    pick_effect(esp_app_get_description()->version, &fx, &name);
    ESP_LOGI(TAG, "LED effect: %s (firmware %s)",
             name, esp_app_get_description()->version);
    uint32_t frame = 0;
    while (1) {
        fx(frame);
        frame++;
        vTaskDelay(pdMS_TO_TICKS(FRAME_MS));
    }
}

void led_effects_init(void)
{
    led_strip_config_t strip_cfg = {
        .strip_gpio_num = WS2812_GPIO,
        .max_leds = WS2812_NUM,
        .led_model = LED_MODEL_WS2812,
        .color_component_format = LED_STRIP_COLOR_COMPONENT_FMT_GRB,
        .flags.invert_out = false,
    };
    led_strip_rmt_config_t rmt_cfg = {
        .clk_src = RMT_CLK_SRC_DEFAULT,
        .resolution_hz = 10 * 1000 * 1000,   /* 10MHz -> 100ns 时序分辨率 */
        .mem_block_symbols = 64,
        .flags.with_dma = false,
    };
    ESP_ERROR_CHECK(led_strip_new_rmt_device(&strip_cfg, &rmt_cfg, &s_strip));
    led_strip_clear(s_strip);
    ESP_LOGI(TAG, "WS2812 ready: %d LEDs on GPIO%d (RMT)", WS2812_NUM, WS2812_GPIO);
}

void led_effects_start(void)
{
    xTaskCreate(led_task, "led_task", 4096, NULL, 5, NULL);
}
