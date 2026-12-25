#ifndef __OTA_LAYOUT_H
#define __OTA_LAYOUT_H

#include <stdint.h>

/*************************************************************************/
/* ota_layout.h —— OTA 双分区 Flash 布局与升级元数据 (Bootloader/APP 共用)  */
/*                                                                       */
/*  GD32F303RCT6: 256KB Flash, 2KB/页                                    */
/*                                                                       */
/*  0x08000000 + 32KB  Bootloader   (永不参与升级)                        */
/*  0x08008000 + 96KB  Slot A       运行区, app 固定链接到此地址           */
/*  0x08020000 + 96KB  Slot B       暂存区, 升级时先写这里                 */
/*  0x08038000 + 2KB   元数据页 0                                         */
/*  0x08038800 + 2KB   元数据页 1   (与页 0 轮换写, 掉电安全)              */
/*                                                                       */
/*  修改本文件时必须同步:                                                 */
/*    1. Projects/MDK-ARM/iiot-gateway-f303.uvprojx 的 IROM 起始/大小      */
/*    2. system_gd32f30x.c 的 VECT_TAB_OFFSET (工程宏定义 0x8000)         */
/*************************************************************************/

#define OTA_FLASH_BASE          0x08000000U
#define OTA_BOOT_SIZE           0x00008000U     /* 32KB: 0x08000000~0x08007FFF */

#define OTA_SLOT_A_ADDR         0x08008000U     /* app 链接地址 */
#define OTA_SLOT_B_ADDR         0x08020000U     /* OTA 暂存区 */
#define OTA_SLOT_SIZE           0x00018000U     /* 96KB */

#define OTA_META_ADDR0          0x08038000U     /* 预留区第 1 页 */
#define OTA_META_ADDR1          0x08038800U     /* 预留区第 2 页 */

#define OTA_PAGE_SIZE           0x00000800U     /* GD32F30x HD 2KB/页 */

#define OTA_META_MAGIC          0x4F544131U     /* "OTA1" */
#define OTA_META_VERSION        1U

/* 升级状态机 (Bootloader 与 APP 共同遵守) */
#define OTA_STATE_IDLE          0U      /* 无升级任务, 直接启动 A */
#define OTA_STATE_READY         1U      /* B 已擦除, APP 正在接收数据 */
#define OTA_STATE_PENDING       2U      /* B 已完整写入并通过 CRC, 等 Bootloader 搬运 */
#define OTA_STATE_INSTALLING    3U      /* Bootloader 正在擦/搬 A (掉电后重搬) */
#define OTA_STATE_FAILED        4U      /* 升级失败, 保留旧 A 继续启动 */

/* 升级元数据: 写在元数据页起始, 双页轮换 + seq 递增, crc16 覆盖前 32 字节 */
typedef struct
{
    uint32_t magic;
    uint32_t seq;
    uint32_t state;
    uint32_t image_size;
    uint32_t image_crc32;
    uint32_t image_version;
    uint32_t image_addr;
    uint32_t try_count;
    uint16_t crc16;
    uint16_t layout_ver;
} ota_meta_t;

#endif /* __OTA_LAYOUT_H */
