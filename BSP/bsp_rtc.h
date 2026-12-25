#ifndef __BSP_RTC_H
#define __BSP_RTC_H

/*************************************************************************/
/* bsp_rtc.h —— 片上 RTC (LXTAL 32.768kHz, VBAT 电池保持)                  */
/*                                                                       */
/* 用途: 给采集数据/事件提供绝对时间戳(Unix 秒), 工业数据记录必需。         */
/*   1. RTC 计 1Hz 32 位秒计数器, 掉电由 VBAT 纽扣电池维持                 */
/*   2. 首次初始化标记写 BKP_DATA_4(与看门狗故障记录 DATA_0~3 分开)        */
/*   3. LXTAL 起振失败时返回 RET_ERR_HARDWARE, 系统其余功能不受影响        */
/*      (此时 RTC_GetUnix 返回 0, 上层按"时间不可用"处理)                  */
/* 本文件只依赖 bsp_common.h。                                            */
/*************************************************************************/

#include "bsp_common.h"

/* 初始化 RTC: LXTAL -> RTC 时钟源 -> 1Hz 预分频; 首次上电从 0 开始计时 */
ret_code_t RTC_Init(void);

/* 读 Unix 秒; 0 表示 RTC 不可用或尚未校准 */
uint32_t RTC_GetUnix(void);

/* 设置 Unix 秒(用于 FinSH date 命令/主站校时) */
ret_code_t RTC_SetUnix(uint32_t sec);

#endif /* __BSP_RTC_H */
