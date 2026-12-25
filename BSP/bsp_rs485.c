/*************************************************************************/
/* bsp_rs485.c —— RS485 半双工通信驱动 (USART1 + DE 方向控制)             */
/*                                                                       */
/* 硬件: DI(TX)->PA2  RO(RX)->PA3  DE/#RE->PB1 (高=发送, 低=接收)         */
/*       外设/引脚全部来自 board_config.h 的 BSP_RS485_* 宏。             */
/* 格式: 8N1, 波特率由 RS485_Init 参数决定。                              */
/* 方向: 发送前 DE 拉高, 逐字节等 TBE 发送, 等 TC(最后一位移出)后拉低回   */
/*       接收; 所有标志等待带超时计数, 禁止死等。                         */
/*************************************************************************/

#define BSP_LOG_TAG "bsp.rs485"

#include "bsp_rs485.h"
#include "board_config.h"
#include <string.h>

/* TBE/TC 标志等待超时计数(约毫秒级), 超时即返回错误 */
#define RS485_FLAG_TIMEOUT  0xFFFF

/* 把 DE 置为发送/接收模式 */
#define RS485_DE_TX()       gpio_bit_write(BSP_RS485_DE_GPIO, BSP_RS485_DE_PIN, SET)
#define RS485_DE_RX()       gpio_bit_write(BSP_RS485_DE_GPIO, BSP_RS485_DE_PIN, RESET)

/* TTL 旁路模式: DE/RE 常高 => 板载芯片发送态 => RO 高阻, 让出 PA3 给外部 TTL 直连 */
#if BSP_RS485_TTL_BYPASS
#define RS485_DE_ENTER_TX() RS485_DE_TX()
#define RS485_DE_LEAVE()    RS485_DE_TX()               /* 保持发送态, 不切回接收 */
#else
#define RS485_DE_ENTER_TX() RS485_DE_TX()
#define RS485_DE_LEAVE()    RS485_DE_RX()               /* 正常模式: 发完回接收 */
#endif

/* 外部主站 EN(方向)反相驱动: 本机发送时拉低(主站接收), 空闲拉高(主站可发送) */
#if BSP_RS485_MASTER_EN_ENABLE && !BSP_RS485_TTL_BYPASS
#define RS485_MEN_TX()      gpio_bit_reset(BSP_RS485_MASTER_EN_GPIO, BSP_RS485_MASTER_EN_PIN)
#define RS485_MEN_RX()      gpio_bit_set(BSP_RS485_MASTER_EN_GPIO, BSP_RS485_MASTER_EN_PIN)
#else
#define RS485_MEN_TX()      do { } while (0)
#define RS485_MEN_RX()      do { } while (0)
#endif

/* USART1 初始化: 8N1, baud 为波特率(如 BSP_RS485_BAUD=9600) */
ret_code_t RS485_Init(uint32_t baud)
{
    if (baud == 0) {
        return RET_ERR_PARAM;
    }

    rcu_periph_clock_enable(BSP_RS485_GPIO_CLK);    /* TX/RX 所在端口时钟 */
    rcu_periph_clock_enable(RCU_AF);                /* 复用时钟(USART1 默认引脚无需重映射) */
    rcu_periph_clock_enable(BSP_RS485_CLK);         /* USART1 时钟 */
    rcu_periph_clock_enable(BSP_RS485_DE_CLK);      /* DE 所在端口时钟 */

    /* DI=TX: 复用推挽   RO=RX: 浮空输入 */
    gpio_init(BSP_RS485_TX_GPIO, GPIO_MODE_AF_PP, GPIO_OSPEED_50MHZ, BSP_RS485_TX_PIN);
    gpio_init(BSP_RS485_RX_GPIO, GPIO_MODE_IN_FLOATING, GPIO_OSPEED_50MHZ, BSP_RS485_RX_PIN);

    /* DE/RE: 推挽输出, 上电默认低 = 接收模式 */
    gpio_init(BSP_RS485_DE_GPIO, GPIO_MODE_OUT_PP, GPIO_OSPEED_50MHZ, BSP_RS485_DE_PIN);
#if BSP_RS485_TTL_BYPASS
    RS485_DE_TX();                                  /* TTL 旁路: DE 常高, RO 高阻让出 PA3 */
#else
    RS485_DE_RX();                                  /* 正常模式: 上电默认接收 */
#endif

#if BSP_RS485_MASTER_EN_ENABLE && !BSP_RS485_TTL_BYPASS
    /* 外部主站 EN(方向)脚: PB4 推挽输出, 空闲拉高让主站可发送。
     * PB4=NJTRST, 关 JTAG 留 SWD (与 RELAY/BEEP 初始化一致, 幂等) */
    gpio_pin_remap_config(GPIO_SWJ_SWDPENABLE_REMAP, ENABLE);
    rcu_periph_clock_enable(BSP_RS485_MASTER_EN_CLK);
    gpio_init(BSP_RS485_MASTER_EN_GPIO, GPIO_MODE_OUT_PP, GPIO_OSPEED_50MHZ,
              BSP_RS485_MASTER_EN_PIN);
    RS485_MEN_RX();
#endif

    usart_deinit(BSP_RS485_USART);
    usart_baudrate_set(BSP_RS485_USART, baud);
    usart_stop_bit_set(BSP_RS485_USART, USART_STB_1BIT);
    usart_word_length_set(BSP_RS485_USART, USART_WL_8BIT);
    usart_parity_config(BSP_RS485_USART, USART_PM_NONE);
    usart_receive_config(BSP_RS485_USART, USART_RECEIVE_ENABLE);
    usart_transmit_config(BSP_RS485_USART, USART_TRANSMIT_ENABLE);
    usart_enable(BSP_RS485_USART);

    LOG_I("init done, baud=%u", baud);
    /* 电平证据: DE 输出位(0=接收) 与 PA3(RO 输出) 实际电平
     * 正常空闲: DE=0, PA3=1(隐性); PA3 恒 0 或恒 1 都说明 RO 通路异常 */
    LOG_I("DE(PB1 OCTL)=%d, RX(PA3)=%d",
          gpio_output_bit_get(BSP_RS485_DE_GPIO, BSP_RS485_DE_PIN),
          gpio_input_bit_get(BSP_RS485_RX_GPIO, BSP_RS485_RX_PIN));
    return RET_OK;
}

/* 发送 len 字节: DE 拉高 -> 逐字节等 TBE -> 等 TC -> DE 拉低回接收 */
ret_code_t RS485_SendBuf(const uint8_t *buf, uint16_t len)
{
    uint16_t i;
    uint32_t timeout_cnt;
    ret_code_t ret = RET_OK;

    if ((buf == RT_NULL) || (len == 0)) {
        return RET_ERR_PARAM;
    }

    RS485_MEN_TX();                                 /* 外部主站先切到接收, 避免双驱动 */
    RS485_DE_ENTER_TX();                            /* 进入发送模式 */

    for (i = 0; i < len; i++) {
        timeout_cnt = RS485_FLAG_TIMEOUT;
        while (usart_flag_get(BSP_RS485_USART, USART_FLAG_TBE) == RESET) {
            if (--timeout_cnt == 0) {
                ret = RET_ERR_TIMEOUT;
                break;
            }
        }
        if (ret != RET_OK) {
            break;
        }
        usart_data_transmit(BSP_RS485_USART, (uint16_t)buf[i]);
    }

    if (ret == RET_OK) {
        /* 等 TC = 最后一位已移出, 再切回接收, 防止尾字节被截断 */
        timeout_cnt = RS485_FLAG_TIMEOUT;
        while (usart_flag_get(BSP_RS485_USART, USART_FLAG_TC) == RESET) {
            if (--timeout_cnt == 0) {
                ret = RET_ERR_TIMEOUT;
                break;
            }
        }
    }

    RS485_DE_LEAVE();                               /* 正常模式回接收; TTL 旁路保持发送态 */
    RS485_MEN_RX();                                 /* 发送结束, 恢复主站发送能力 */

    if (ret != RET_OK) {
        LOG_E("send timeout, len=%d", (int)len);
    } else {
        LOG_D("send %d bytes", (int)len);
    }
    return ret;
}

/* 轮询接收: 收满 maxlen 或超时返回; *recv_len 输出实收字节数。
 * 超时但已有数据仍返回 RET_OK, 一个字节都没收到返回 RET_ERR_TIMEOUT */
ret_code_t RS485_RecvBuf(uint8_t *buf, uint16_t maxlen, uint16_t *recv_len, uint32_t timeout_ms)
{
    uint16_t cnt = 0;
    uint32_t timeout_cnt = timeout_ms;

    if ((buf == RT_NULL) || (recv_len == RT_NULL) || (maxlen == 0)) {
        return RET_ERR_PARAM;
    }
    *recv_len = 0;

#if !BSP_RS485_TTL_BYPASS
    RS485_DE_RX();                                  /* 确保处于接收模式 (TTL 旁路时跳过, 保持 RO 高阻) */
#endif

    while (cnt < maxlen) {
        if (usart_flag_get(BSP_RS485_USART, USART_FLAG_RBNE) != RESET) {
            buf[cnt++] = (uint8_t)usart_data_receive(BSP_RS485_USART);
        } else {
            if (timeout_cnt == 0) {
                break;                              /* 等待超时, 返回已收字节数 */
            }
            timeout_cnt--;
            rt_thread_mdelay(1);                    /* 没数据就让出 CPU, 不空转 */
        }
    }

    *recv_len = cnt;
    if (cnt == 0) {
        LOG_W("recv timeout, no data");
        return RET_ERR_TIMEOUT;
    }
    LOG_D("recv %d bytes", (int)cnt);
    return RET_OK;
}

/* 发送字符串(不含结尾 '\0', 调试打印用) */
ret_code_t RS485_SendString(const char *str)
{
    uint16_t len;

    if (str == RT_NULL) {
        return RET_ERR_PARAM;
    }

    len = (uint16_t)strlen(str);
    if (len == 0) {
        return RET_ERR_PARAM;
    }
    return RS485_SendBuf((const uint8_t *)str, len);
}
