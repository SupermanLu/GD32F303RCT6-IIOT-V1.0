/*************************************************************************/
/* bsp_tm1650.c —— TM1650 数码管/按键扫描 BSP 驱动 (SCL=PC13, SDA=PB3)     */
/*                                                                       */
/* TM1650 是类 I2C 两线协议(START/STOP/应答), 但不是标准 I2C, GPIO 模拟: */
/*   写显示  : START -> 地址字节(0x68+2*pos) -> 段码 -> STOP             */
/*   系统命令: START -> 0x48 -> 参数字节 -> STOP                         */
/*             参数 = (亮度<<4)|0x01 开屏+亮度(亮度 1~8), 0x00 关屏       */
/*   读按键  : START -> 0x49 -> 读 1 字节 -> STOP                        */
/*             无按键读回 0x00, 按键值在低 4 位                          */
/*                                                                       */
/* 时序: TM1650 时钟上限约 250kHz, 5µs 级延时即可, 无需严格 100kHz;       */
/*       时钟被中断拉长只是变慢, 不会破坏通信, 因此位时序不进临界区。     */
/* 微秒延时用 DWT->CYCCNT(静态 delay_us), 不用 SYSTEM/delay.c。           */
/*************************************************************************/

#define BSP_LOG_TAG             "bsp.tm1650"

#include "bsp_tm1650.h"
#include "board_config.h"

/* 协议常量 */
#define TM1650_CMD_SYS              0x48    /* 系统命令地址 */
#define TM1650_CMD_KEY              0x49    /* 读按键命令地址 */
#define TM1650_DIG_BASE             0x68    /* 显示地址基址: 0x68 + 2*pos */

/* 类 I2C 位时序延时(µs) */
#define TM1650_BIT_DELAY_US         5

/* 显示数值范围(板上 4 位数码管, 负号占 1 位) */
#define TM1650_NUM_MAX              9999
#define TM1650_NUM_MIN              (-9999)

/* 数码管段码表(共阴, a=bit0 ... g=bit6, dp=bit7) */
static const uint8_t tm1650_seg_table[] = {
    0x3F, 0x06, 0x5B, 0x4F, 0x66, 0x6D, 0x7D, 0x07, 0x7F, 0x6F, /* 0~9 */
    0x40,                                                       /* 下标10: 负号 */
};
#define SEG_DIGIT(n)        tm1650_seg_table[(n)]
#define SEG_MINUS           tm1650_seg_table[10]
#define SEG_BLANK           0x00                                    /* 全灭 */

/* 诊断统计: 从机 NACK 次数 (时序/接线异常时激增) */
static uint32_t tm1650_nack_cnt = 0;

/*=======================================================================*/
/* SCL/SDA 引脚操作宏 (引脚全部来自 board_config.h 的 BSP_ 宏)            */
/* 两线开漏输出: 写 1 = 释放(靠外部上拉), 写 0 = 拉低                     */
/*=======================================================================*/
#define SCL_HIGH()      gpio_bit_set(BSP_TM1650_SCL_GPIO, BSP_TM1650_SCL_PIN)
#define SCL_LOW()       gpio_bit_reset(BSP_TM1650_SCL_GPIO, BSP_TM1650_SCL_PIN)
#define SDA_HIGH()      gpio_bit_set(BSP_TM1650_SDA_GPIO, BSP_TM1650_SDA_PIN)
#define SDA_LOW()       gpio_bit_reset(BSP_TM1650_SDA_GPIO, BSP_TM1650_SDA_PIN)
#define SDA_READ()      (gpio_input_bit_get(BSP_TM1650_SDA_GPIO, BSP_TM1650_SDA_PIN) != RESET ? 1 : 0)

/*-----------------------------------------------------------------------*/
/* 微秒延时: DWT 循环计数器                                               */
/* SystemCoreClock = 120MHz, 1µs = 120 周期; 无符号差值比较, 计数回绕正确 */
/* timeout 仅用于防止 DWT 未使能时死等(正常路径由 CYCCNT 先退出)          */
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
            break;
        }
    }
}

/*-----------------------------------------------------------------------*/
/* 启动 DWT 循环计数器(只需一次)                                         */
/*-----------------------------------------------------------------------*/
static void tm1650_dwt_init(void)
{
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;     /* 使能 DWT/调试跟踪 */
    DWT->CYCCNT = 0;
    DWT->CTRL  |= DWT_CTRL_CYCCNTENA_Msk;               /* 启动循环计数 */
}

/*-----------------------------------------------------------------------*/
/* 起始信号: SCL 高电平期间 SDA 下降沿                                    */
/*-----------------------------------------------------------------------*/
static void tm1650_start(void)
{
    SDA_HIGH();
    SCL_HIGH();
    delay_us(TM1650_BIT_DELAY_US);
    SDA_LOW();
    delay_us(TM1650_BIT_DELAY_US);
    SCL_LOW();
    delay_us(TM1650_BIT_DELAY_US);
}

/*-----------------------------------------------------------------------*/
/* 停止信号: SCL 高电平期间 SDA 上升沿                                    */
/*-----------------------------------------------------------------------*/
static void tm1650_stop(void)
{
    SDA_LOW();
    delay_us(TM1650_BIT_DELAY_US);
    SCL_HIGH();
    delay_us(TM1650_BIT_DELAY_US);
    SDA_HIGH();
    delay_us(TM1650_BIT_DELAY_US);
}

/*-----------------------------------------------------------------------*/
/* 写 1 字节(高位先发) + 第 9 个时钟读从机应答(低电平=ACK)                */
/*-----------------------------------------------------------------------*/
static void tm1650_write_byte(uint8_t dat)
{
    uint8_t i;
    uint8_t ack;

    for (i = 0; i < 8; i++)
    {
        if (dat & 0x80)
        {
            SDA_HIGH();
        }
        else
        {
            SDA_LOW();
        }
        dat <<= 1;
        delay_us(TM1650_BIT_DELAY_US);
        SCL_HIGH();             /* SCL 高电平期间数据有效 */
        delay_us(TM1650_BIT_DELAY_US);
        SCL_LOW();
        delay_us(TM1650_BIT_DELAY_US);
    }

    /* 第 9 个时钟: 释放 SDA 读从机应答
     * 推挽模式下若继续强推高, 会与 TM1650 的 ACK 拉低形成总线对抗,
     * 污染恢复时序 —— 实测导致紧随其后的数据字节采样错位(0xFF 读回 0xFD)。
     * 修复: ACK 期间把 SDA 临时切为浮空输入, 读完切回推挽。 */
    gpio_init(BSP_TM1650_SDA_GPIO, GPIO_MODE_IN_FLOATING, GPIO_OSPEED_50MHZ, BSP_TM1650_SDA_PIN);
    delay_us(TM1650_BIT_DELAY_US);
    SCL_HIGH();
    delay_us(TM1650_BIT_DELAY_US);
    ack = SDA_READ() ? 1 : 0;
    SCL_LOW();
    delay_us(TM1650_BIT_DELAY_US);
    /* 切回推挽并立即置高(空闲释放态); SCL 低电平期间 SDA 变化不影响采样 */
    gpio_init(BSP_TM1650_SDA_GPIO, GPIO_MODE_OUT_PP, GPIO_OSPEED_50MHZ, BSP_TM1650_SDA_PIN);
    SDA_HIGH();
    delay_us(TM1650_BIT_DELAY_US);

    if (ack)
    {
        tm1650_nack_cnt++;                              /* 诊断: NACK 计数 */
        LOG_D("从机 NACK (无应答)");
    }
}

/* 读取累计 NACK 次数 (诊断) */
uint32_t TM1650_GetNackCnt(void)
{
    return tm1650_nack_cnt;
}

/*-----------------------------------------------------------------------*/
/* 诊断: 4 个 GRID(0x68/0x6A/0x6C/0x6E) 全写全亮段码 + 开屏亮度 7         */
/*   用途: 实板确认数码管物理接在哪组 GRID —— 哪两位亮一目了然             */
/*-----------------------------------------------------------------------*/
ret_code_t TM1650_DiagAllGrids(void)
{
    uint8_t pos;

    TM1650_SetDisplay(1, 7);                    /* 开屏亮度 7(避开亮度 8 的参数越界嫌疑) */

    for (pos = 0; pos < 4; pos++)
    {
        tm1650_start();
        tm1650_write_byte((uint8_t)(TM1650_DIG_BASE + pos * 2));
        tm1650_write_byte(0xFF);                /* 8 段全亮 */
        tm1650_stop();
    }

    return RET_OK;
}

/*-----------------------------------------------------------------------*/
/* 读 1 字节(高位先收); 本驱动一次只读 1 字节, 第 9 个时钟主机 NACK 后 STOP */
/*-----------------------------------------------------------------------*/
static uint8_t tm1650_read_byte(void)
{
    uint8_t i;
    uint8_t dat = 0;

    /* SDA 切浮空输入, 交给从机驱动 (推挽强推高会与从机输出对抗, 读数全错) */
    gpio_init(BSP_TM1650_SDA_GPIO, GPIO_MODE_IN_FLOATING, GPIO_OSPEED_50MHZ, BSP_TM1650_SDA_PIN);
    for (i = 0; i < 8; i++)
    {
        dat <<= 1;
        SCL_HIGH();
        delay_us(TM1650_BIT_DELAY_US);
        if (SDA_READ())
        {
            dat |= 0x01;
        }
        SCL_LOW();
        delay_us(TM1650_BIT_DELAY_US);
    }

    /* 第 9 个时钟: 主机 NACK(释放 SDA=高), 随后 STOP */
    SDA_HIGH();     /* 输入模式下写 1 无驱动效果, SDA 保持从机/上拉状态 */
    delay_us(TM1650_BIT_DELAY_US);
    SCL_HIGH();
    delay_us(TM1650_BIT_DELAY_US);
    SCL_LOW();
    delay_us(TM1650_BIT_DELAY_US);
    /* 切回推挽 */
    gpio_init(BSP_TM1650_SDA_GPIO, GPIO_MODE_OUT_PP, GPIO_OSPEED_50MHZ, BSP_TM1650_SDA_PIN);
    SDA_HIGH();
    delay_us(TM1650_BIT_DELAY_US);

    return dat;
}

/*=======================================================================*/
/* 初始化: 关 JTAG(释放 PB3) + SCL/SDA GPIO + 默认关屏                   */
/*=======================================================================*/
ret_code_t TM1650_Init(void)
{
    /* 关键: PB3 = JTDO(JTAG 数据脚), 上电默认被 JTAG 外设占用, 不能当 GPIO!
     * 必须先开 AFIO(RCU_AF)时钟, 再关闭 JTAG、保留 SWD
     * (GPIO_SWJ_SWDPENABLE_REMAP), PB3 才能用作普通 IO(SDA)。
     * SWD 调试口 PA13/PA14 不受影响; 4 线 JTAG 调试会失效, 调试器须用 SWD。 */
    rcu_periph_clock_enable(RCU_AF);
    gpio_pin_remap_config(GPIO_SWJ_SWDPENABLE_REMAP, ENABLE);

    /* SCL/SDA 时钟 */
    rcu_periph_clock_enable(BSP_TM1650_SCL_CLK);
    rcu_periph_clock_enable(BSP_TM1650_SDA_CLK);

    /* 开漏输出依赖外部上拉电阻 —— 用户 PCB 的 TM1650 总线未画上拉,
     * 写 1 时线浮空导致数据位全部失效(全灭根因)。TM1650 为单主机总线,
     * 改推挽输出: 写 0/1 均强驱动, 数据完整; 副作用是 ACK 读取失真(可忽略) */
    SCL_HIGH();
    SDA_HIGH();
    gpio_init(BSP_TM1650_SCL_GPIO, GPIO_MODE_OUT_PP, GPIO_OSPEED_50MHZ, BSP_TM1650_SCL_PIN);
    gpio_init(BSP_TM1650_SDA_GPIO, GPIO_MODE_OUT_PP, GPIO_OSPEED_50MHZ, BSP_TM1650_SDA_PIN);

    /* 微秒延时基准 */
    tm1650_dwt_init();

    /* 默认关屏(参数 0x00), 需要显示时再 TM1650_SetDisplay(1, 亮度) */
    if (TM1650_SetDisplay(0, 1) != RET_OK)
    {
        LOG_W("初始化: 关屏命令发送异常");
    }

    LOG_I("TM1650 初始化完成 (SCL=PC13, SDA=PB3, 已关 JTAG 保留 SWD)");
    return RET_OK;
}

/*=======================================================================*/
/* 开/关屏 + 亮度: on 非 0 开屏; brightness 1~8, 越界返回 RET_ERR_PARAM   */
/*=======================================================================*/
ret_code_t TM1650_SetDisplay(uint8_t on, uint8_t brightness)
{
    uint8_t param;

    if ((brightness < 1U) || (brightness > 8U))
    {
        LOG_E("SetDisplay: 亮度 %d 越界(1~8)", (int)brightness);
        return RET_ERR_PARAM;
    }

    /* 参数字节: (亮度<<4)|0x01 = 开屏+亮度; 0x00 = 关屏 */
    param = on ? (uint8_t)((brightness << 4) | 0x01) : 0x00;

    tm1650_start();
    tm1650_write_byte(TM1650_CMD_SYS);      /* 0x48 系统命令 */
    tm1650_write_byte(param);
    tm1650_stop();

    return RET_OK;
}

/*=======================================================================*/
/* 写 1 位段码: pos 0~BSP_TM1650_DIGIT_NUM-1(0=最左)                          */
/* 显示地址: 0x68/0x6A/0x6C/0x6E 对应第 1~4 位数码管                      */
/*=======================================================================*/
ret_code_t TM1650_WriteDigit(uint8_t pos, uint8_t seg)
{
    if (pos >= BSP_TM1650_DIGIT_NUM)
    {
        LOG_E("WriteDigit: pos %d 越界(0~%d)", (int)pos, BSP_TM1650_DIGIT_NUM - 1);
        return RET_ERR_PARAM;
    }

    tm1650_start();
    tm1650_write_byte(TM1650_DIG_BASE + pos * 2);
    tm1650_write_byte(seg);
    tm1650_stop();

    return RET_OK;
}

/*=======================================================================*/
/* 显示整数: -99~99, 右对齐, 自动消隐前导零, 负数显示负号                  */
/* (纯整数显示, 不带小数点: 需要小数时用 TM1650_WriteDigit() 组合段码)     */
/*=======================================================================*/
ret_code_t TM1650_ShowNum(int16_t num)
{
    uint8_t buf[BSP_TM1650_DIGIT_NUM];
    uint8_t neg = 0;
    uint16_t v;
    uint8_t i;
    ret_code_t ret;

    if ((num < TM1650_NUM_MIN) || (num > TM1650_NUM_MAX))
    {
        LOG_E("ShowNum: %d 越界(%d~%d)", (int)num, TM1650_NUM_MIN, TM1650_NUM_MAX);
        return RET_ERR_PARAM;
    }

    if (num < 0)
    {
        neg = 1;
        v = (uint16_t)(-(int32_t)num);
    }
    else
    {
        v = (uint16_t)num;
    }

    /* 先全部填消隐 */
    for (i = 0; i < BSP_TM1650_DIGIT_NUM; i++)
    {
        buf[i] = SEG_BLANK;
    }

    /* 从个位(最右)起填数字, 未填到的高位保持全灭 */
    i = BSP_TM1650_DIGIT_NUM - 1;
    while (1)
    {
        buf[i] = SEG_DIGIT(v % 10);
        v /= 10;
        if ((v == 0) || (i == 0))
        {
            break;
        }
        i--;
    }

    /* 消隐前导零: 高位的 "0" 段码改为全灭(个位的 0 保留, 显示 "0") */
    for (i = 0; i < BSP_TM1650_DIGIT_NUM - 1; i++)
    {
        if (buf[i] == SEG_DIGIT(0))
        {
            buf[i] = SEG_BLANK;
        }
        else
        {
            break;
        }
    }

    /* 负号: 放在消隐后第一个非空位的前一位(2 位时如 "-5") */
    if (neg)
    {
        for (i = 0; i < BSP_TM1650_DIGIT_NUM; i++)
        {
            if (buf[i] != SEG_BLANK)
            {
                break;
            }
        }
        if (i > 0)
        {
            buf[i - 1] = SEG_MINUS;
        }
        else
        {
            buf[0] = SEG_MINUS;     /* 极端情况: 只有 1 位且已填满 */
        }
    }

    /* 依次写各位 */
    for (i = 0; i < BSP_TM1650_DIGIT_NUM; i++)
    {
        ret = TM1650_WriteDigit(i, buf[i]);
        if (ret != RET_OK)
        {
            return ret;
        }
    }

    return RET_OK;
}

/*=======================================================================*/
/* 显示温度(单位 0.1℃, 保留 1 位小数): -99.9 ~ 999.9                     */
/*   例: 264 -> " 26.4"; -52 -> "- 5.2"; 1250 -> "125.0"                  */
/*=======================================================================*/
ret_code_t TM1650_ShowTemp(int16_t tenths)
{
    uint8_t  seg[BSP_TM1650_DIGIT_NUM];
    uint16_t v;
    uint8_t  i;
    uint8_t  neg = 0;
    ret_code_t ret;

    if ((tenths < -999) || (tenths > 9999))
    {
        return RET_ERR_PARAM;
    }

    if (tenths < 0)
    {
        neg = 1;
        v = (uint16_t)(-(int32_t)tenths);
    }
    else
    {
        v = (uint16_t)tenths;
    }

    if (neg != 0)
    {
        /* "-xx.x" 最多 4 位; -100.0 以下放不下, 由调用方降级处理 */
        if (v >= 1000U)
        {
            return RET_ERR_PARAM;
        }
        seg[0] = SEG_MINUS;
        seg[1] = (v >= 100U) ? SEG_DIGIT((v / 100U) % 10U) : SEG_BLANK;
    }
    else
    {
        seg[0] = (v >= 1000U) ? SEG_DIGIT((v / 1000U) % 10U) : SEG_BLANK;
        seg[1] = (v >= 100U) ? SEG_DIGIT((v / 100U) % 10U) : SEG_BLANK;
    }

    seg[2] = (uint8_t)(SEG_DIGIT((v / 10U) % 10U) | 0x80U);    /* 个位 + 小数点 */
    seg[3] = SEG_DIGIT(v % 10U);                                /* 十分位 */

    for (i = 0; i < BSP_TM1650_DIGIT_NUM; i++)
    {
        ret = TM1650_WriteDigit(i, seg[i]);
        if (ret != RET_OK)
        {
            return ret;
        }
    }
    return RET_OK;
}

/*=======================================================================*/
/* 显示 4 字符故障码(支持 0-9 E - 空格): 如 "E01"                          */
/*=======================================================================*/
ret_code_t TM1650_ShowCode(const char *text)
{
    uint8_t seg[BSP_TM1650_DIGIT_NUM];
    uint8_t i;
    char    c;
    ret_code_t ret;

    if (text == RT_NULL)
    {
        return RET_ERR_PARAM;
    }

    for (i = 0; i < BSP_TM1650_DIGIT_NUM; i++)
    {
        seg[i] = SEG_BLANK;
    }

    for (i = 0; (i < BSP_TM1650_DIGIT_NUM) && (text[i] != '\0'); i++)
    {
        c = text[i];
        if ((c >= '0') && (c <= '9'))
        {
            seg[i] = SEG_DIGIT((uint8_t)(c - '0'));
        }
        else if ((c == 'E') || (c == 'e'))
        {
            seg[i] = 0x79U;             /* a,f,g,e,d */
        }
        else if (c == '-')
        {
            seg[i] = SEG_MINUS;
        }
        else
        {
            seg[i] = SEG_BLANK;
        }
    }

    for (i = 0; i < BSP_TM1650_DIGIT_NUM; i++)
    {
        ret = TM1650_WriteDigit(i, seg[i]);
        if (ret != RET_OK)
        {
            return ret;
        }
    }
    return RET_OK;
}

/*=======================================================================*/
/* 读按键: 无按键 *key = 0x00, 按键值在低 4 位                            */
/*=======================================================================*/
ret_code_t TM1650_ReadKey(uint8_t *key)
{
    if (key == RT_NULL)
    {
        LOG_E("ReadKey: key 为空指针");
        return RET_ERR_PARAM;
    }

    tm1650_start();
    tm1650_write_byte(TM1650_CMD_KEY);      /* 0x49 读按键命令 */
    *key = tm1650_read_byte();
    tm1650_stop();

    return RET_OK;
}
