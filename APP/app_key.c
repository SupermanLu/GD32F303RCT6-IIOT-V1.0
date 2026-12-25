#define BSP_LOG_TAG             "app.key"
#include "app_key.h"

/*************************************************************************/
/* app_key.c —— 按键业务: 每 10ms 扫描                                     */
/*   短按/长按统一交给 app_hmi 处理(翻页/模式/手动继电器),                 */
/*   本模块只负责消抖扫描与把按键位图发布到数据中心(云端可见)。             */
/*************************************************************************/

#include <rtthread.h>
#include "bsp_key.h"
#include "app_data.h"
#include "app_hmi.h"

#define APP_KEY_TASK_PRIO       5       /* 优先级: 高于传感器采集任务 */
#define APP_KEY_TASK_STACK      512     /* 含 LOG 打印, 栈给足 */
#define APP_KEY_SCAN_MS         10      /* 扫描周期, 与 KEY_Scan 内部计时一致 */

static rt_thread_t app_key_thread = RT_NULL;

/* 更新数据中心里的按键位图(1=按下), 加锁保护 */
static void app_key_publish(key_id_t id, uint8_t pressed)
{
    if (App_DataLock() != RET_OK)
    {
        return;
    }

    if (pressed)
    {
        g_sys_data.status.key_state |= (uint8_t)(1U << id);
    }
    else
    {
        g_sys_data.status.key_state &= (uint8_t)~(1U << id);
    }
    g_sys_data.status.status_tick = rt_tick_get();
    App_DataMarkChanged();

    App_DataUnlock();
}

/* 按键任务入口 */
static void app_key_thread_entry(void *parameter)
{
    key_msg_t msg;

    (void)parameter;

    if (KEY_Init() != RET_OK)
    {
        LOG_E("key init failed");
        return;
    }

    while (1)
    {
        if ((KEY_Scan(&msg) == RET_OK) && (msg.event != KEY_EVENT_NONE))
        {
            switch (msg.event)
            {
            case KEY_EVENT_DOWN:
                app_key_publish(msg.id, 1);         /* 按下: 置位 */
                break;

            case KEY_EVENT_UP:
                app_key_publish(msg.id, 0);         /* 松开: 清零 */
                break;

            case KEY_EVENT_SHORT:
                /* 短按在"松开"时才上报, 必须先清位图, 否则数据中心里
                 * 该键会一直保持按下(1), OLED/Modbus 读到的电平永远不复位 */
                app_key_publish(msg.id, 0);
                App_HmiKeyEvent((uint8_t)msg.id, 0U);   /* 翻页/模式/手动继电器 */
                LOG_I("KEY%u short", msg.id + 1);
                break;

            case KEY_EVENT_LONG:
                App_HmiKeyEvent((uint8_t)msg.id, 1U);   /* 长按: K2 强制回 AUTO */
                LOG_I("KEY%u long press", msg.id + 1);
                break;

            default:
                break;
            }
        }

        rt_thread_mdelay(APP_KEY_SCAN_MS);
    }
}

/* 创建按键任务 */
ret_code_t App_KeyInit(void)
{
    app_key_thread = rt_thread_create("app_key", app_key_thread_entry, RT_NULL,
                                      APP_KEY_TASK_STACK, APP_KEY_TASK_PRIO, 20);
    if (app_key_thread == RT_NULL)
    {
        LOG_E("create key thread failed");
        return RET_ERR_HARDWARE;
    }

    rt_thread_startup(app_key_thread);
    LOG_I("key task started");
    return RET_OK;
}
