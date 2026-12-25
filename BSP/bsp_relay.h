#ifndef __BSP_RELAY_H
#define __BSP_RELAY_H

/*************************************************************************/
/* bsp_relay.h —— 继电器驱动 (BSP 层对外接口)                             */
/*                                                                       */
/* 硬件: PA15(★JTDI 复用脚) -> 光耦 LTV-817 隔离 -> 三极管 -> 继电器线圈  */
/* 注意: RELAY_Init 内部会关闭 JTAG、保留 SWD, 同时释放 PA15/PB3/PB4。    */
/* 约束: 头文件只依赖 bsp_common.h, 不引入 gd32f30x.h / board_config.h。  */
/*************************************************************************/

#include "bsp_common.h"

ret_code_t RELAY_Init(void);        /* 关 JTAG 留 SWD + 初始化 PA15, 上电断开 */
ret_code_t RELAY_On(void);          /* 光耦导通, 继电器吸合 */
ret_code_t RELAY_Off(void);         /* 光耦截止, 继电器断开 */
void RELAY_DumpRegs(void);          /* 诊断: 打印 PA15 配置位/输出寄存器快照 */

#endif /* __BSP_RELAY_H */
