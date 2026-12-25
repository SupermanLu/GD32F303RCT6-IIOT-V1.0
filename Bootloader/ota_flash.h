#ifndef __OTA_FLASH_H
#define __OTA_FLASH_H

#include <stdint.h>
#include "ota_layout.h"

/*************************************************************************/
/* ota_flash.h —— OTA 底层能力: CRC32 / 内部 Flash 擦写 / 元数据 / 镜像校验 */
/*                                                                       */
/*  实现见 ota_flash.c, 只依赖 GD32 标准库(gd32f30x_fmc), 不依赖 RT-Thread。*/
/*  Bootloader 与 APP(APP/app_ota.c) 共用, 保证两端算法/布局完全一致。      */
/*                                                                       */
/*  注意: 元数据读写非线程安全, 调用方需保证同一时刻只有一处调用             */
/*        (Bootloader 单线程 / APP 的 OTA 任务内串行)。                    */
/*************************************************************************/

/* CRC32: 标准反射算法(多项式 0xEDB88320, 初值 0xFFFFFFFF, 结果取反),
 * 与 PC 端 zlib.crc32 一致, 便于上位机预计算与核对 */
uint32_t OTA_Crc32Start(void);
uint32_t OTA_Crc32Update(uint32_t crc, const uint8_t *buf, uint32_t len);
uint32_t OTA_Crc32Finish(uint32_t crc);
uint32_t OTA_Crc32(const uint8_t *buf, uint32_t len);
uint32_t OTA_Crc32Flash(uint32_t addr, uint32_t len);

/* 擦除/写入内部 Flash: addr 需 4 字节对齐, size 自动按页向上取整 */
int OTA_FlashErase(uint32_t addr, uint32_t size);
int OTA_FlashWrite(uint32_t addr, const uint8_t *buf, uint32_t len);

/* 元数据: 读最新有效记录 / 写另一页(seq 自动 +1) */
int OTA_MetaRead(ota_meta_t *meta);
int OTA_MetaWrite(ota_meta_t *meta);

/* 镜像检查: 向量表合法性(SP/PC)与整镜像 CRC32 校验 */
int OTA_ImageSane(uint32_t addr);
int OTA_ImageVerify(uint32_t addr, uint32_t size, uint32_t crc32);

#endif /* __OTA_FLASH_H */
