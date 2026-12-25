#ifndef __APP_WIFI_H
#define __APP_WIFI_H

/*************************************************************************/
/* app_wifi.h —— WiFi 协处理器业务层 (ESP-01S 帧协议对接)                  */
/*                                                                       */
/* 【网关数据流中的位置】                                                  */
/*   上行: 传感器采集 -> g_sys_data -> 本模块打包 0x10 帧 -> USART2 ->     */
/*         ESP-01S -> OneNET 物模型                                       */
/*   下行: OneNET 属性设置 -> ESP 发 0x20 帧 -> 本模块写 g_sys_data.ctrl -> */
/*         app_ctrl 任务驱动继电器/蜂鸣器                                  */
/*                                                                       */
/* 帧协议: 0xAA 0x55 + LEN + TYPE + PAYLOAD + CRC16(0xA001, 低字节在前)    */
/*   与 ESP 工程 include/frame_protocol.h 为同一份规范, 修改必须双端同步!   */
/*                                                                       */
/* 分层约束: 本文件不包含 gd32f30x.h, 只通过 bsp_uart2.h 的原始字节流接口   */
/*           访问硬件, 波特率由 User 层传入。                              */
/*************************************************************************/

#include "bsp_common.h"

/* 帧类型(与 ESP 端 frame_protocol.h 一致) */
#define APP_WIFI_TYPE_SENSOR        0x10    /* GD32->ESP 传感器上报 6B */
#define APP_WIFI_TYPE_HEARTBEAT     0x11    /* GD32->ESP 心跳 4B(uptime sec LE) */
#define APP_WIFI_TYPE_CONFIG_REPORT 0x12    /* GD32->ESP 配置/告警/版本 9B(小端) */
#define APP_WIFI_TYPE_CTRL_CMD      0x20    /* ESP->GD32 控制指令 2B */
#define APP_WIFI_TYPE_NET_STATUS    0x21    /* ESP->GD32 网络状态 1B(bit0=WiFi bit1=MQTT) */
#define APP_WIFI_TYPE_DIAG_STATUS   0x22    /* ESP->GD32 自诊断 14B(小端), 10s 一次 */
#define APP_WIFI_TYPE_CONFIG_CMD    0x23    /* ESP->GD32 配置指令 3B: item + u16 LE */
#define APP_WIFI_TYPE_CMD_ACK       0x30    /* GD32->ESP 回执 2B */

/* CONFIG_CMD 配置项编码(与云端属性 light_threshold/rule_enable/mode 对应) */
#define APP_WIFI_CFG_THRESHOLD      1       /* 光照阈值 0~4095 */
#define APP_WIFI_CFG_RULE           2       /* 规则使能 0/1 */
#define APP_WIFI_CFG_MODE           3       /* 运行模式 0=AUTO 1=MANUAL */

/* 初始化: 启动 WiFi 通信任务(内部完成 USART2 DMA 接收初始化)
 * baud: 与 ESP 端 GD32_LINK_BAUD 一致, 当前 115200 */
ret_code_t App_WifiInit(uint32_t baud);

/* 统计(供 OLED 显示): frames=有效帧数 crc_err=CRC错误数 tx=已发帧数 */
void App_WifiGetStats(uint32_t *frames, uint32_t *crc_err, uint32_t *tx_frames);

#endif /* __APP_WIFI_H */
