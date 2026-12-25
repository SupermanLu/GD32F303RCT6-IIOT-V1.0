#define BSP_LOG_TAG             "app.ctrl"
#include "app_ctrl.h"

/*************************************************************************/
/* app_ctrl.c —— 控制执行任务: 轮询 g_sys_data.ctrl, 驱动继电器/蜂鸣器      */
/*                                                                       */
/* 设计要点:                                                              */
/*   1. 只读数据中心快照字段, 不解析协议 —— 协议与执行彻底解耦              */
/*   2. 状态缓存: 仅在指令变化时调 BSP, 避免高频重复写寄存器               */
/*   3. 100ms 轮询: 控制响应延迟 <= 100ms + 协议层延迟, 工业现场够用       */
/*************************************************************************/

#include <rtthread.h>
#include "bsp_relay.h"
#include "bsp_beep.h"
#include "app_data.h"
#include "app_config.h"
#include "app_health.h"

#define APP_CTRL_TASK_PRIO      7       /* 低于传感器采集(6), 控制无实时硬要求 */
#define APP_CTRL_TASK_STACK     512
#define APP_CTRL_POLL_MS        100

static rt_thread_t ctrl_thread = RT_NULL;

/* 控制执行任务入口 */
static void app_ctrl_thread_entry(void *parameter)
{
    uint8_t last_relay = 0xFF;              /* 0xFF = 未知, 保证首轮必然执行 */
    uint8_t last_beep  = 0xFF;

    (void)parameter;

    if (RELAY_Init() != RET_OK)
    {
        LOG_E("relay init failed");
    }
    if (BEEP_Init() != RET_OK)
    {
        LOG_E("beep init failed");
    }

    /* 上电默认继电器状态: 来自持久化配置(relay_boot), 默认 0=断开(安全态) */
    {
        app_cfg_t cfg;

        App_ConfigSnapshot(&cfg);
        if (App_DataLock() == RET_OK)
        {
            g_sys_data.ctrl.relay_state = (cfg.relay_boot != 0) ? 1U : 0U;
            g_sys_data.ctrl.ctrl_tick = rt_tick_get();
            App_DataUnlock();
        }
        LOG_I("relay boot state = %u (from config)", cfg.relay_boot);
    }

    LOG_I("ctrl task started, poll=%ums", APP_CTRL_POLL_MS);

    while (1)
    {
        uint8_t relay;
        uint8_t beep;

        Health_Heartbeat(HEALTH_BIT_CTRL);

        if (App_DataLock() == RET_OK)
        {
            relay = g_sys_data.ctrl.relay_state;
            beep  = g_sys_data.ctrl.beep_state;
            App_DataUnlock();
        }
        else
        {
            rt_thread_mdelay(APP_CTRL_POLL_MS);
            continue;                       /* 取锁失败: 跳过本轮, 不阻塞 */
        }

        /* 变化才执行, 减少无效寄存器写 */
        if (relay != last_relay)
        {
            if (relay)
            {
                RELAY_On();
                LOG_I("relay ON");
            }
            else
            {
                RELAY_Off();
                LOG_I("relay OFF");
            }
            last_relay = relay;
        }

        if (beep != last_beep)
        {
            if (beep)
            {
                BEEP_On();
            }
            else
            {
                BEEP_Off();
            }
            last_beep = beep;
        }

        rt_thread_mdelay(APP_CTRL_POLL_MS);
    }
}

/* 创建控制执行任务 */
ret_code_t App_CtrlInit(void)
{
    ctrl_thread = rt_thread_create("app_ctrl", app_ctrl_thread_entry, RT_NULL,
                                   APP_CTRL_TASK_STACK, APP_CTRL_TASK_PRIO, 20);
    if (ctrl_thread == RT_NULL)
    {
        LOG_E("create ctrl thread failed");
        return RET_ERR_HARDWARE;
    }

    rt_thread_startup(ctrl_thread);
    return RET_OK;
}
