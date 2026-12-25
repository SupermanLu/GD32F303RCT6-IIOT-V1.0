#define BSP_LOG_TAG "bsp.rtc"
#include "bsp_rtc.h"
#include "board_config.h"

/*************************************************************************/
/* bsp_rtc.c —— 片上 RTC 驱动 (Unix 秒计数器, 全超时保护)                   */
/*                                                                       */
/* 时钟链: LXTAL 32.768kHz(或降级 IRC40K) -> 预分频 -> 1Hz 32 位秒计数     */
/* 备份域: BKP_DATA_0~3 = 看门狗黑匣子; DATA_4 = RTC 初始化魔数;           */
/*         DATA_5 = 时钟源(1=LXTAL / 2=IRC40K)                           */
/*                                                                       */
/* ★关键教训: GD32 库的 rtc_register_sync_wait()/rtc_configuration_mode_  */
/*   enter() 是**无超时死等**, LXTAL 起振但频率不稳时会把启动卡死在 main   */
/*   线程(此时看门狗尚未启动)。本驱动改为直接寄存器操作 + 迭代超时,        */
/*   任一步超时立即降级/禁用 RTC, 绝不允许阻塞系统启动。                   */
/*************************************************************************/

#define RTC_BKP_INIT_MAGIC  0x5254U     /* 'R''T' */
#define RTC_BKP_INIT_REG    BKP_DATA_4
#define RTC_BKP_SRC_REG     BKP_DATA_5  /* 1=LXTAL(32768) 2=IRC40K(40000) */

#define RTC_SRC_LXTAL       1U
#define RTC_SRC_IRC40K      2U

#define RTC_WAIT_LOOPS      200000U     /* 寄存器等待上限(约几十 ms) */

static rt_bool_t s_rtc_ok = RT_FALSE;
static uint32_t  s_prescaler = 32767U;

/* 带超时等待 RTC_CTL 某位等于期望值 */
static rt_bool_t rtc_wait_bit(uint32_t bit, rt_bool_t want_set)
{
    uint32_t n = RTC_WAIT_LOOPS;

    while (1)
    {
        rt_bool_t is_set = ((RTC_CTL & bit) != 0U) ? RT_TRUE : RT_FALSE;

        if (is_set == want_set)
        {
            return RT_TRUE;
        }
        if (n-- == 0U)
        {
            return RT_FALSE;
        }
    }
}

/* 配置预分频并写入计数器(带超时的配置模式), 返回是否成功 */
static rt_bool_t rtc_program(uint32_t prescaler, uint32_t counter)
{
    if (rtc_wait_bit(RTC_CTL_LWOFF, RT_TRUE) != RT_TRUE)
    {
        return RT_FALSE;
    }

    RTC_CTL |= RTC_CTL_CMF;                     /* 进入配置模式 */
    if (rtc_wait_bit(RTC_CTL_LWOFF, RT_TRUE) != RT_TRUE)
    {
        RTC_CTL &= ~RTC_CTL_CMF;
        return RT_FALSE;
    }

    RTC_PSCH = (uint16_t)((prescaler >> 16) & 0x0FU);
    RTC_PSCL = (uint16_t)(prescaler & 0xFFFFU);
    RTC_CNTH = (uint16_t)(counter >> 16);
    RTC_CNTL = (uint16_t)(counter & 0xFFFFU);

    RTC_CTL &= ~RTC_CTL_CMF;                    /* 退出配置模式 */
    return (rtc_wait_bit(RTC_CTL_LWOFF, RT_TRUE) == RT_TRUE) ? RT_TRUE : RT_FALSE;
}

/* 选择 RTC 时钟源并使能, 等寄存器同步(带超时) */
static rt_bool_t rtc_start_with_source(uint32_t src)
{
    if (src == RTC_SRC_LXTAL)
    {
        rcu_rtc_clock_config(RCU_RTCSRC_LXTAL);
    }
    else
    {
        rcu_rtc_clock_config(RCU_RTCSRC_IRC40K);
    }
    rcu_periph_clock_enable(RCU_RTC);

    return (rtc_wait_bit(RTC_CTL_RSYNF, RT_TRUE) == RT_TRUE) ? RT_TRUE : RT_FALSE;
}

/* 复位后恢复: RTC 在备份域继续走, 但时钟源振荡器使能位可能已复位
 *   - IRC40K 使能位在 RCU_CTL(普通电源域), 复位必清零;
 *   - LXTAL 使能位在备份域, 通常保留, 但晶振不稳时也可能失效。
 * 所以必须按记录的时钟源重新打开振荡器, 再重新同步 APB 域。
 * RSYNF 异常时退化为 RTC_DIVL 是否变化(时钟是否真的在驱动)。 */
static rt_bool_t rtc_resume_sync(uint32_t src)
{
    uint32_t n = RTC_WAIT_LOOPS;
    uint32_t c1;
    uint32_t c2;

    if (src == RTC_SRC_IRC40K)
    {
        rcu_osci_on(RCU_IRC40K);
        if (rcu_osci_stab_wait(RCU_IRC40K) != SUCCESS)
        {
            return RT_FALSE;
        }
    }
    else
    {
        rcu_osci_on(RCU_LXTAL);
        if (rcu_osci_stab_wait(RCU_LXTAL) != SUCCESS)
        {
            return RT_FALSE;
        }
    }

    RCU_BDCTL |= RCU_BDCTL_RTCEN;           /* 掉电域使能位, 幂等重写 */
    rcu_periph_clock_enable(RCU_RTC);

    RTC_CTL &= ~RTC_CTL_RSYNF;              /* 清同步标志后重新等置位 */
    while (((RTC_CTL & RTC_CTL_RSYNF) == 0U) && (n-- != 0U))
    {
    }
    if ((RTC_CTL & RTC_CTL_RSYNF) != 0U)
    {
        return RT_TRUE;
    }

    /* 兜底: 读预分频余数寄存器 RTC_DIVL(RTC 时钟域, 每 ~25us 变化一次),
     * 两次读数不同说明 RTC 时钟仍在驱动, 计数器正常只是 RSYNF 标志异常 */
    c1 = RTC_DIVL;
    rt_thread_mdelay(2);
    c2 = RTC_DIVL;

    return (c1 != c2) ? RT_TRUE : RT_FALSE;
}

ret_code_t RTC_Init(void)
{
    uint32_t  src;
    uint32_t  prescaler;
    rt_bool_t ok = RT_FALSE;

    rcu_periph_clock_enable(RCU_PMU);
    rcu_periph_clock_enable(RCU_BKPI);
    pmu_backup_write_enable();

    if (bkp_read_data(RTC_BKP_INIT_REG) == RTC_BKP_INIT_MAGIC)
    {
        /* 备份域未掉电: RTC 一直在走, 时钟源已固化, 只需重新同步 */
        src = bkp_read_data(RTC_BKP_SRC_REG);
        s_prescaler = (src == RTC_SRC_LXTAL) ? 32767U : 39999U;

        if (rtc_resume_sync(src) == RT_TRUE)
        {
            s_rtc_ok = RT_TRUE;
            LOG_I("rtc resumed src=%s unix=%u",
                  (src == RTC_SRC_LXTAL) ? "lxtal" : "irc40k",
                  (unsigned)RTC_GetUnix());
            return RET_OK;
        }

        /* RTC 时钟已丢失(振荡器未恢复/晶振不稳): 备份域复位后重建,
         * 时间从 0 起, 由主站/云端重新校时 */
        LOG_W("rtc clock lost on resume, rebuild with irc40k (time reset)");
        s_rtc_ok = RT_FALSE;
        ok = RT_FALSE;
        goto rebuild_irc40k;
    }

    /* 首次上电(备份域已掉电): 优先 LXTAL, 失败/超时降级 IRC40K */
    rcu_osci_on(RCU_LXTAL);
    if (rcu_osci_stab_wait(RCU_LXTAL) == SUCCESS)
    {
        src = RTC_SRC_LXTAL;
        prescaler = 32767U;                     /* 32.768kHz / 32768 = 1Hz */
        if ((rtc_start_with_source(src) == RT_TRUE) &&
            (rtc_program(prescaler, 0U) == RT_TRUE))
        {
            ok = RT_TRUE;
        }
        else
        {
            LOG_W("lxtal rtc sync/program timeout, retry with irc40k");
        }
    }
    else
    {
        LOG_W("lxtal not stable (crystal missing?), try irc40k");
    }

rebuild_irc40k:
    if (ok != RT_TRUE)
    {
        /* 改 RTC 时钟源必须先复位备份域(BKP/RTC 全清) */
        RCU_BDCTL |= RCU_BDCTL_BKPRST;
        RCU_BDCTL &= ~RCU_BDCTL_BKPRST;
        pmu_backup_write_enable();

        rcu_osci_on(RCU_IRC40K);
        if (rcu_osci_stab_wait(RCU_IRC40K) != SUCCESS)
        {
            LOG_E("irc40k not stable, rtc disabled");
            return RET_ERR_HARDWARE;
        }

        src = RTC_SRC_IRC40K;
        prescaler = 39999U;                     /* 40kHz / 40000 = 1Hz */
        if ((rtc_start_with_source(src) == RT_TRUE) &&
            (rtc_program(prescaler, 0U) == RT_TRUE))
        {
            ok = RT_TRUE;
        }
    }

    if (ok != RT_TRUE)
    {
        LOG_E("rtc register wait timeout, rtc disabled (system continues)");
        return RET_ERR_HARDWARE;
    }

    s_prescaler = prescaler;
    s_rtc_ok = RT_TRUE;
    bkp_write_data(RTC_BKP_SRC_REG, (uint16_t)src);
    bkp_write_data(RTC_BKP_INIT_REG, RTC_BKP_INIT_MAGIC);

    LOG_I("rtc ready src=%s, counter starts at 0 (set via `date`)",
          (src == RTC_SRC_LXTAL) ? "lxtal" : "irc40k");
    return RET_OK;
}

uint32_t RTC_GetUnix(void)
{
    if (s_rtc_ok != RT_TRUE)
    {
        return 0U;
    }
    return ((uint32_t)RTC_CNTH << 16) | (uint32_t)RTC_CNTL;
}

ret_code_t RTC_SetUnix(uint32_t sec)
{
    if (s_rtc_ok != RT_TRUE)
    {
        return RET_ERR_HARDWARE;
    }

    if (rtc_program(s_prescaler, sec) != RT_TRUE)
    {
        LOG_E("rtc set timeout");
        return RET_ERR_TIMEOUT;
    }

    LOG_I("rtc set to unix=%u", (unsigned)sec);
    return RET_OK;
}
