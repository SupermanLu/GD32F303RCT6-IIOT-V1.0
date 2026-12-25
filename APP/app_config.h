#ifndef __APP_CONFIG_H
#define __APP_CONFIG_H

/*************************************************************************/
/* app_config.h —— 网关可持久化配置 (AT24C02 EEPROM)                       */
/*                                                                       */
/* 【网关数据流中的位置】                                                  */
/*   配置属于"静态设置", 不参与采集/上报数据流: 上电时本模块从 EEPROM 加载, */
/*   再分发给各业务模块(Modbus 从机地址/波特率、传感器采样周期、继电器     */
/*   上电默认态)。运行期修改走 FinSH 命令 `cfg`, `cfg save` 落盘后重启生效。*/
/*                                                                       */
/* 存储布局(EEPROM 偏移 0x00/0x20 双槽 A/B, 每槽 20 字节):                 */
/*   每次保存写入"非当前"槽且 seq+1; 上电取 seq 较新的有效槽 ——             */
/*   写新槽中途掉电时旧槽仍完整, 配置不会丢(工业掉电保护)。                  */
/*   [0-1] 魔数 0x4744('GD')   [2] 结构版本(v4)                            */
/*   [3]   Modbus 从机地址     [4-7] Modbus 波特率(小端 u32)               */
/*   [8]   继电器上电态        [9] 传感器采样周期(秒)                      */
/*   [10]  边缘联动规则使能    [11-12] 光照阈值(小端 u16, 0~4095)          */
/*   [13]  保留              [14-15] 轮换序号 seq(小端)                    */
/*   [16-17] 保留            [18-19] CRC16(0xA001, 覆盖 [0..17])           */
/*   魔数+版本+CRC 三重校验: EEPROM 空白/损坏/结构升级时自动回退默认值。    */
/*                                                                       */
/* 分层约束: 本头文件只依赖 bsp_common.h, APP 层可安全包含。               */
/*************************************************************************/

#include "bsp_common.h"

/* 出厂默认值 */
#define APP_CFG_DEFAULT_ADDR        1       /* Modbus 从机地址 */
#define APP_CFG_DEFAULT_BAUD        9600    /* RS485 波特率 */
#define APP_CFG_DEFAULT_RELAY_BOOT  0       /* 上电继电器断开 = 安全态 */
#define APP_CFG_DEFAULT_PERIOD_S    1       /* 传感器采样周期(秒) */
#define APP_CFG_DEFAULT_RULE_ENABLE 0       /* 边缘联动规则默认关闭 */
#define APP_CFG_DEFAULT_LIGHT_THRESH 1000   /* 光照阈值默认值(0~4095, 低于=暗) */

/* 可持久化配置项 */
typedef struct {
    uint8_t  modbus_addr;       /* Modbus 从机地址 1~247 */
    uint32_t modbus_baud;       /* 9600/19200/38400/57600/115200, 仅上电生效 */
    uint8_t  relay_boot;        /* 上电继电器默认态: 0=断开 1=吸合 */
    uint8_t  sensor_period_s;   /* 传感器采样周期 1~60 秒 */
    uint8_t  rule_enable;       /* 边缘联动规则: 0=关 1=开(光照->继电器/按键->蜂鸣) */
    uint16_t light_threshold;   /* 光照阈值 0~4095, 低于阈值判定为"暗" */
} app_cfg_t;

/* 初始化: AT24C 初始化 -> 读 EEPROM -> 校验; 空白/损坏则写默认值
 * 返回 RET_ERR_HARDWARE 时内存中仍为默认值, 业务可继续运行 */
ret_code_t App_ConfigInit(void);

/* 取配置快照(内部互斥保护), 任意任务可安全调用 */
void App_ConfigSnapshot(app_cfg_t *out);

/* 校验并保存(写 EEPROM + 更新内存); 参数越界返回 RET_ERR_PARAM 且不改任何状态 */
ret_code_t App_ConfigSave(const app_cfg_t *in);

#endif /* __APP_CONFIG_H */
