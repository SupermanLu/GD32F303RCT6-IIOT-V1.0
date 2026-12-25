#ifndef __BSP_UART2_H
#define __BSP_UART2_H

/*************************************************************************/
/* bsp_uart2.h —— WiFi 协处理器串口 (USART2) DMA 接收框架                  */
/*                                                                       */
/* 硬件: USART2 部分重映射到 PC10=TX / PC11=RX (接 ESP-01S 模块座 U13),    */
/*       引脚/通道宏见 board_config.h 的 BSP_WIFI_* 定义。                  */
/* 机制: 与 bsp_uart_dma.c(USART1/RS485) 同一套框架 ——                     */
/*       DMA 自动搬运 -> IDLE 空闲中断 -> 静态环形缓冲 -> 上层取字节流。    */
/*       两者使用独立的 DMA 通道/中断/环形缓冲, 完全隔离。                 */
/*                                                                       */
/* 分层约束: 本层不创建线程/信号量, 也不调用 APP 层;                       */
/*           帧协议解析在 APP/app_wifi.c, 本层只提供原始字节流收发。        */
/*************************************************************************/

#include "bsp_common.h"

/* 初始化: GPIO(PC10/PC11 重映射) + USART2 8N1 + IDLE 中断 + DMA 接收 */
ret_code_t UART2Dma_Init(uint32_t baud);

/* 发送 len 字节(阻塞轮询, 带超时; 115200 下 70B 帧约 6ms, 任务内调用可接受)
 * 返回 RET_OK = 发送完成; RET_ERR_TIMEOUT = 硬件标志等待超时 */
ret_code_t UART2_Write(const uint8_t *data, uint16_t len);

/* 取一包原始字节(非阻塞, 单消费者)
 * 返回 RET_OK = 已取到(可能 0 字节), RET_ERR_TIMEOUT = 环形缓冲为空 */
ret_code_t UART2_ReadPacket(uint8_t *buf, uint16_t maxlen, uint16_t *len);

/* 诊断计数 */
uint32_t UART2_GetOverflowCnt(void);
uint32_t UART2_GetIdleCnt(void);

/* 打印 USART2 / DMA 寄存器快照(区分"DMA 没搬"与"IDLE 没触发") */
void UART2Dma_DumpRegs(void);

/* 内部环回自检(单线半双工, 无需外部接线)
 *   用宏通道发 8 字节校验; 失败时自动换 DMA_CH3 对照一次,
 *   若对照通道成功会打印"应把 BSP_WIFI_DMA_CHANNEL 改成 DMA_CH3"。
 * 返回 RET_OK = 全链路正常 */
ret_code_t UART2Dma_SelfTest(uint16_t *out_len);

#endif /* __BSP_UART2_H */
