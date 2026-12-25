#define BSP_LOG_TAG             "app.data"
#include "app_data.h"

/*************************************************************************/
/* app_data.c —— 全局数据中心实现                                          */
/*                                                                       */
/* 并发策略: 互斥锁保护结构体一致性, 加锁带 100ms 超时(禁止无限等待)。     */
/*           读侧推荐 App_DataGetSnapshot() 直接取快照, 避免长时间持锁。   */
/*************************************************************************/

#include <rtthread.h>
#include <string.h>

#define APP_DATA_LOCK_TIMEOUT_MS    100     /* 加锁超时: 防止死锁/无限等待 */

/* 全局数据中心实例 */
app_sys_data_t g_sys_data;

static rt_mutex_t app_data_mutex = RT_NULL;

/* 初始化: 创建互斥锁 + 结构体清零 */
ret_code_t App_DataInit(void)
{
    if (app_data_mutex == RT_NULL)
    {
        /* 优先级继承: 避免低优先级任务持锁导致高优先级任务被长期阻塞 */
        app_data_mutex = rt_mutex_create("sys_data", RT_IPC_FLAG_PRIO);
        if (app_data_mutex == RT_NULL)
        {
            LOG_E("create data mutex failed");
            return RET_ERR_HARDWARE;
        }
    }

    memset(&g_sys_data, 0, sizeof(g_sys_data));
    LOG_I("data hub init ok, size=%u bytes", (unsigned)sizeof(g_sys_data));
    return RET_OK;
}

/* 加锁(带超时) */
ret_code_t App_DataLock(void)
{
    rt_err_t err;

    if (app_data_mutex == RT_NULL)
    {
        return RET_ERR_HARDWARE;            /* 未初始化 */
    }

    err = rt_mutex_take(app_data_mutex, rt_tick_from_millisecond(APP_DATA_LOCK_TIMEOUT_MS));
    if (err != RT_EOK)
    {
        LOG_W("data lock timeout");
        return RET_ERR_TIMEOUT;             /* 超时: 不无限等待 */
    }

    return RET_OK;
}

/* 解锁 */
void App_DataUnlock(void)
{
    if (app_data_mutex != RT_NULL)
    {
        (void)rt_mutex_release(app_data_mutex);
    }
}

/* 取一致性快照: 加锁 -> 拷贝 -> 解锁 */
ret_code_t App_DataGetSnapshot(app_sys_data_t *out)
{
    ret_code_t ret;

    if (out == NULL)
    {
        return RET_ERR_PARAM;
    }

    ret = App_DataLock();
    if (ret != RET_OK)
    {
        return ret;
    }

    memcpy(out, &g_sys_data, sizeof(app_sys_data_t));
    App_DataUnlock();

    return RET_OK;
}

/* 数据变更标记: 版本号自增, 上层可据此判断是否需要刷新显示/上报 */
void App_DataMarkChanged(void)
{
    g_sys_data.version++;
}
