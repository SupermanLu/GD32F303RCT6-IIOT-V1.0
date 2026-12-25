#ifndef __BSP_UART_H
#define __BSP_UART_H

/*************************************************************************/
/* bsp_uart.h —— 调试串口 BSP 驱动 (USART0, 接 CH340X USB 转串口)          */
/*   引脚: PB6=TX / PB7=RX (重映射组, 见 board_config.h)                  */
/*   用途: 日志输出(rt_kprintf) 与 finsh/msh 控制台输入                    */
/*   注意: PA9/PA10 是三相电机 PWM, 绝不能配成串口                          */
/*************************************************************************/

#include "bsp_common.h"

ret_code_t BSP_UartInit(uint32_t baud);     /* 初始化串口, 0=RET_OK */

/* 从接收环形缓冲取 1 字节(中断写入), 无数据返回 -1; 供 finsh 轮询调用 */
char BSP_UartRxGet(void);

#endif /* __BSP_UART_H */
