#ifndef __APP_OTA_H
#define __APP_OTA_H

#include <stdint.h>

/*************************************************************************/
/* app_ota.h —— APP 侧 OTA 接收器 (数据先写 Slot B, Bootloader 负责搬运)    */
/*                                                                       */
/*  职责划分:                                                             */
/*    APP   : 通过 Modbus 自定义功能码接收固件 -> 写 Slot B -> 校验 CRC32   */
/*            -> 写升级元数据(state=PENDING) -> 软复位                     */
/*    Boot  : 校验 Slot B -> 擦 Slot A -> 搬运 -> 校验 -> 跳转             */
/*                                                                       */
/*  Modbus 自定义功能码(用户自定义区 65~72, 仅本机地址, 不支持广播):        */
/*    0x41 BEGIN : req = 41 | size u32 | crc32 u32 | version u32 (LE)      */
/*                 resp = 41 | status                                     */
/*    0x42 DATA  : req = 42 | offset u32 | dlen u8 | data[dlen] (LE)       */
/*                 resp = 42 | status    (dlen <= 96, 帧长 <= 105B, 低于  */
/*                 USART1 DMA 128B 缓冲, 不会触发 DMA 满停)                */
/*    0x43 END   : req = 43                                                */
/*                 resp = 43 | status    (OK 后约 300ms 软复位去安装)      */
/*    0x44 STATUS: req = 44                                                */
/*                 resp = 44 | state u8 | received u32 | size u32 |        */
/*                        version u32 | crc32 u32   (LE)                   */
/*                                                                       */
/*  典型上位机流程: BEGIN -> 轮询 STATUS 直到 READY -> 逐块 DATA ->        */
/*                  END -> 等待重启 -> 轮询 STATUS 确认 version 已更新      */
/*************************************************************************/

/* 接收器状态 (0x44 返回) */
#define APP_OTA_STATE_IDLE      0U      /* 空闲 */
#define APP_OTA_STATE_ERASING   1U      /* 正在擦 Slot B */
#define APP_OTA_STATE_READY     2U      /* 就绪, 可接收 DATA */
#define APP_OTA_STATE_DONE      3U      /* 校验通过, 等待复位安装 */
#define APP_OTA_STATE_FAILED    4U      /* 失败, 可重新 BEGIN */

/* 结果码 (0x41/0x42/0x43 的 status) */
#define APP_OTA_OK              0U
#define APP_OTA_ERR_BUSY        1U      /* 状态不允许(擦除中/已就绪/待复位) */
#define APP_OTA_ERR_PARAM       2U      /* 参数非法(长度/大小/分片) */
#define APP_OTA_ERR_OFFSET      3U      /* 偏移不连续或越界 */
#define APP_OTA_ERR_FLASH       4U      /* Flash 写失败 */
#define APP_OTA_ERR_META        5U      /* 元数据写入失败 */
#define APP_OTA_ERR_CRC         6U      /* 整镜像 CRC32 不符 */

#define APP_OTA_CHUNK_MAX       96U     /* 单帧数据上限(见文件头说明) */

/* 初始化: 读取上次升级元数据(版本号) + 创建 OTA 工作线程 */
void App_OtaInit(void);

/* Modbus 帧处理调用(均在 Modbus 任务上下文, 内部只做短操作) */
uint8_t App_OtaBegin(uint32_t size, uint32_t crc32, uint32_t version);
uint8_t App_OtaWrite(uint32_t offset, const uint8_t *data, uint16_t len);
uint8_t App_OtaFinish(void);

/* 状态查询 */
void App_OtaStatus(uint8_t *state, uint32_t *received, uint32_t *total,
                   uint32_t *version, uint32_t *crc32);

/* 当前已安装固件版本(来自升级元数据; 0=从未通过 OTA 升级) */
uint32_t App_OtaGetVersion(void);

/* 接收器状态: APP_OTA_STATE_xxx (HMI 告警显示用) */
uint8_t App_OtaGetState(void);

#endif /* __APP_OTA_H */
