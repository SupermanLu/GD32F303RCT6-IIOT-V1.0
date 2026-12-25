#ifndef __APP_SENSOR_H
#define __APP_SENSOR_H

/*************************************************************************/
/* app_sensor.h —— 传感器业务层 (光照 ADC + DS18B20 温度周期采集)         */
/* 分层约束: 本层禁止包含 gd32f30x.h, 只调用 BSP 层 API。                  */
/*************************************************************************/

#include "bsp_common.h"

ret_code_t App_SensorInit(void);    /* 创建并启动传感器采集任务 */

#endif /* __APP_SENSOR_H */
