#ifndef __BSP_BEEP_H
#define __BSP_BEEP_H

/*************************************************************************/
/* bsp_beep.h —— 蜂鸣器驱动 (BSP 层对外接口)                              */
/*                                                                       */
/* 硬件: PC8 -> PNP 高侧开关, 低电平触发 (BSP_BEEP_ACTIVE_LEVEL = 0)      */
/* 约束: 头文件只依赖 bsp_common.h, 不引入 gd32f30x.h / board_config.h,   */
/*       以免 APP 层包含本文件时间接接触底层库(符合分层铁律)。            */
/* 错误码: 全部 API 返回 ret_code_t, 禁止返回裸 0/1。                     */
/*************************************************************************/

#include "bsp_common.h"

ret_code_t BEEP_Init(void);         /* 初始化 PC8 为推挽输出, 上电默认静音 */
ret_code_t BEEP_On(void);           /* 按 BSP_BEEP_ACTIVE_LEVEL 极性发声 */
ret_code_t BEEP_Off(void);          /* 按极性静音 */
ret_code_t BEEP_Toggle(void);       /* 读输出寄存器取反, 无状态变量 */

#endif /* __BSP_BEEP_H */
