/* WS2812 灯效模块：RMT 驱动，按固件版本自动选择灯效
 * v0.1.x -> 红色呼吸；v0.2.x -> 蓝色跑马
 * 独立任务控制帧率，不阻塞主流程
 */
#pragma once

void led_effects_init(void);   /* 初始化 RMT + WS2812 */
void led_effects_start(void);  /* 创建灯效任务 */
