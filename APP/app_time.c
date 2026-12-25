#define BSP_LOG_TAG             "app.time"
#include "app_time.h"

/*************************************************************************/
/* app_time.c —— RTC 时间服务 + FinSH date 命令                            */
/*                                                                       */
/* 实现说明:                                                              */
/*   1. Unix 秒 <-> 公历 换算用 Howard Hinnant 的 days_from_civil 算法,    */
/*      不依赖 libc 的 time/mktime(裸机环境无时区数据库)。                 */
/*   2. 时间统一按 UTC 处理; 国内使用可在显示时自行 +8h, 避免引入时区配置。 */
/*   3. RTC 起振失败时 App_TimeUnix() 返回 0, 各处按"无时间"处理, 不影响   */
/*      采集与通信主链路。                                                 */
/*************************************************************************/

#include <rtthread.h>
#include <finsh.h>
#include "bsp_rtc.h"

/* 公历日期 -> 1970-01-01 起的天数(含闰年修正) */
static int64_t time_days_from_civil(int y, unsigned m, unsigned d)
{
    int      era;
    unsigned yoe;
    unsigned mp;
    unsigned doy;
    unsigned doe;

    mp = (m > 2U) ? (m - 3U) : (m + 9U);
    y -= (m <= 2U) ? 1 : 0;
    era = (y >= 0 ? y : y - 399) / 400;
    yoe = (unsigned)(y - era * 400);
    doy = (153U * mp + 2U) / 5U + d - 1U;
    doe = yoe * 365U + yoe / 4U - yoe / 100U + doy;

    return (int64_t)era * 146097 + (int64_t)doe - 719468;
}

/* 天数 -> 公历日期 */
static void time_civil_from_days(int64_t z, int *y, unsigned *m, unsigned *d)
{
    int64_t  era;
    unsigned doe;
    unsigned yoe;
    int      yr;
    unsigned doy;
    unsigned mp;

    z += 719468;
    era = (z >= 0 ? z : z - 146096) / 146097;
    doe = (unsigned)(z - era * 146097);
    yoe = (doe - doe / 1460U + doe / 36524U - doe / 146096U) / 365U;
    yr  = (int)(yoe + (unsigned)era * 400U);
    doy = doe - (365U * yoe + yoe / 4U - yoe / 100U);
    mp  = (5U * doy + 2U) / 153U;
    *d  = doy - (153U * mp + 2U) / 5U + 1U;
    *m  = (mp < 10U) ? (mp + 3U) : (mp - 9U);
    *y  = yr + (*m <= 2U ? 1 : 0);
}

/* 从字符串按固定位数取十进制数(digits<=0 则取到非数字为止) */
static uint32_t time_atoi(const char *s, int digits)
{
    uint32_t v = 0;

    while ((*s >= '0') && (*s <= '9') && (digits != 0))
    {
        v = v * 10U + (uint32_t)(*s - '0');
        s++;
        if (digits > 0)
        {
            digits--;
        }
    }
    return v;
}

ret_code_t App_TimeInit(void)
{
    ret_code_t ret = RTC_Init();

    if (ret != RET_OK)
    {
        LOG_W("rtc unavailable, timestamps disabled (ret=%d)", (int)ret);
    }
    return ret;
}

uint32_t App_TimeUnix(void)
{
    return RTC_GetUnix();
}

ret_code_t App_TimeSetUnix(uint32_t sec)
{
    return RTC_SetUnix(sec);
}

/*-----------------------------------------------------------------------*/
/* FinSH 命令: date                                                       */
/*-----------------------------------------------------------------------*/
static void time_show(void)
{
    uint32_t now = App_TimeUnix();
    int64_t  days;
    int      y;
    unsigned mo;
    unsigned d;
    unsigned hh;
    unsigned mm;
    unsigned ss;

    if (now == 0U)
    {
        rt_kprintf("rtc not available (check LXTAL / VBAT)\n");
        return;
    }

    days = (int64_t)(now / 86400U);
    time_civil_from_days(days, &y, &mo, &d);
    hh = (now % 86400U) / 3600U;
    mm = (now % 3600U) / 60U;
    ss = now % 60U;
    rt_kprintf("%04d-%02u-%02u %02u:%02u:%02u UTC (unix=%u)\n",
               y, mo, d, hh, mm, ss, (unsigned)now);
}

static int cmd_date(int argc, char **argv)
{
    uint32_t sec;
    int64_t  days;
    int      y;
    unsigned mo;
    unsigned d;
    unsigned hh;
    unsigned mm;
    unsigned ss;

    if (argc == 1)
    {
        time_show();
        return 0;
    }

    if (argc == 2)
    {
        sec = time_atoi(argv[1], 0);
        if (App_TimeSetUnix(sec) != RET_OK)
        {
            rt_kprintf("set failed (rtc not available)\n");
            return -1;
        }
        time_show();
        return 0;
    }

    if (argc == 3)
    {
        /* date YYYY-MM-DD HH:MM:SS */
        y  = (int)time_atoi(argv[1], 4);
        mo = time_atoi(argv[1] + 5, 2);
        d  = time_atoi(argv[1] + 8, 2);
        hh = time_atoi(argv[2], 2);
        mm = time_atoi(argv[2] + 3, 2);
        ss = time_atoi(argv[2] + 6, 2);

        if ((mo < 1U) || (mo > 12U) || (d < 1U) || (d > 31U) ||
            (hh > 23U) || (mm > 59U) || (ss > 59U))
        {
            rt_kprintf("invalid time format\n");
            return -1;
        }

        days = time_days_from_civil(y, mo, d);
        sec = (uint32_t)(days * 86400 + (int64_t)hh * 3600 + mm * 60 + ss);
        if (App_TimeSetUnix(sec) != RET_OK)
        {
            rt_kprintf("set failed (rtc not available)\n");
            return -1;
        }
        time_show();
        return 0;
    }

    rt_kprintf("usage: date | date <unix> | date YYYY-MM-DD HH:MM:SS\n");
    return -1;
}

MSH_CMD_EXPORT_ALIAS(cmd_date, date, "show/set RTC time (UTC)");
