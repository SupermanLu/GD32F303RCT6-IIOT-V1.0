#ifndef __BSP_CAN_H
#define __BSP_CAN_H

/*************************************************************************/
/* bsp_can.h —— CAN0 驱动 (PA11=RX / PA12=TX, CAN0 默认引脚, 无需重映射)  */
/*                                                                       */
/* 外设/引脚全部来自 board_config.h 的 BSP_CAN_* 宏。                     */
/* 帧格式: 标准数据帧(11 位 ID, 0~8 字节), 扩展帧暂不支持。               */
/* 说明: 本头文件只依赖 bsp_common.h, 不引入 gd32f30x.h / board_config.h。*/
/* 返回: RET_OK 成功; RET_ERR_PARAM 参数非法/波特率无法整除;              */
/*       RET_ERR_BUSY 三个发送邮箱全满; RET_ERR_TIMEOUT 发送完成或接收超时;*/
/*       RET_ERR_HARDWARE 位时序初始化失败。                              */
/*************************************************************************/

#include "bsp_common.h"
#include <stdint.h>

ret_code_t CAN_Init(uint32_t baud);
ret_code_t CAN_Send(uint32_t id, const uint8_t *data, uint8_t len);
ret_code_t CAN_Recv(uint32_t *id, uint8_t *data, uint8_t *len, uint32_t timeout_ms);

/* 内部回环自检: 临时切到 Loopback 模式自发自收一帧, 校验后恢复常态。
 * 仅验证 CAN 控制器(位时序/邮箱/过滤器/FIFO), 不验证收发器与总线;
 * 无需总线上存在第二个节点。须先调用 CAN_Init() 设定波特率。 */
ret_code_t CAN_LoopbackTest(void);

/* 收发器通路自检: 手动拉 PA12 显性/隐性, 检查 PA11 是否跟随。
 * 仅验证模拟链路(MCU TX->收发器->总线->R->MCU RX), 执行时总线上不应有其他节点。
 * 须先调用 CAN_Init(); 内部结束后自动恢复正常模式。 */
ret_code_t CAN_TransceiverTest(void);

/* 强制显性/隐性各保持 8s 的测量模式(硬件排查专用, 配合万用表定位断点):
 * 显性段: D(pin1)=0V / CANH 升 / CANL 降 / R(pin4)=0V / PA11=0
 * 隐性段: D(pin1)=3.3V / CANH=CANL 空闲 / R(pin4)=3.3V / PA11=1
 * 须先调用 CAN_Init(); 结束后自动恢复正常模式。 */
void CAN_TransceiverMeasureHold(void);

/* 寄存器快照诊断(CTL/STAT/TSTAT/ERR/BT), 用于"寄存器正确但收不到"类排障 */
void CAN_DumpRegs(void);

#endif /* __BSP_CAN_H */
