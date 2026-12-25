#ifndef __BSP_DS18B20_H
#define __BSP_DS18B20_H

/*************************************************************************/
/* bsp_ds18b20.h —— DS18B20 单总线温度传感器 BSP 驱动                     */
/*                                                                       */
/* 硬件: DQ -> PC9, 需外部 4.7K 上拉到 3.3V                               */
/* 用法: 先 DS18B20_Init(), 再在线程中调用 DS18B20_ReadTemp() 读温度      */
/*                                                                       */
/* 分层约束: 本头文件只包含 bsp_common.h(+stdint), 不含 gd32f30x.h 与     */
/*           board_config.h, 因此 APP 层可直接包含, 不引入底层库。        */
/*************************************************************************/

#include "bsp_common.h"
#include <stdint.h>

/* 初始化: 启动 DWT 微秒延时基准 + 配置 DQ(开漏输出, 空闲释放为高) */
ret_code_t DS18B20_Init(void);

/* 读一次温度, 输出单位 0.1℃(如 253 = 25.3℃)
 * 含 800ms 转换等待, 必须在线程上下文调用; 无应答返回 RET_ERR_TIMEOUT */
ret_code_t DS18B20_ReadTemp(int16_t *temp_0p1);

#endif /* __BSP_DS18B20_H */
