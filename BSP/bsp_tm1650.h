#ifndef __BSP_TM1650_H
#define __BSP_TM1650_H

/*************************************************************************/
/* bsp_tm1650.h —— TM1650 数码管/按键扫描 BSP 驱动 (类 I2C 两线协议)      */
/*                                                                       */
/* 硬件: SCL -> PC13, SDA -> PB3                                         */
/*    ★PB3 = JTDO(JTAG 数据脚), TM1650_Init() 内会关闭 JTAG、保留 SWD,    */
/*      调试器须使用 SWD(4 线 JTAG 会失效)                               */
/* 用法: TM1650_Init() -> TM1650_SetDisplay(1, 亮度) -> 写段码/显示数值    */
/*                                                                       */
/* 分层约束: 本头文件只包含 bsp_common.h(+stdint), 不含 gd32f30x.h 与     */
/*           board_config.h, 因此 APP 层可直接包含, 不引入底层库。        */
/*************************************************************************/

#include "bsp_common.h"
#include <stdint.h>

/* 初始化: 关 JTAG(释放 PB3) + SCL/SDA GPIO + 默认关屏 */
ret_code_t TM1650_Init(void);

/* 开/关屏 + 亮度: on 非 0 开屏; brightness 必须 1~8, 越界返回 RET_ERR_PARAM */
ret_code_t TM1650_SetDisplay(uint8_t on, uint8_t brightness);

/* 写 1 位段码: pos 0~1(板上 2 位, 见 BSP_TM1650_DIGIT_NUM), 越界返回错误
 * seg: bit0=a ... bit6=g, bit7=dp(小数点) */
ret_code_t TM1650_WriteDigit(uint8_t pos, uint8_t seg);

/* 显示整数: 范围 -99~99, 右对齐, 消隐前导零, 越界返回 RET_ERR_PARAM */
ret_code_t TM1650_ShowNum(int16_t num);

/* 显示温度(单位 0.1℃): 保留 1 位小数, 范围 -99.9~999.9
 * 例: 264 -> " 26.4"; -52 -> "- 5.2"; 1250 -> "125.0" */
ret_code_t TM1650_ShowTemp(int16_t tenths);

/* 显示 4 字符故障码(支持 0-9 E - 空格), 如 "E01" */
ret_code_t TM1650_ShowCode(const char *text);

/* 读按键: *key 输出按键值(低 4 位), 无按键输出 0 */
ret_code_t TM1650_ReadKey(uint8_t *key);

/* 诊断: 4 个 GRID 全写全亮段码 —— 哪两位数码管亮即为其物理 GRID 位置 */
ret_code_t TM1650_DiagAllGrids(void);

/* 诊断: 读取累计 NACK 次数 (激增 = 时序/接线异常) */
uint32_t TM1650_GetNackCnt(void);

#endif /* __BSP_TM1650_H */
