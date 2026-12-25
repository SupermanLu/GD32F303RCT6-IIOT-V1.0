#ifndef __APP_HEALTH_H
#define __APP_HEALTH_H

/*************************************************************************/
/* app_health.h —— 系统健康监控: 任务心跳 + 看门狗 + 复位/故障记录          */
/*                                                                       */
/* 【定位】工业可靠性核心模块:                                             */
/*   1. 各任务在自己的主循环里调用 Health_Heartbeat(bit) 报告"我还活着";    */
/*   2. 监控线程(优先级最低)每 500ms 检查必需心跳位是否齐全:                */
/*        齐全 -> 喂狗; 缺失 -> 停止喂狗 -> FWDGT 4s 后复位(会自动恢复)     */
/*   3. 上电读取上一次复位原因(WDT_RST_xxx)与备份域故障码(WDT_FAULT_xxx),  */
/*      并把启动次数持久化到 EEPROM, 形成可追溯的"黑匣子"                   */
/*                                                                       */
/* 使用顺序: 所有业务任务创建完成后调用 App_HealthInit() (内部启动看门狗)   */
/*************************************************************************/

#include "bsp_common.h"

/* 任务心跳位(与各任务一一对应) */
#define HEALTH_BIT_SENSOR       (1UL << 0)
#define HEALTH_BIT_MODBUS       (1UL << 1)
#define HEALTH_BIT_WIFI         (1UL << 2)
#define HEALTH_BIT_CTRL         (1UL << 3)
#define HEALTH_BIT_RULE         (1UL << 4)
#define HEALTH_BIT_DISPLAY      (1UL << 5)
#define HEALTH_BIT_CAN          (1UL << 6)      /* 可选: 不计入喂狗必要条件 */

/* 初始化: 读复位原因/故障记录/启动次数 -> 安装异常钩子 -> 启动监控线程 -> 开看门狗 */
ret_code_t App_HealthInit(void);

/* 任务心跳(各任务主循环内周期调用) */
void Health_Heartbeat(uint32_t bit);

/* 供 Modbus 状态区/OLED 诊断使用的历史信息 */
uint16_t Health_GetBootCount(void);         /* 累计启动次数(EEPROM) */
uint8_t  Health_GetLastReset(void);         /* 上次复位原因: WDT_RST_xxx */
uint8_t  Health_GetLastFault(void);         /* 上次故障码: WDT_FAULT_xxx */
uint32_t Health_GetLastFaultPc(void);       /* 上次故障 PC */

#endif /* __APP_HEALTH_H */
