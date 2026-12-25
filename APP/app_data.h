#ifndef __APP_DATA_H
#define __APP_DATA_H

/*************************************************************************/
/* app_data.h —— 全局数据中心 (Data Hub)                                  */
/*                                                                       */
/* 定位: 工业物联网网关的"数据中枢", 用于隔离各通信协议与业务逻辑。       */
/*       - 底层采集(RS485/CAN/传感器) 解析后写入本结构体                  */
/*       - 上层业务(OLED显示/数码管/云端上报) 统一从本结构体读取           */
/*       任何模块都不应直接跨层读写别人的私有变量。                        */
/*                                                                       */
/* 分层约束: 本头文件只含 bsp_common.h, 不含 gd32f30x.h, APP 层直接包含。   */
/* 并发保护: 多任务读写请使用 App_DataLock()/App_DataUnlock() 成对保护,    */
/*           或调用 App_DataGetSnapshot() 取一致性快照。                   */
/*************************************************************************/

#include "bsp_common.h"

/*--------------------- 运行模式(工业手/自动) ---------------------*/
/* AUTO  : 边缘联动规则参与控制(如光照->继电器)                          */
/* MANUAL: 规则停用, 继电器由本地按键/云端手动控制                        */
#define APP_MODE_AUTO           0
#define APP_MODE_MANUAL         1

/*--------------------- 告警码(OLED/数码管/Modbus 0x002F 共用) ---------------------*/
#define APP_ALARM_NONE          0       /* 正常 */
#define APP_ALARM_SENSOR        1       /* 传感器故障(温度超量程/断线 -55℃) */
#define APP_ALARM_NET           2       /* 网络离线(WiFi/MQTT 超过 30s 未连) */
#define APP_ALARM_OTA           3       /* OTA 失败(可重新升级) */

/*--------------------- 设备状态(采集量) ---------------------*/
typedef struct {
    int16_t  temperature;       /* 温度, 单位 0.1℃ (DS18B20), 如 253 = 25.3℃ */
    uint16_t light;             /* 光照 AD 值 0~4095 (光敏 PB0/ADC0_CH8) */
    uint8_t  key_state;         /* 按键位图: bit0=KEY1 bit1=KEY2 bit2=KEY3, 1=按下 */
    uint8_t  touch_state;       /* 触摸键 TTP223 电平: 0/1 */
    uint32_t status_tick;       /* 本组数据最后更新时刻(rt_tick_get) */
} app_dev_status_t;

/*--------------------- 控制指令(下发) ---------------------*/
typedef struct {
    uint8_t  motor_a_dir;       /* 直流电机A 方向: 0=停止 1=正转 2=反转 */
    uint8_t  motor_a_speed;     /* 直流电机A 速度: 0~100 (%) */
    uint8_t  motor_b_dir;       /* 直流电机B 方向: 0=停止 1=正转 2=反转 */
    uint8_t  motor_b_speed;     /* 直流电机B 速度: 0~100 (%) */
    uint8_t  relay_state;       /* 继电器: 0=断开 1=吸合 */
    uint8_t  beep_state;        /* 蜂鸣器: 0=静音 1=响 */
    uint8_t  mode;              /* 运行模式: APP_MODE_AUTO / APP_MODE_MANUAL */
    uint32_t ctrl_tick;         /* 指令最后更新时刻(rt_tick_get) */
} app_ctrl_cmd_t;

/*--------------------- 系统信息(网络/运行) ---------------------*/
typedef struct {
    int8_t   wifi_rssi;         /* WiFi 信号强度 dBm(-30强 ~ -90弱), 0=无效 */
    uint8_t  net_connected;     /* 网络状态位图: bit0=WiFi已连 bit1=MQTT已连 (app_wifi 写入) */
    uint8_t  alarm_code;        /* 当前告警码: APP_ALARM_xxx (app_hmi 统一评估) */
    char     ip[16];            /* 本机 IP, 如 "192.168.1.100" */
    char     mac[18];           /* MAC 地址, 如 "AA:BB:CC:DD:EE:FF" */
    uint32_t uptime_sec;        /* 系统运行秒数 */
} app_sys_info_t;



/* *   0x22 DIAG_STATUS    ESP→GD32  ESP 自诊断统计, 10s 一次                    (14B)
 *   0x30 CMD_ACK        GD32→ESP  [0]=被回执的帧类型 [1]=结果(0=成功)         (2B)
 *
 * 0x22 DIAG_STATUS 载荷布局(小端):
 *   [0]    复位原因码: 0=正常/软件重启 1=看门狗 2=异常 3=其他
 *   [1]    启动次数(饱和到255)
 *   [2]    状态位: bit0=WiFi bit1=MQTT
 *   [3]    当前离线缓存包数
 *   [4-5]  缓存丢弃包数 u16
 *   [6-7]  ESP 侧串口 CRC 错误数 u16
 *   [8-9]  ESP 侧收到合法帧数 u16
 *   [10-11] ESP 侧发送帧数 u16
 *   [12-13] MQTT 成功重连次数 u16
*/


/*--------------------- 协处理器自诊断(ESP 0x22 帧) ---------------------*/
/* 与 ESP 工程 include/frame_protocol.h 的 0x22 DIAG_STATUS 载荷一一对应 */
typedef struct {
    uint8_t  reset_reason;      /* ESP 复位原因: 0=正常/软重启 1=看门狗 2=异常 3=其他 */
    uint8_t  boot_count;        /* ESP 启动次数(RTC 用户内存保存, 饱和 255) */
    uint8_t  offline_cached;    /* 当前离线缓存包数 */
    uint16_t drop_count;        /* 离线缓存丢弃包数 */
    uint16_t crc_err;           /* ESP 侧串口 CRC 错误数 */
    uint16_t rx_frames;         /* ESP 侧收到合法帧数 */
    uint16_t tx_frames;         /* ESP 侧发送帧数 */
    uint16_t mqtt_reconn;       /* MQTT 成功重连次数 */
    uint32_t diag_tick;         /* 最后一帧诊断帧到达时刻(rt_tick_get), 0=尚未收到 */
} app_diag_info_t;

/*--------------------- 数据中心总结构 ---------------------*/
typedef struct {
    app_dev_status_t status;    /* 设备状态 */
    app_ctrl_cmd_t   ctrl;      /* 控制指令 */
    app_sys_info_t   info;      /* 系统信息 */
    app_diag_info_t  diag;      /* 协处理器自诊断(ESP 上报) */
    uint32_t         version;   /* 数据版本号: 每次写入自增, 上层据此判断变化 */
} app_sys_data_t;

/* 全局数据中心实例(唯一), 定义在 app_data.c */
extern app_sys_data_t g_sys_data;

/* 初始化数据中心(创建互斥锁并清零), 需在 APP 任务创建前调用 */
ret_code_t App_DataInit(void);

/* 加锁/解锁: 跨任务读写一致性数据时成对使用, 加锁带超时(不无限等待) */
ret_code_t App_DataLock(void);
void       App_DataUnlock(void);

/* 取一致性快照(内部自动加锁拷贝), 只读场景推荐用这个 */
ret_code_t App_DataGetSnapshot(app_sys_data_t *out);

/* 数据变更后调用: 版本号自增, 供显示/上报模块判断"是否有变化" */
void       App_DataMarkChanged(void);

#endif /* __APP_DATA_H */
