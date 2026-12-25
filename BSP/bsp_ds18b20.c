/*************************************************************************/
/* bsp_ds18b20.c —— DS18B20 单总线温度传感器 BSP 驱动 (DQ = PC9)          */
/*                                                                       */
/* 单总线时序关键参数(DS18B20 手册, 勿随意改动):                         */
/*   写1: 拉低 1~15µs 后释放, 总时隙 60~120µs(靠外部上拉拉回高)           */
/*   写0: 拉低 60~120µs 后释放                                          */
/*   读 : 拉低 ≥1µs 后释放, 须在 15µs 内采样, 总时隙 ≥60µs               */
/*   复位: 拉低 480~960µs -> 释放 -> 15~60µs 内从机拉低应答(60~240µs)     */
/*                                                                       */
/* RTOS 约束:                                                            */
/*   1. 微秒延时用 DWT->CYCCNT(静态 delay_us), 不用 SYSTEM/delay.c 的     */
/*      delay_us(重配 SysTick 会导致 RT-Thread 停摆), 也不用空循环。      */
/*   2. 毫秒延时用 rt_thread_mdelay(), 让出 CPU。                         */
/*   3. 仅"复位应答采样窗口(约 75µs)"与"单个读写位时隙(≤75µs)"进临界区,   */
/*      480µs 复位脉冲与 800ms 转换等待绝不进临界区。                     */
/*************************************************************************/

#define BSP_LOG_TAG             "bsp.ds18b20"

#include "bsp_ds18b20.h"
#include "board_config.h"
#include <rthw.h>               /* rt_hw_interrupt_disable/enable: 位时隙短临界区 */

/* 一次转换的等待时间: 12 位精度典型 750ms, 留裕量取 800ms */
#define DS18B20_CONV_MS             800

/* 单总线命令 */
#define DS18B20_CMD_SKIP_ROM        0xCC    /* 跳过 ROM(总线上只有 1 个器件) */
#define DS18B20_CMD_CONVERT         0x44    /* 启动温度转换 */
#define DS18B20_CMD_READ_SCRATCH    0xBE    /* 读暂存器 */

/* Mock 模式下 ReadTemp 固定输出的仿真温度(0.1℃): 253 = 25.3℃ */
#define DS18B20_MOCK_TEMP           253

/*=======================================================================*/
/* DQ 引脚操作宏 (引脚全部来自 board_config.h 的 BSP_ 宏, 无字面量)       */
/* 开漏输出 + 直接读输入寄存器: 输入施密特触发器始终挂在引脚上,          */
/* 写 1 = 释放总线(靠外部上拉变高), 写 0 = 拉低, 读时无需切换 GPIO 模式   */
/*=======================================================================*/
#define DQ_LOW()        gpio_bit_reset(BSP_DS18B20_GPIO, BSP_DS18B20_PIN)
#define DQ_HIGH()       gpio_bit_set(BSP_DS18B20_GPIO, BSP_DS18B20_PIN)
#define DQ_READ()       (gpio_input_bit_get(BSP_DS18B20_GPIO, BSP_DS18B20_PIN) != RESET ? 1 : 0)

#if !BSP_MOCK_ENABLE
/*-----------------------------------------------------------------------*/
/* 微秒延时: DWT 循环计数器                                               */
/* SystemCoreClock = 120MHz, 1µs = 120 周期; 无符号差值比较, 计数溢出回绕 */
/* 依然正确。timeout 仅用于防止 DWT 未使能时死等(正常路径由 CYCCNT 先退出) */
/*-----------------------------------------------------------------------*/
static void delay_us(uint32_t us)
{
    uint32_t start = DWT->CYCCNT;
    uint32_t ticks = us * (SystemCoreClock / 1000000U);
    uint32_t timeout = ticks * 2U + 1000U;

    while ((DWT->CYCCNT - start) < ticks)
    {
        if (--timeout == 0U)
        {
            break;      /* DWT 未使能等异常情况: 退出死等 */
        }
    }
}

/*-----------------------------------------------------------------------*/
/* 启动 DWT 循环计数器(只需一次)                                         */
/*-----------------------------------------------------------------------*/
static void ds18b20_dwt_init(void)
{
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;     /* 使能 DWT/调试跟踪 */
    DWT->CYCCNT = 0;                                    /* 计数器清零 */
    DWT->CTRL  |= DWT_CTRL_CYCCNTENA_Msk;               /* 启动循环计数 */
}

/*-----------------------------------------------------------------------*/
/* 复位时序: 拉低 480µs -> 释放 -> 70µs 后采样应答 -> 等待恢复             */
/* 返回: 1 = 从机有应答, 0 = 无应答(未接传感器/接线错误)                  */
/*-----------------------------------------------------------------------*/
static uint8_t ds18b20_reset(void)
{
    uint8_t ack = 0;
    rt_base_t level;

    /* 1. 复位脉冲: 拉低 480µs(手册 480~960µs)。
     *    此段只延时, 被中断打断只会把低电平拉得更长, 从机仍在复位态, 无害,
     *    因此不进临界区 */
    DQ_LOW();
    delay_us(480);

    /* 2. 释放总线 -> 70µs 后采样应答: 从机在释放后 15~60µs 内拉低应答,
     *    采样点必须落在应答脉冲内, 属时序敏感窗口, 临界区约 75µs */
    level = rt_hw_interrupt_disable();
    DQ_HIGH();
    delay_us(70);
    if (DQ_READ() == 0)
    {
        ack = 1;        /* 从机拉低 = 有应答 */
    }
    rt_hw_interrupt_enable(level);

    /* 3. 等待应答脉冲结束 + 恢复时间(tRSTH ≥480µs), 无时序敏感性, 不进临界区 */
    delay_us(400);

    return ack;
}

/*-----------------------------------------------------------------------*/
/* 写 1 个位(低位先发由 ds18b20_write_byte 保证)                          */
/*   bit=1: 拉低 1~15µs 后释放, 总时隙 60~120µs                          */
/*   bit=0: 拉低 60~120µs 后释放                                        */
/*-----------------------------------------------------------------------*/
static void ds18b20_write_bit(uint8_t bit)
{
    rt_base_t level = rt_hw_interrupt_disable();    /* 单个位时隙, 约 70µs */

    if (bit)
    {
        /* 写1: 拉低 10µs(手册 1~15µs)后释放, 靠外部上拉拉回高, 再补满时隙 */
        DQ_LOW();
        delay_us(10);
        DQ_HIGH();
        delay_us(55);           /* 总时隙约 65µs */
    }
    else
    {
        /* 写0: 拉低 70µs(手册 60~120µs)后释放 */
        DQ_LOW();
        delay_us(70);
        DQ_HIGH();
        delay_us(5);            /* 恢复时间 tREC ≥1µs */
    }

    rt_hw_interrupt_enable(level);
}

/*-----------------------------------------------------------------------*/
/* 读 1 个位: 拉低 ≥1µs 后释放, 15µs 内采样                              */
/*-----------------------------------------------------------------------*/
static uint8_t ds18b20_read_bit(void)
{
    uint8_t bit;
    rt_base_t level = rt_hw_interrupt_disable();    /* 单个位时隙, 约 65µs */

    DQ_LOW();
    delay_us(2);                /* 拉低 ≥1µs 启动读时隙 */
    DQ_HIGH();
    delay_us(8);                /* 释放后约 10µs 采样, 落在 15µs 窗口内 */
    bit = (uint8_t)DQ_READ();
    delay_us(50);               /* 补满时隙(≥60µs) */

    rt_hw_interrupt_enable(level);

    return bit;
}

/*-----------------------------------------------------------------------*/
/* 写 1 字节, 低位先发                                                   */
/*-----------------------------------------------------------------------*/
static void ds18b20_write_byte(uint8_t dat)
{
    uint8_t i;

    for (i = 0; i < 8; i++)
    {
        ds18b20_write_bit(dat & 0x01);
        dat >>= 1;
    }
}

/*-----------------------------------------------------------------------*/
/* 读 1 字节, 低位先收                                                   */
/*-----------------------------------------------------------------------*/
static uint8_t ds18b20_read_byte(void)
{
    uint8_t i;
    uint8_t dat = 0;

    for (i = 0; i < 8; i++)
    {
        dat >>= 1;
        if (ds18b20_read_bit())
        {
            dat |= 0x80;        /* 先收到的位最终移到最低位 */
        }
    }

    return dat;
}
#endif /* !BSP_MOCK_ENABLE */

/*=======================================================================*/
/* 初始化: DWT 微秒延时基准 + DQ 引脚(开漏输出, 空闲态释放为高)           */
/*=======================================================================*/
ret_code_t DS18B20_Init(void)
{
#if BSP_MOCK_ENABLE
    LOG_W("MOCK 模式: 不访问硬件, ReadTemp 返回仿真值 %d", DS18B20_MOCK_TEMP);
    return RET_OK;
#else
    /* 1. 启动 DWT 微秒延时基准 */
    ds18b20_dwt_init();

    /* 2. DQ 引脚: 开漏输出。先写 1 再配模式, 避免配置瞬间误拉低触发复位 */
    rcu_periph_clock_enable(BSP_DS18B20_CLK);
    DQ_HIGH();
    gpio_init(BSP_DS18B20_GPIO, GPIO_MODE_OUT_OD, GPIO_OSPEED_50MHZ, BSP_DS18B20_PIN);

    LOG_I("DS18B20 初始化完成 (DQ=PC9)");
    return RET_OK;
#endif
}

#if BSP_MOCK_ENABLE
/* Mock 实现: 固定输出仿真温度, 便于无硬件时调业务逻辑 */
ret_code_t DS18B20_ReadTemp(int16_t *temp_0p1)
{
    if (temp_0p1 == RT_NULL)
    {
        LOG_E("ReadTemp: temp_0p1 为空指针");
        return RET_ERR_PARAM;
    }

    *temp_0p1 = DS18B20_MOCK_TEMP;
    LOG_D("MOCK 温度 = %d (0.1℃)", DS18B20_MOCK_TEMP);
    return RET_OK;
}
#else
/*=======================================================================*/
/* 完整读一次温度:                                                        */
/*   复位 -> 跳过ROM(0xCC) -> 转换(0x44) -> 等待 800ms                   */
/*   -> 复位 -> 跳过ROM -> 读暂存器(0xBE) -> 前 2 字节合成温度            */
/* 输出: 0.1℃ 有符号整数(如 253 表示 25.3℃)                              */
/*=======================================================================*/
ret_code_t DS18B20_ReadTemp(int16_t *temp_0p1)
{
    uint8_t tl, th;
    int16_t raw;
    int32_t temp;

    if (temp_0p1 == RT_NULL)
    {
        LOG_E("ReadTemp: temp_0p1 为空指针");
        return RET_ERR_PARAM;
    }

    /* 1. 复位 + 跳过 ROM + 启动转换 */
    if (ds18b20_reset() == 0)
    {
        LOG_E("ReadTemp: 复位无应答(传感器未接/接线错误)");
        return RET_ERR_TIMEOUT;
    }
    ds18b20_write_byte(DS18B20_CMD_SKIP_ROM);   /* 总线上只有 1 个器件 */
    ds18b20_write_byte(DS18B20_CMD_CONVERT);    /* 启动转换 */

    /* 2. 等待转换完成: 12 位精度典型 750ms, 等 800ms。
     *    用 rt_thread_mdelay 让出 CPU, 不关中断, 不影响系统 tick */
    rt_thread_mdelay(DS18B20_CONV_MS);

    /* 3. 复位 + 跳过 ROM + 读暂存器前 2 字节(LSB/MSB) */
    if (ds18b20_reset() == 0)
    {
        LOG_E("ReadTemp: 读暂存器复位无应答");
        return RET_ERR_TIMEOUT;
    }
    ds18b20_write_byte(DS18B20_CMD_SKIP_ROM);
    ds18b20_write_byte(DS18B20_CMD_READ_SCRATCH);
    tl = ds18b20_read_byte();
    th = ds18b20_read_byte();

    /* 4. 合成温度: 12 位分辨率, 0.0625℃/LSB, 最高位为符号位。
     *    换算成 0.1℃: temp = raw * 0.625 = raw * 5 / 8;
     *    先扩到 32 位再乘, 防止 int16 溢出 */
    raw  = (int16_t)(((uint16_t)th << 8) | tl);
    temp = (int32_t)raw * 5 / 8;

    *temp_0p1 = (int16_t)temp;
    LOG_D("温度 = %d (0.1℃)", (int)*temp_0p1);

    return RET_OK;
}
#endif /* BSP_MOCK_ENABLE */
