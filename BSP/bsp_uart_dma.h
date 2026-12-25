#ifndef __BSP_UART_DMA_H
#define __BSP_UART_DMA_H

/*************************************************************************/
/* bsp_uart_dma.h —— 串口 DMA 接收框架 (DMA + IDLE 空闲中断 + 环形缓冲)     */
/*                                                                       */
/* 硬件: 默认 USART1 (RS485 采集口, PA2=TX / PA3=RX), 通道/引脚见          */
/*       board_config.h 的 BSP_UART_DMA_* 宏, 换串口只改宏即可。           */
/* 机制: DMA 把接收字节直接搬入内部缓冲, 每帧结束(IDLE 空闲)时把数据       */
/*       压入静态环形缓冲区; 上层用 UART_ReadPacket() 取原始字节流。       */
/*                                                                       */
/* 分层约束: 本层不创建线程/信号量/消息队列, 也不调用 APP 层。             */
/*           上层自行轮询(建议 10ms)或用自己的信号量配合。                 */
/*************************************************************************/

#include "bsp_common.h"

/* 初始化: 串口 8N1 + IDLE 中断 + DMA 接收。返回 RET_OK 表示成功 */
ret_code_t UARTDma_Init(uint32_t baud);

/* 取一包原始字节(非阻塞)
 *   buf/maxlen: 输出缓冲与容量
 *   len       : 输出实际取到的字节数(可为 0)
 * 返回 RET_OK = 已取到(可能 0 字节), RET_ERR_PARAM = 参数非法,
 *      RET_ERR_TIMEOUT = 环形缓冲为空(无新数据) */
ret_code_t UART_ReadPacket(uint8_t *buf, uint16_t maxlen, uint16_t *len);

/* 取自初始化以来因环形缓冲满而丢弃的字节数(诊断用) */
uint32_t UART_GetOverflowCnt(void);

/* 打印 USART / DMA 寄存器快照(诊断用)
 * 用途: 区分"接收引脚没进数据(DMA 计数不减)"与"DMA 已搬数据但 IDLE 中断没触发" */
void UARTDma_DumpRegs(void);

/* 内部环回自检(诊断用, 无需外部接线)
 *   置单线半双工使 TX 片内直连 RX, 发 8 字节校验收发是否一致。
 *   out_len: 输出实际收到的字节数(可为 NULL)
 *   返回 RET_OK = 全链路正常; 其余 = 软件/引脚配置问题 */
ret_code_t UARTDma_SelfTest(uint16_t *out_len);

#endif /* __BSP_UART_DMA_H */
