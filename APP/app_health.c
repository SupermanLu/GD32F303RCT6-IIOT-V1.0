#define BSP_LOG_TAG             "app.health"
#include "app_health.h"

/*************************************************************************/
/* app_health.c —— 任务心跳 + 看门狗喂狗 + 复位/故障黑匣子                  */
/*                                                                       */
/* 设计要点:                                                              */
/*   1. 心跳用 32 位位图(写操作原子), 任务写、监控线程读并清零, 无需锁      */
/*   2. 必需位: 传感器/Modbus/WiFi/控制/规则/显示; CAN 任务可选(模块坏时    */
/*      不影响系统), 只记录不要求                                            */
/*   3. 任一必需任务僵死 -> 监控线程不再喂狗 -> FWDGT 4s 复位, 重启后从      */
/*      EEPROM/BKP 读到看门狗复位原因与故障码                               */
/*   4. HardFault: 通过 rt_hw_exception_install 注册钩子, 先把故障码+PC     */
/*      写入 BKP 备份域(VBAT 保持), 再交回默认处理(打印现场后 while(1)),    */
/*      最终由看门狗复位, 形成闭环                                          */
/*************************************************************************/

#include <rtthread.h>
#include <finsh.h>
#include "bsp_wdt.h"
#include "bsp_at24c.h"

/* EEPROM 诊断记录: 偏移 0x40(避开配置 A/B 槽 0x00/0x20), 共 10 字节 */
#define HEALTH_DIAG_EEPROM_ADDR 0x0040U
#define HEALTH_DIAG_MAGIC       0x4844U     /* 'H''D' */
#define HEALTH_DIAG_VERSION     1U
#define HEALTH_DIAG_LEN         10U

#define HEALTH_MONITOR_PRIO     9
#define HEALTH_MONITOR_STACK    512
#define HEALTH_MONITOR_PERIOD_MS 500
#define HEALTH_WDT_TIMEOUT_MS   4000        /* 看门狗超时: 覆盖 DS18B20 750ms 等长阻塞 */
#define HEALTH_GRACE_MS         2000        /* 心跳宽限期: 任务偶尔阻塞(长采集/刷屏)不算故障 */

/* 不计 CAN: 收发器模块损坏时任务可能提前返回, 不应触发整机复位 */
#define HEALTH_REQUIRED_BITS    (HEALTH_BIT_SENSOR | HEALTH_BIT_MODBUS | HEALTH_BIT_WIFI | \
                                 HEALTH_BIT_CTRL   | HEALTH_BIT_RULE   | HEALTH_BIT_DISPLAY)

extern void rt_hw_exception_install(rt_err_t (*exception_handle)(void *context));

static volatile uint32_t s_alive = 0;
static uint16_t s_boot_count = 0;
static uint8_t  s_last_reset = WDT_RST_POWER_ON;
static uint8_t  s_last_fault = WDT_FAULT_NONE;
static uint32_t s_fault_pc   = 0;
static volatile uint8_t s_test_hang = 0;    /* FinSH 看门狗自测: 1=暂停喂狗 */

/* CRC16: 多项式 0xA001(与 Modbus/ESP 帧/配置记录同算法) */
static uint16_t health_crc16(const uint8_t *buf, uint16_t len)
{
    uint16_t crc = 0xFFFFU;
    uint16_t i;
    uint8_t  bit;

    for (i = 0; i < len; i++)
    {
        crc ^= buf[i];
        for (bit = 0; bit < 8U; bit++)
        {
            crc = (crc & 0x0001U) ? (uint16_t)((crc >> 1) ^ 0xA001U) : (uint16_t)(crc >> 1);
        }
    }
    return crc;
}

/* 诊断记录打包: [0-1]魔数 [2]版本 [3-4]启动次数 [5]复位原因 [6]故障码 [7]保留 [8-9]CRC */
static void health_diag_pack(uint8_t *buf)
{
    uint16_t crc;

    buf[0] = (uint8_t)(HEALTH_DIAG_MAGIC & 0xFFU);
    buf[1] = (uint8_t)(HEALTH_DIAG_MAGIC >> 8);
    buf[2] = HEALTH_DIAG_VERSION;
    buf[3] = (uint8_t)(s_boot_count & 0xFFU);
    buf[4] = (uint8_t)(s_boot_count >> 8);
    buf[5] = s_last_reset;
    buf[6] = s_last_fault;
    buf[7] = 0U;
    crc = health_crc16(buf, 8U);
    buf[8] = (uint8_t)(crc & 0xFFU);
    buf[9] = (uint8_t)(crc >> 8);
}

static rt_bool_t health_diag_unpack(const uint8_t *buf)
{
    uint16_t magic;
    uint16_t crc_recv;

    magic = (uint16_t)((uint16_t)buf[0] | ((uint16_t)buf[1] << 8));
    crc_recv = (uint16_t)((uint16_t)buf[8] | ((uint16_t)buf[9] << 8));
    if ((magic != HEALTH_DIAG_MAGIC) || (buf[2] != HEALTH_DIAG_VERSION) ||
        (crc_recv != health_crc16(buf, 8U)))
    {
        return RT_FALSE;
    }

    s_boot_count = (uint16_t)((uint16_t)buf[3] | ((uint16_t)buf[4] << 8));
    return RT_TRUE;
}

/* 复位原因名字(日志用, 纯 ASCII 防终端乱码) */
static const char *health_reset_name(uint8_t cause)
{
    switch (cause)
    {
    case WDT_RST_POWER_ON:  return "power-on";
    case WDT_RST_WATCHDOG:  return "watchdog";
    case WDT_RST_PIN:       return "reset-pin";
    case WDT_RST_SOFTWARE:  return "software";
    default:                return "other";
    }
}

/* 异常钩子: 记录故障码 + PC 到备份域, 随后交回 RT-Thread 默认处理(打印后 while(1)) */
static rt_err_t health_exception_hook(void *context)
{
    uint32_t pc = 0;

    /* context 指向 exception_stack_frame(r0,r1,r2,r3,r12,lr,pc,psr), pc 为第 7 个字段 */
    if (context != RT_NULL)
    {
        pc = ((uint32_t *)context)[6];
    }
    WDT_FaultRecordWrite(WDT_FAULT_HARDFAULT, pc);
    return -RT_ERROR;
}

/* 监控线程: 心跳齐全才喂狗; 短暂缺失走宽限期, 持续缺失才停喂 */
static void health_monitor_entry(void *parameter)
{
    uint8_t   missing_logged = 0;
    rt_tick_t missing_since  = 0;
    rt_tick_t now;

    (void)parameter;

    while (1)
    {
        if (s_test_hang != 0U)
        {
            /* 看门狗自测: 故意不喂狗, 触发 FWDGT 复位 */
            rt_thread_mdelay(HEALTH_MONITOR_PERIOD_MS);
            continue;
        }

        if ((s_alive & HEALTH_REQUIRED_BITS) == HEALTH_REQUIRED_BITS)
        {
            s_alive = 0;
            missing_logged = 0;
            missing_since  = 0;
            WDT_Feed();
        }
        else
        {
            now = rt_tick_get();
            if (missing_since == 0)
            {
                missing_since = now;        /* 开始计时(忽略瞬时抖动) */
                WDT_Feed();
            }
            else if ((now - missing_since) >= rt_tick_from_millisecond(HEALTH_GRACE_MS))
            {
                if (missing_logged == 0U)
                {
                    missing_logged = 1U;
                    /* 只打一次, 避免堵串口; 之后停止喂狗, 约 4s 后看门狗复位 */
                    LOG_E("heartbeat missing: alive=0x%02X required=0x%02X -> stop feeding",
                          (unsigned)s_alive, (unsigned)HEALTH_REQUIRED_BITS);
                }
                /* 超过宽限期: 不喂狗 */
            }
            else
            {
                WDT_Feed();                 /* 宽限期内: 继续喂, 防止误复位 */
            }
        }

        rt_thread_mdelay(HEALTH_MONITOR_PERIOD_MS);
    }
}

void Health_Heartbeat(uint32_t bit)
{
    s_alive |= bit;
}

ret_code_t App_HealthInit(void)
{
    uint8_t    buf[HEALTH_DIAG_LEN];
    rt_thread_t tid;
    ret_code_t ret;

    /* 1. 读上次诊断记录(启动次数), 无记录用默认值 */
    (void)AT24C_Init();
    if ((AT24C_Read(HEALTH_DIAG_EEPROM_ADDR, buf, HEALTH_DIAG_LEN) == RET_OK) &&
        (health_diag_unpack(buf) == RT_TRUE))
    {
        /* 启动次数已恢复 */
    }
    else
    {
        s_boot_count = 0U;
        LOG_W("diag record invalid, start boot count from 0");
    }

    /* 2. 读复位原因 + 备份域故障记录, 并清除故障记录 */
    s_last_reset = WDT_GetResetCause();
    s_last_fault = WDT_FaultRecordRead(&s_fault_pc);
    WDT_FaultRecordClear();

    s_boot_count++;
    LOG_I("reset=%s(%u) boot=%u last_fault=%u pc=0x%08X",
          health_reset_name(s_last_reset), s_last_reset, s_boot_count,
          s_last_fault, (unsigned)s_fault_pc);

    /* 3. 启动次数回写 EEPROM */
    health_diag_pack(buf);
    ret = AT24C_Write(HEALTH_DIAG_EEPROM_ADDR, buf, HEALTH_DIAG_LEN);
    if (ret != RET_OK)
    {
        LOG_W("diag record write failed (ret=%d)", (int)ret);
    }

    /* 4. 安装异常钩子(HardFault 落盘到备份域) */
    rt_hw_exception_install(health_exception_hook);

    /* 5. 启动监控线程 */
    tid = rt_thread_create("app_health", health_monitor_entry, RT_NULL,
                           HEALTH_MONITOR_STACK, HEALTH_MONITOR_PRIO, 20);
    if (tid == RT_NULL)
    {
        LOG_E("create health thread failed");
        return RET_ERR_HARDWARE;
    }
    rt_thread_startup(tid);

    /* 6. 最后启动看门狗: 此时所有必需任务已创建并开始心跳 */
    WDT_Init(HEALTH_WDT_TIMEOUT_MS);

    LOG_I("health monitor ready (required=0x%02X)", (unsigned)HEALTH_REQUIRED_BITS);
    return RET_OK;
}

uint16_t Health_GetBootCount(void)
{
    return s_boot_count;
}

uint8_t Health_GetLastReset(void)
{
    return s_last_reset;
}

uint8_t Health_GetLastFault(void)
{
    return s_last_fault;
}

uint32_t Health_GetLastFaultPc(void)
{
    return s_fault_pc;
}

/*-----------------------------------------------------------------------*/
/* FinSH 命令: health [hang]                                               */
/*   health       打印启动次数/复位原因/故障码/当前心跳位图                 */
/*   health hang  停止喂狗 8s, 用于验证看门狗复位链路(约 4s 后复位)        */
/*-----------------------------------------------------------------------*/
static int cmd_health(int argc, char **argv)
{
    rt_kprintf("boot=%u last_reset=%u last_fault=%u pc=0x%08X alive=0x%02X\n",
               s_boot_count, s_last_reset, s_last_fault, (unsigned)s_fault_pc,
               (unsigned)s_alive);

    if ((argc >= 2) && (argv[1][0] == 'h'))
    {
        rt_kprintf("wdt self-test: stop feeding 8s, expect reset in ~4s...\n");
        s_test_hang = 1U;
        rt_thread_mdelay(8000);             /* 正常不会返回: 4s 后被看门狗复位 */
        s_test_hang = 0U;
        rt_kprintf("wdt self-test: NOT reset?! check fwdgt config\n");
    }
    return 0;
}

MSH_CMD_EXPORT_ALIAS(cmd_health, health, "system health / wdt self-test(hang)");
