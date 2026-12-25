#ifndef __BSP_LIGHT_H
#define __BSP_LIGHT_H

/*************************************************************************/
/* bsp_light.h —— 光敏电阻采集驱动 (BSP 板级支持层)                       */
/*                                                                       */
/* 硬件: GL5506 光敏电阻 + TLC2272 放大, 输出 -> PB0 (ADC0 通道8)         */
/*       引脚/通道定义见 board_config.h 的 BSP_LIGHT_* 宏                 */
/*                                                                       */
/* API :                                                                 */
/*   Light_Init()                 GPIO 模拟输入 + ADC0 初始化并校准       */
/*   Light_Read(value)            单次采样, 输出 0~4095                   */
/*   Light_ReadAvg(value, times)  多次采样取平均(times 必须 >= 1)         */
/*                                                                       */
/* 用法:                                                                 */
/*   #include "bsp_light.h"                                              */
/*   Light_Init();                                                       */
/*   uint16_t v;                                                         */
/*   Light_ReadAvg(&v, 8);                                               */
/*                                                                       */
/* 说明: 软件触发 + 轮询 EOC, 轮询带超时计数, 不会死等硬件。              */
/*       本头文件只依赖 bsp_common.h, 不含 gd32f30x.h / board_config.h。  */
/*************************************************************************/

#include "bsp_common.h"
#include <stddef.h>

ret_code_t Light_Init(void);                            /* ADC + GPIO 初始化 */
ret_code_t Light_Read(uint16_t *value);                 /* 单次采样 0~4095 */
ret_code_t Light_ReadAvg(uint16_t *value, uint8_t times); /* 多次平均, times>=1 */

#endif /* __BSP_LIGHT_H */
