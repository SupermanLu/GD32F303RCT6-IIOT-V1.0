#ifndef __BSP_SPI_FLASH_H
#define __BSP_SPI_FLASH_H

/*************************************************************************/
/* bsp_spi_flash.h —— SPI NOR Flash 驱动 (SPI0 + W25Qxx 兼容命令集)      */
/*                                                                       */
/* 硬件: SPI0, SCK=PA5  MISO=PA6  MOSI=PA7, /CS 由普通 IO 手动控制        */
/*       ★板上 /CS 未接 MCU: 需在 board_config.h 中填入 BSP_SPI_FLASH_CS_* */
/*       宏后驱动才参与编译(未定义时 bsp_spi_flash.c 不产生任何代码)。    */
/* 说明: 本头文件只依赖 bsp_common.h, 不引入 gd32f30x.h / board_config.h。*/
/* 返回: RET_OK 成功; RET_ERR_PARAM 参数非法; RET_ERR_TIMEOUT 标志/擦忙   */
/*       等待超时; RET_ERR_HARDWARE 读 ID 无应答。                        */
/*************************************************************************/

#include "bsp_common.h"
#include <stdint.h>

ret_code_t SPI_Flash_Init(void);
ret_code_t SPI_Flash_ReadID(uint32_t *id);
ret_code_t SPI_Flash_Read(uint32_t addr, uint8_t *buf, uint32_t len);
ret_code_t SPI_Flash_EraseSector(uint32_t addr);
ret_code_t SPI_Flash_WritePage(uint32_t addr, const uint8_t *buf, uint16_t len);
ret_code_t SPI_Flash_Write(uint32_t addr, const uint8_t *buf, uint32_t len);

#endif /* __BSP_SPI_FLASH_H */
