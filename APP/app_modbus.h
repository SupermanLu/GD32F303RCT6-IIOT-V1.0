#ifndef __APP_MODBUS_H
#define __APP_MODBUS_H

/*************************************************************************/
/* app_modbus.h —— Modbus RTU 从机 (判帧 + CRC + 功能码分发)                */
/*                                                                       */
/* 判帧方案: rt_tick_get() 时间戳静默判定 (3.5 字符间隔), 不占硬件定时器。  */
/*   轮询周期 5ms, 帧间隔阈值 3ms —— 主机帧间隔需 > 8ms (Modbus 工具典型    */
/*   帧间隔 20ms+, 满足)。约束来自轮询粒度, 协议层天然过滤 (CRC 兜底)。     */
/*                                                                       */
/* 数据流位置: UART_ReadPacket() 的协议层消费者。判帧成功后写入             */
/*   g_sys_data (下一步实现功能码分发), 响应经 RS485_SendBuf 发出。         */
/*************************************************************************/

#include "bsp_common.h"

/* 创建 Modbus RTU 从机任务
 *   baud: 波特率, 由 User 层传 board_config.h 的宏 (APP 层禁直接依赖) */
ret_code_t App_ModbusInit(uint32_t baud);

/* 读取接收统计 (OLED 显示/诊断用), 任一输出指针可为 RT_NULL */
void App_ModbusGetStats(uint32_t *frames, uint32_t *bytes, uint32_t *overflow);

#endif /* __APP_MODBUS_H */
