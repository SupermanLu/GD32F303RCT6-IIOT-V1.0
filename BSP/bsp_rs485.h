#ifndef __BSP_RS485_H
#define __BSP_RS485_H

/*************************************************************************/
/* bsp_rs485.h —— RS485 半双工通信驱动 (USART1 + DE 方向控制)             */
/*                                                                       */
/* 硬件: DI(TX)->PA2  RO(RX)->PA3  DE/#RE->PB1 (高=发送, 低=接收)         */
/*       外设/引脚全部来自 board_config.h 的 BSP_RS485_* 宏。             */
/* 说明: 本头文件只依赖 bsp_common.h, 不引入 gd32f30x.h / board_config.h。*/
/* 返回: RET_OK 成功; RET_ERR_PARAM 空指针/波特率为 0; RET_ERR_TIMEOUT     */
/*       发送标志等待超时, 或接收一个字节都没收到。                       */
/*************************************************************************/

#include "bsp_common.h"
#include <stdint.h>

ret_code_t RS485_Init(uint32_t baud);
ret_code_t RS485_SendBuf(const uint8_t *buf, uint16_t len);
ret_code_t RS485_RecvBuf(uint8_t *buf, uint16_t maxlen, uint16_t *recv_len, uint32_t timeout_ms);
ret_code_t RS485_SendString(const char *str);

#endif /* __BSP_RS485_H */
