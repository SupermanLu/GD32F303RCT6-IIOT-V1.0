#define BSP_LOG_TAG             "app.rule"
#include "app_rule.h"

/*************************************************************************/
/* app_rule.c —— 边缘联动规则任务                                         */
/*                                                                       */
/* 设计要点:                                                              */
/*   1. 只读 g_sys_data 快照 + app_config 快照, 决策结果写回 g_sys_data    */
/*      -> 由 app_ctrl 统一落到硬件(继电器/蜂鸣器), 与云端控制共用同一通道  */
/*   2. 光照规则带 ±5% 滞回, 只在"亮->暗/暗->亮"跃迁时动作一次,            */
/*      避免阈值附近抖动导致继电器反复吸合                                 */
/*   3. 仅在 AUTO 模式下参与控制; MANUAL 模式(本地按键/云端切换)时规则停用   */
/*   4. 规则关闭时清内部状态, 重新开启不会误触发                           */
/*************************************************************************/

#include <rtthread.h>
#include "app_data.h"
#include "app_config.h"
#include "app_health.h"

#define APP_RULE_TASK_PRIO      8       /* 低于 ctrl(7), 本地规则无硬实时要求 */
#define APP_RULE_TASK_STACK     512
#define APP_RULE_POLL_MS        100     /* 与 app_ctrl 执行周期一致 */
#define APP_RULE_HYST_PERMILLE  50U     /* 滞回 ±5% */

static rt_thread_t app_rule_thread = RT_NULL;

/* 规则线程入口 */
static void app_rule_thread_entry(void *parameter)
{
    app_cfg_t      cfg;
    app_sys_data_t snap;
    uint8_t        last_dark   = 0xFFU;     /* 0xFF = 未初始化, 首次只记录不动作 */
    uint16_t       hi;
    uint16_t       lo;
    uint8_t        dark_now;

    (void)parameter;

    LOG_I("rule task started, poll=%ums", APP_RULE_POLL_MS);

    while (1)
    {
        Health_Heartbeat(HEALTH_BIT_RULE);
        App_ConfigSnapshot(&cfg);
        (void)App_DataGetSnapshot(&snap);

        if ((cfg.rule_enable != 0U) && (snap.ctrl.mode == APP_MODE_AUTO))
        {
            /* ---- 规则1: 光照阈值 -> 继电器(±5% 滞回, 仅跃迁时动作) ---- */
            hi = (uint16_t)(cfg.light_threshold +
                            (uint32_t)cfg.light_threshold * APP_RULE_HYST_PERMILLE / 1000U);
            lo = (uint16_t)(cfg.light_threshold -
                            (uint32_t)cfg.light_threshold * APP_RULE_HYST_PERMILLE / 1000U);

            if (last_dark == 0xFFU)
            {
                last_dark = (snap.status.light <= lo) ? 1U : 0U;   /* 首次只记录当前亮暗 */
            }

            dark_now = last_dark;
            if ((last_dark == 0U) && (snap.status.light <= lo))
            {
                dark_now = 1U;
            }
            else if ((last_dark == 1U) && (snap.status.light >= hi))
            {
                dark_now = 0U;
            }

            if (dark_now != last_dark)
            {
                last_dark = dark_now;
                if (App_DataLock() == RET_OK)
                {
                    g_sys_data.ctrl.relay_state = dark_now;
                    g_sys_data.ctrl.ctrl_tick = rt_tick_get();
                    App_DataUnlock();
                }
                App_DataMarkChanged();
                LOG_I("rule: light=%u (lo=%u hi=%u) -> relay %s",
                      snap.status.light, lo, hi, dark_now ? "ON(暗)" : "OFF(亮)");
            }
        }
        else
        {
            /* 规则关闭或处于 MANUAL: 复位状态, 回到 AUTO 时不会误触发 */
            last_dark = 0xFFU;
        }

        rt_thread_mdelay(APP_RULE_POLL_MS);
    }
}

/* 创建边缘规则任务 */
ret_code_t App_RuleInit(void)
{
    app_rule_thread = rt_thread_create("app_rule", app_rule_thread_entry, RT_NULL,
                                       APP_RULE_TASK_STACK, APP_RULE_TASK_PRIO, 20);
    if (app_rule_thread == RT_NULL)
    {
        LOG_E("create rule thread failed");
        return RET_ERR_HARDWARE;
    }

    rt_thread_startup(app_rule_thread);
    return RET_OK;
}
