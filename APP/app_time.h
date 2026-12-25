#ifndef __APP_TIME_H
#define __APP_TIME_H

/*************************************************************************/
/* app_time.h —— 系统时间服务 (RTC Unix 时间戳)                            */
/*                                                                       */
/* 【网关数据流中的位置】                                                  */
/*   采集/事件打绝对时间戳的公共入口: 传感器快照、Modbus 时间寄存器、       */
/*   FinSH date 命令都从这里取时。RTC 不可用时返回 0(上层按无时间处理)。    */
/*                                                                       */
/* FinSH: date                          显示本地时间(UTC) + unix 秒       */
/*        date <unix>                   用 Unix 秒校时                    */
/*        date YYYY-MM-DD HH:MM:SS      用日期时间校时(UTC)              */
/*************************************************************************/

#include "bsp_common.h"

/* 初始化 RTC 时间服务(失败时降级, 系统其余功能正常) */
ret_code_t App_TimeInit(void);

/* 当前 Unix 秒; 0 = RTC 不可用 */
uint32_t App_TimeUnix(void);

/* 设置 Unix 秒 */
ret_code_t App_TimeSetUnix(uint32_t sec);

#endif /* __APP_TIME_H */
