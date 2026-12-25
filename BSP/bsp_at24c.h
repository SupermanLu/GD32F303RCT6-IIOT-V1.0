#ifndef __BSP_AT24C_H
#define __BSP_AT24C_H

/*************************************************************************/
/* bsp_at24c.h —— AT24Cxx I2C EEPROM 驱动 (软件模拟 I2C)                 */
/*                                                                       */
/* 硬件: SCL->PB8  SDA->PB9 (A0/A1/A2=GND, WP=GND 允许写)                */
/*       引脚/器件地址/地址字节数/页大小全部来自 board_config.h 的        */
/*       BSP_AT24C_* 宏, 业务层无需关心具体引脚。                        */
/* 说明: 本头文件只依赖 bsp_common.h, 不引入 gd32f30x.h / board_config.h, */
/*       符合分层铁律, APP 层可安全包含。                                */
/* 返回: RET_OK 成功; RET_ERR_PARAM 空指针; RET_ERR_HARDWARE 器件无应答;  */
/*       RET_ERR_TIMEOUT 内部写周期 ACK 轮询超时。                        */
/*************************************************************************/

#include "bsp_common.h"
#include <stdint.h>

ret_code_t AT24C_Init(void);
ret_code_t AT24C_ReadByte(uint16_t addr, uint8_t *data);
ret_code_t AT24C_WriteByte(uint16_t addr, uint8_t data);
ret_code_t AT24C_Read(uint16_t addr, uint8_t *buf, uint16_t len);
ret_code_t AT24C_Write(uint16_t addr, const uint8_t *buf, uint16_t len);

#endif /* __BSP_AT24C_H */
