#ifndef __BSP_TOUCH_H
#define __BSP_TOUCH_H

/*************************************************************************/
/* bsp_touch.h —— 触摸按键 TTP223 驱动 (BSP 层对外接口)                   */
/*                                                                       */
/* 硬件: PC7 <- TTP223 OUT, 上拉输入; 模块配置为电平翻转(类自锁)模式      */
/* 行为: 上电默认高电平, 每次触摸翻转一次; 判断"触摸了一次"= 电平发生变化 */
/* 约束: 头文件只依赖 bsp_common.h, 不引入 gd32f30x.h / board_config.h。  */
/*************************************************************************/

#include "bsp_common.h"

ret_code_t TOUCH_Init(uint8_t *level);  /* 初始化并输出上电初始电平(1=高 0=低) */
ret_code_t TOUCH_Read(uint8_t *level);  /* 输出当前电平(1=高 0=低) */

#endif /* __BSP_TOUCH_H */
