#define BSP_LOG_TAG "bsp.wdt"
#include "bsp_wdt.h"
#include "board_config.h"

/*************************************************************************/
/* bsp_wdt.c —— FWDGT 看门狗 + 复位原因 + BKP 故障黑匣子                    */
/*                                                                       */
/* 时序换算: IRC40K=40kHz, 分频 64 -> 计数频率 625Hz, 1 计数 = 1.6ms       */
/*   timeout_ms -> reload = timeout_ms * 625 / 1000                        */
/*                                                                       */
/* 注意: FWDGT 一旦使能无法关闭, 所以 WDT_Init 必须放在所有关键任务创建     */
/*       之后(见 app_health.c), 且喂狗窗口要覆盖最长的阻塞操作(DS18B20      */
/*       转换 750ms / EEPROM 写周期 ~10ms 等)。                            */
/*************************************************************************/

#define WDT_BKP_MAGIC   0x5744U     /* 'W''D': 故障记录有效标志 */

/* 打开备份域(BKP)写访问: PMU/BKPI 时钟 + 解除备份域写保护 */
static void wdt_backup_access_enable(void)
{
    rcu_periph_clock_enable(RCU_PMU);
    rcu_periph_clock_enable(RCU_BKPI);
    pmu_backup_write_enable();
}

void WDT_Init(uint32_t timeout_ms)
{
    uint32_t reload;

    if (timeout_ms == 0)
    {
        timeout_ms = 4000;
    }

    reload = (uint32_t)(((uint64_t)timeout_ms * 625U) / 1000U);
    if (reload == 0)
    {
        reload = 1U;
    }
    if (reload > 0x0FFFU)                   /* FWDGT 计数 12 位 */
    {
        reload = 0x0FFFU;
    }

    rcu_osci_on(RCU_IRC40K);
    (void)rcu_osci_stab_wait(RCU_IRC40K);

    fwdgt_write_enable();
    (void)fwdgt_config((uint16_t)reload, FWDGT_PSC_DIV64);
    fwdgt_counter_reload();
    fwdgt_enable();

    LOG_I("fwdgt started: request=%ums reload=%u (1.6ms/tick)", timeout_ms, reload);
}

void WDT_Feed(void)
{
    fwdgt_counter_reload();
}

/* OTA 安装收尾: 软件复位, 复位原因会被 RCU 记为 SWRST */
void BSP_ResetMcu(void)
{
    LOG_I("mcu reset requested");
    __disable_irq();
    NVIC_SystemReset();
}

uint8_t WDT_GetResetCause(void)
{
    uint8_t cause = WDT_RST_OTHER;

    if (rcu_flag_get(RCU_FLAG_FWDGTRST) != RESET)
    {
        cause = WDT_RST_WATCHDOG;
    }
    else if (rcu_flag_get(RCU_FLAG_EPRST) != RESET)
    {
        cause = WDT_RST_PIN;
    }
    else if (rcu_flag_get(RCU_FLAG_SWRST) != RESET)
    {
        cause = WDT_RST_SOFTWARE;
    }
    else if (rcu_flag_get(RCU_FLAG_PORRST) != RESET)
    {
        cause = WDT_RST_POWER_ON;
    }

    rcu_all_reset_flag_clear();
    return cause;
}

/* 备份域故障记录(可在异常处理中直接调用, 只用寄存器操作) */
void WDT_FaultRecordWrite(uint8_t code, uint32_t pc)
{
    wdt_backup_access_enable();
    bkp_write_data(BKP_DATA_0, WDT_BKP_MAGIC);
    bkp_write_data(BKP_DATA_1, (uint16_t)code);
    bkp_write_data(BKP_DATA_2, (uint16_t)(pc & 0xFFFFU));
    bkp_write_data(BKP_DATA_3, (uint16_t)(pc >> 16));
}

uint8_t WDT_FaultRecordRead(uint32_t *pc)
{
    uint8_t code;

    wdt_backup_access_enable();
    if (bkp_read_data(BKP_DATA_0) != WDT_BKP_MAGIC)
    {
        if (pc != RT_NULL)
        {
            *pc = 0U;
        }
        return WDT_FAULT_NONE;
    }

    if (pc != RT_NULL)
    {
        *pc = ((uint32_t)bkp_read_data(BKP_DATA_3) << 16) |
              (uint32_t)bkp_read_data(BKP_DATA_2);
    }
    code = (uint8_t)bkp_read_data(BKP_DATA_1);
    return code;
}

void WDT_FaultRecordClear(void)
{
    wdt_backup_access_enable();
    bkp_write_data(BKP_DATA_0, 0U);
}
