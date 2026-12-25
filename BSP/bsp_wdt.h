#ifndef __BSP_WDT_H
#define __BSP_WDT_H

/*************************************************************************/
/* bsp_wdt.h —— 独立看门狗(FWDGT) + 复位原因 + 备份域故障记录              */
/*                                                                       */
/* 工业可靠性三件套的底层支撑:                                            */
/*   1. FWDGT: LSI 40kHz / 64 分频, 超时 = reload * 1.6ms; 由健康监控线程   */
/*      在"所有任务心跳正常"时喂狗, 任一任务僵死 -> 不再喂狗 -> 复位        */
/*   2. 复位原因: 上电后读 RCU 复位标志 -> 区分 看门狗/外部引脚/软件/上电   */
/*   3. 故障记录: HardFault/MemManage 等异常在 BKP 备份域(RCU_BKP, VBAT     */
/*      电池保持)写故障码 + PC, 看门狗复位后上电可读回, 实现"黑匣子"        */
/*                                                                       */
/* 本文件只依赖 bsp_common.h, 不含线程/信号量。                            */
/*************************************************************************/

#include "bsp_common.h"

/* 复位原因码(app_health / Modbus 状态区共用) */
#define WDT_RST_POWER_ON        0       /* 上电/掉电复位 */
#define WDT_RST_WATCHDOG        1       /* 独立看门狗超时 */
#define WDT_RST_PIN             2       /* 外部复位引脚 */
#define WDT_RST_SOFTWARE        3       /* 软件复位 */
#define WDT_RST_OTHER           4       /* 其他(未知/低压) */

/* 故障码(BKP 备份域记录) */
#define WDT_FAULT_NONE          0
#define WDT_FAULT_HARDFAULT     1
#define WDT_FAULT_MEMMANAGE     2
#define WDT_FAULT_BUSFAULT      3
#define WDT_FAULT_USAGEFAULT    4

/* 启动独立看门狗(内部自动等 IRC40K 稳定), timeout_ms 建议 2000~8000 */
void WDT_Init(uint32_t timeout_ms);

/* 喂狗(仅在任务心跳全部正常时调用) */
void WDT_Feed(void);

/* 软件复位(OTA 升级收尾): 触发 NVIC_SystemReset, 复位原因=软件复位 */
void BSP_ResetMcu(void);

/* 读并清除复位原因标志, 返回 WDT_RST_xxx */
uint8_t WDT_GetResetCause(void);

/* 备份域故障记录: 异常处理里写, 下次上电读回后调用 Clear */
void    WDT_FaultRecordWrite(uint8_t code, uint32_t pc);
uint8_t WDT_FaultRecordRead(uint32_t *pc);      /* 无记录返回 WDT_FAULT_NONE */
void    WDT_FaultRecordClear(void);

#endif /* __BSP_WDT_H */
