#define BSP_LOG_TAG             "app.sensor"
#include "app_sensor.h"

/*************************************************************************/
/* app_sensor.c —— 传感器业务: 每 1s 采集一次光照与温度, 200ms 轮询触摸   */
/*   光照: PB0(ADC0_CH8), 8 次平均                                        */
/*   温度: DS18B20(PC9), 精度 0.1℃                                        */
/*   触摸: TTP223(PC7), 电平翻转(类自锁)模式, 电平变化=一次触摸            */
/*************************************************************************/

#include <rtthread.h>
#include "bsp_light.h"
#include "bsp_ds18b20.h"
#include "bsp_touch.h"
#include "app_data.h"
#include "app_config.h"
#include "app_health.h"
#include "app_hmi.h"

#define APP_SENSOR_TASK_PRIO    6
#define APP_SENSOR_TASK_STACK   512
#define APP_SENSOR_PERIOD_MS    1000    /* 默认采集周期, 运行期以持久化配置为准 */

static rt_thread_t app_sensor_thread = RT_NULL;

/* 温度格式化辅助: 0.1℃ -> "25.3" 风格打印(负数按绝对值取小数位) */
static void app_sensor_show_temp(int16_t temp_0p1)
{
    int16_t frac;

    frac = (temp_0p1 < 0) ? (int16_t)(-temp_0p1) : temp_0p1;
    LOG_I("temp = %d.%d C", temp_0p1 / 10, frac % 10);
}

/* 触摸键轮询: 电平与上次不同即视为一次触摸翻转, 写入数据中心并打日志 */
static void app_sensor_poll_touch(uint8_t *last_level)
{
    uint8_t level = 0;

    if (TOUCH_Read(&level) != RET_OK)
    {
        return;
    }

    if (level == *last_level)
    {
        return;
    }
    *last_level = level;

    if (App_DataLock() == RET_OK)
    {
        g_sys_data.status.touch_state = level;
        g_sys_data.status.status_tick = rt_tick_get();
        App_DataMarkChanged();
        App_DataUnlock();
    }
    LOG_I("touch -> %d", (int)level);

    /* 翻转自锁模式: 每次电平变化即一次触摸, 交给 HMI 执行消音/手动继电器 */
    App_HmiTouchEvent();
}

/* 传感器采集任务入口 */
static void app_sensor_thread_entry(void *parameter)
{
    uint16_t light = 0;
    int16_t  temp  = 0;
    uint8_t  touch_level = 0;

    (void)parameter;

    if (Light_Init() != RET_OK)
    {
        LOG_E("light adc init failed");
    }

    if (DS18B20_Init() != RET_OK)
    {
        LOG_E("ds18b20 init failed");
    }

    if (TOUCH_Init(&touch_level) != RET_OK)
    {
        LOG_E("touch init failed");
    }
    else
    {
        /* 上电初始电平同步到数据中心, 避免首个触摸翻转前一直为 0 */
        if (App_DataLock() == RET_OK)
        {
            g_sys_data.status.touch_state = touch_level;
            App_DataMarkChanged();
            App_DataUnlock();
        }
        LOG_I("touch initial level=%d", (int)touch_level);
    }

    while (1)
    {
        app_cfg_t cfg;
        uint32_t  period_ms;

        Health_Heartbeat(HEALTH_BIT_SENSOR);

        /* 采集周期来自持久化配置(1~60s), `cfg set period` 后下一轮即生效 */
        App_ConfigSnapshot(&cfg);
        period_ms = (uint32_t)cfg.sensor_period_s * 1000U;
        if (period_ms == 0)
        {
            period_ms = APP_SENSOR_PERIOD_MS;
        }

        if (Light_ReadAvg(&light, 8) == RET_OK)
        {
            /* 采集值写入数据中心(加锁保护), 显示/上报模块统一从这里读 */
            if (App_DataLock() == RET_OK)
            {
                g_sys_data.status.light = light;
                g_sys_data.status.status_tick = rt_tick_get();
                App_DataMarkChanged();
                App_DataUnlock();
            }
            LOG_I("light = %u", light);
        }
        else
        {
            LOG_W("light read failed");
        }

        if (DS18B20_ReadTemp(&temp) == RET_OK)
        {
            if (App_DataLock() == RET_OK)
            {
                g_sys_data.status.temperature = temp;
                g_sys_data.status.status_tick = rt_tick_get();
                App_DataMarkChanged();
                App_DataUnlock();
            }
            app_sensor_show_temp(temp);
        }
        else
        {
            LOG_W("ds18b20 no response");
        }

        /* 长延时拆成 200ms 分片, 每片补一次心跳:
         * 采集周期可配置到 60s, 不能整个周期都不喂心跳, 否则健康监控误判 */
        {
            uint32_t remain = period_ms;

            while (remain > 0U)
            {
                uint32_t step = (remain > 200U) ? 200U : remain;

                rt_thread_mdelay((rt_int32_t)step);
                Health_Heartbeat(HEALTH_BIT_SENSOR);
                app_sensor_poll_touch(&touch_level);    /* 触摸响应 200ms */
                remain -= step;
            }
        }
    }
}

/* 创建传感器任务 */
ret_code_t App_SensorInit(void)
{
    app_sensor_thread = rt_thread_create("app_sensor", app_sensor_thread_entry, RT_NULL,
                                         APP_SENSOR_TASK_STACK, APP_SENSOR_TASK_PRIO, 20);
    if (app_sensor_thread == RT_NULL)
    {
        LOG_E("create sensor thread failed");
        return RET_ERR_HARDWARE;
    }

    rt_thread_startup(app_sensor_thread);
    LOG_I("sensor task started");
    return RET_OK;
}
