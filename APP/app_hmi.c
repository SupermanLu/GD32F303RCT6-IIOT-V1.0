#define BSP_LOG_TAG             "app.hmi"
#include "app_hmi.h"

/*************************************************************************/
/* app_hmi.c —— 工业 HMI 语义: 告警评估 + LED 角色 + 页面/按键调度          */
/*                                                                       */
/*  与旧"按键点灯/数码管显示秒数"的演示逻辑相比:                           */
/*    - LED 反映系统状态(RUN/NET/ALM), 不再由按键直接点亮                   */
/*    - 告警统一评估后写入 g_sys_data.info.alarm_code, OLED/数码管/Modbus   */
/*      共用同一来源                                                      */
/*    - 模式 AUTO/MANUAL 写入 g_sys_data.ctrl.mode, 规则任务据此决定是否     */
/*      参与控制; 本地手动继电器仅在 MANUAL 下允许, 防止误动                  */
/*    - 告警出现时蜂鸣器响, 触摸一次现场消音并记录已确认; 告警清除自动复位   */
/*************************************************************************/

#include <rtthread.h>
#include "app_data.h"
#include "app_ota.h"
#include "bsp_led.h"

#define APP_HMI_TASK_PRIO           9       /* 最低业务优先级, 只做慢速状态更新 */
#define APP_HMI_TASK_STACK          512
#define APP_HMI_TICK_MS             250
#define APP_HMI_PAGE_HOLD_MS        60000   /* 按键操作后手动页面保持 60s */
#define APP_HMI_AUTO_PAGE_MS        5000    /* 无操作时 5s 轮播一页 */
#define APP_HMI_NET_ALARM_DELAY_MS  30000   /* 网络离线超过 30s 才告警(避开上电重连) */

static rt_thread_t hmi_thread = RT_NULL;

static uint8_t  s_page = APP_HMI_PAGE_MAIN;
static volatile rt_tick_t s_hold_until = 0;     /* 手动翻页保持截止时刻 */
static uint32_t s_net_bad_ms = 0;               /* 网络连续离线时长 */
static uint32_t s_led_tick = 0;
static uint8_t  s_alarm_ack = 0;                /* 告警现场已确认(触摸消音)标志 */

/*-----------------------------------------------------------------------*/
/* 手动页面是否仍在保持期内(签名比较, tick 回绕安全)                       */
/*-----------------------------------------------------------------------*/
static uint8_t hmi_hold_active(void)
{
    return ((int32_t)(rt_tick_get() - s_hold_until) < 0) ? 1U : 0U;
}

uint8_t App_HmiGetPage(void)
{
    uint32_t step;

    if (hmi_hold_active() != 0U)
    {
        return s_page;
    }

    step = rt_tick_get() / (uint32_t)rt_tick_from_millisecond(APP_HMI_AUTO_PAGE_MS);
    return (uint8_t)(step % APP_HMI_PAGE_NUM);
}

/*-----------------------------------------------------------------------*/
/* 告警评估: 传感器 > 网络 > OTA (取最严重的一个)                          */
/*-----------------------------------------------------------------------*/
static uint8_t hmi_eval_alarm(const app_sys_data_t *snap)
{
    /* DS18B20 断线返回 -55.0℃; 量程外同样视为传感器故障 */
    if ((snap->status.temperature < -400) || (snap->status.temperature > 1250))
    {
        return APP_ALARM_SENSOR;
    }
    if (s_net_bad_ms >= APP_HMI_NET_ALARM_DELAY_MS)
    {
        return APP_ALARM_NET;
    }
    if (App_OtaGetState() == APP_OTA_STATE_FAILED)
    {
        return APP_ALARM_OTA;
    }
    return APP_ALARM_NONE;
}

/*-----------------------------------------------------------------------*/
/* HMI 任务: 250ms 评估告警 + 驱动 LED                                     */
/*-----------------------------------------------------------------------*/
static void app_hmi_thread_entry(void *parameter)
{
    app_sys_data_t snap;
    uint8_t        net_ok;
    uint8_t        alarm;
    uint8_t        relay;

    (void)parameter;

    LOG_I("hmi task started, tick=%ums", APP_HMI_TICK_MS);

    for (;;)
    {
        (void)App_DataGetSnapshot(&snap);

        /* 1. 网络离线计时(上电/重连有 30s 宽限) */
        net_ok = (((snap.info.net_connected & 0x03U) == 0x03U)) ? 1U : 0U;
        if (net_ok != 0U)
        {
            s_net_bad_ms = 0;
        }
        else if (s_net_bad_ms < (APP_HMI_NET_ALARM_DELAY_MS + 5000U))
        {
            s_net_bad_ms += APP_HMI_TICK_MS;
        }

        /* 2. 统一告警码: 新告警亮告警音(蜂鸣器), 告警清除灭音并复位确认 */
        alarm = hmi_eval_alarm(&snap);
        if (alarm != snap.info.alarm_code)
        {
            s_alarm_ack = 0;

            if (App_DataLock() == RET_OK)
            {
                g_sys_data.info.alarm_code = alarm;
                g_sys_data.ctrl.beep_state = (alarm != APP_ALARM_NONE) ? 1U : 0U;
                g_sys_data.ctrl.ctrl_tick = rt_tick_get();
                App_DataUnlock();
            }
            App_DataMarkChanged();
            LOG_W("alarm -> %u", alarm);
            if (alarm != APP_ALARM_NONE)
            {
                LOG_W("alarm beep ON (touch to ack)");
            }
        }

        /* 3. LED 角色: RUN 1Hz / NET 在线常亮 / ALM 告警常亮 */
        if ((s_led_tick & 0x01U) == 0U)
        {
            (void)LED_Toggle(LED_ID_1);
        }
        s_led_tick++;

        if (net_ok != 0U)
        {
            (void)LED_On(LED_ID_2);
        }
        else
        {
            (void)LED_Off(LED_ID_2);
        }

        if (alarm != APP_ALARM_NONE)
        {
            (void)LED_On(LED_ID_3);
        }
        else
        {
            (void)LED_Off(LED_ID_3);
        }

        rt_thread_mdelay(APP_HMI_TICK_MS);
    }
}

/*-----------------------------------------------------------------------*/
/* 按键动作                                                              */
/*   K1: 翻页并暂停轮播 60s                                               */
/*   K2: 短按 AUTO<->MANUAL; 长按强制 AUTO(失效安全)                      */
/*   K3: 短按 MANUAL 下切换继电器; AUTO 下拒绝                             */
/*-----------------------------------------------------------------------*/
void App_HmiKeyEvent(uint8_t key_id, uint8_t long_press)
{
    app_sys_data_t snap;
    uint8_t        new_mode;
    uint8_t        relay;

    if (key_id == 0U)
    {
        if (long_press != 0U)
        {
            return;
        }
        s_page = (uint8_t)((s_page + 1U) % APP_HMI_PAGE_NUM);
        s_hold_until = rt_tick_get() + rt_tick_from_millisecond(APP_HMI_PAGE_HOLD_MS);
        LOG_I("page -> %u (hold %ums)", s_page, APP_HMI_PAGE_HOLD_MS);
        return;
    }

    if (key_id == 1U)
    {
        (void)App_DataGetSnapshot(&snap);

        if (long_press != 0U)
        {
            new_mode = APP_MODE_AUTO;                   /* 长按: 安全回自动 */
        }
        else
        {
            new_mode = (snap.ctrl.mode == APP_MODE_AUTO) ? APP_MODE_MANUAL : APP_MODE_AUTO;
        }

        if (App_DataLock() == RET_OK)
        {
            g_sys_data.ctrl.mode = new_mode;
            g_sys_data.ctrl.ctrl_tick = rt_tick_get();
            App_DataUnlock();
            App_DataMarkChanged();
        }
        LOG_I("mode -> %s%s", (new_mode == APP_MODE_AUTO) ? "AUTO" : "MANUAL",
              (long_press != 0U) ? " (long)" : "");
        return;
    }

    if (key_id == 2U)
    {
        if (long_press != 0U)
        {
            return;
        }
        (void)App_DataGetSnapshot(&snap);
        if (snap.ctrl.mode != APP_MODE_MANUAL)
        {
            LOG_W("relay key ignored in AUTO (K2 -> MANUAL first)");
            return;
        }

        if (App_DataLock() == RET_OK)
        {
            relay = (g_sys_data.ctrl.relay_state != 0U) ? 0U : 1U;
            g_sys_data.ctrl.relay_state = relay;
            g_sys_data.ctrl.ctrl_tick = rt_tick_get();
            App_DataUnlock();
            App_DataMarkChanged();
            LOG_I("manual relay -> %u", relay);
        }
    }
}

/*-----------------------------------------------------------------------*/
/* 触摸事件(由 app_sensor 调用):                                         */
/*   TTP223 为翻转自锁模式, 每次电平变化=一次触摸:                         */
/*   1. 有告警: 现场消音(关蜂鸣器 + 标记已确认, 告警清除前保持静音)         */
/*   2. 无告警且 MANUAL: 切换继电器(与 K3 等价); AUTO 下拒绝, 防误触       */
/*-----------------------------------------------------------------------*/
void App_HmiTouchEvent(void)
{
    app_sys_data_t snap;
    uint8_t        alarm;
    uint8_t        relay;

    (void)App_DataGetSnapshot(&snap);
    alarm = snap.info.alarm_code;

    if (alarm != APP_ALARM_NONE)
    {
        if ((s_alarm_ack == 0) || (snap.ctrl.beep_state != 0U))
        {
            s_alarm_ack = 1;
            if (App_DataLock() == RET_OK)
            {
                g_sys_data.ctrl.beep_state = 0U;
                g_sys_data.ctrl.ctrl_tick = rt_tick_get();
                App_DataUnlock();
                App_DataMarkChanged();
            }
            LOG_I("touch: alarm %u ack -> beep off", alarm);
        }
        else
        {
            LOG_I("touch: alarm %u already acked", alarm);
        }
        return;
    }

    if (snap.ctrl.mode != APP_MODE_MANUAL)
    {
        LOG_W("touch ignored in AUTO (no alarm; K2 -> MANUAL for relay)");
        return;
    }

    if (App_DataLock() == RET_OK)
    {
        relay = (g_sys_data.ctrl.relay_state != 0U) ? 0U : 1U;
        g_sys_data.ctrl.relay_state = relay;
        g_sys_data.ctrl.ctrl_tick = rt_tick_get();
        App_DataUnlock();
        App_DataMarkChanged();
        LOG_I("touch: manual relay -> %u", relay);
    }
}

void App_HmiInit(void)
{
    hmi_thread = rt_thread_create("app_hmi", app_hmi_thread_entry, RT_NULL,
                                  APP_HMI_TASK_STACK, APP_HMI_TASK_PRIO, 20);
    if (hmi_thread != RT_NULL)
    {
        rt_thread_startup(hmi_thread);
    }
    else
    {
        LOG_E("create hmi thread failed");
    }
}
