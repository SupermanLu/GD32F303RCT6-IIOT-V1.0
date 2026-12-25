#ifndef __BSP_LED_H
#define __BSP_LED_H

/*************************************************************************/
/* bsp_led.h —— LED 驱动 (BSP 板级支持层)                                 */
/*                                                                       */
/* 硬件: LED1=PB11  LED2=PB10  LED3=PB2, 全部低电平点亮(输出0=亮)         */
/*       引脚定义见 board_config.h 的 BSP_LEDx_* 宏                       */
/*                                                                       */
/* API :                                                                 */
/*   LED_Init()         初始化全部 LED(逐个使能时钟 + 逐个 gpio_init)     */
/*   LED_On(id)         点亮指定 LED                                     */
/*   LED_Off(id)        熄灭指定 LED                                     */
/*   LED_Toggle(id)     翻转指定 LED                                     */
/*   全部返回 ret_code_t, 非法 id 返回 RET_ERR_PARAM                     */
/*                                                                       */
/* 用法:                                                                 */
/*   #include "bsp_led.h"                                                */
/*   LED_Init();                                                         */
/*   LED_On(LED_ID_1);                                                   */
/*                                                                       */
/* 注意: 本头文件只依赖 bsp_common.h, 不含 gd32f30x.h / board_config.h,   */
/*       保证 APP 层包含本文件时不会间接引入底层库。                      */
/*************************************************************************/

#include "bsp_common.h"

/* LED 编号(须与 board_config.h 的 BSP_LED_NUM 保持一致) */
typedef enum {
    LED_ID_1 = 0,       /* LED1 = PB11 */
    LED_ID_2,           /* LED2 = PB10 */
    LED_ID_3,           /* LED3 = PB2  */
    LED_ID_MAX          /* LED 个数, 同时作为非法 id 上界 */
} led_id_t;

ret_code_t LED_Init(void);              /* 初始化全部 LED, 上电默认熄灭 */
ret_code_t LED_On(led_id_t id);         /* 点亮指定 LED */
ret_code_t LED_Off(led_id_t id);        /* 熄灭指定 LED */
ret_code_t LED_Toggle(led_id_t id);     /* 翻转指定 LED 的当前状态 */

#endif /* __BSP_LED_H */
