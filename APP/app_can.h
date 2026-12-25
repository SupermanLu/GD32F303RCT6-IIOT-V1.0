#ifndef __APP_CAN_H
#define __APP_CAN_H

/*************************************************************************/
/* app_can.h —— CAN 业务任务                                             */
/*                                                                       */
/* 功能: 1) 启动时做一次内部回环自检(不依赖总线对端)                      */
/*       2) 每 1s 发送心跳帧(ID=0x100, 携带数据中心快照)                  */
/*       3) 20ms 轮询接收 FIFO0, 收到任意帧打印 ID/长度/数据              */
/* 分层: 本头文件只依赖 bsp_common.h; 波特率由 User 层传入。              */
/*************************************************************************/

#include "bsp_common.h"

/* 创建 CAN 业务任务(波特率取自 board_config.h 的 BSP_CAN_BAUD, 由 User 层传参) */
ret_code_t App_CanInit(uint32_t baud);

#endif /* __APP_CAN_H */
