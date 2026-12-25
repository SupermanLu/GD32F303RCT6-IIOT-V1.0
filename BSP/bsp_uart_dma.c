#define BSP_LOG_TAG             "bsp.uart_dma"
#include "bsp_uart_dma.h"

/*************************************************************************/
/* bsp_uart_dma.c —— 串口 DMA + IDLE 空闲中断接收框架                       */
/*                                                                       */
/* 数据流: USART RX -> DMA(自动搬运) -> IDLE中断 -> 环形缓冲 -> 上层读      */
/*                                                                       */
/* 设计要点:                                                              */
/*   1. 环形缓冲静态分配, 运行期零动态内存(符合网关长期运行要求)           */
/*   2. 单生产者(ISR 写 ring_wr) / 单消费者(线程写 ring_rd) 无锁结构,      */
/*      靠 Cortex-M4 对齐 16 位读写的原子性保证, 不关中断                    */
/*   3. ISR 内只做"搬运 + 重启 DMA", 不含任何阻塞 API                       */
/*   4. 所有等待/超时路径返回 ret_code_t                                   */
/*************************************************************************/

#include "board_config.h"
#include <string.h>

/* TBE/TC 标志等待超时计数(约 10ms @120MHz), 禁止死等 */
#define BSP_UART_DMA_FLAG_TIMEOUT   0x3FFFFU

/* 本驱动与 bsp_rs485.c 同占 USART1(接收互斥), 两者波特率宏必须一致,
 * 不一致会导致"发送正常但收不到/乱码"的隐蔽故障, 故编译期强制检查 */
#if (BSP_RS485_BAUD != BSP_UART_DMA_BAUD)
#error "bsp_uart_dma and bsp_rs485 share USART1: BSP_RS485_BAUD must equal BSP_UART_DMA_BAUD"
#endif

/*-----------------------------------------------------------------------*/
/* 内部静态缓冲(禁止 rt_malloc, 见规范四.4)                               */
/*-----------------------------------------------------------------------*/
static uint8_t uart_dma_buf[BSP_UART_DMA_BUF_SIZE];     /* DMA 直接写入区 */

static uint8_t  uart_ring[BSP_UART_DMA_RING_SIZE];      /* 环形缓冲 */
static volatile uint16_t ring_wr = 0;                   /* 写索引: 仅 ISR 推进 */
static volatile uint16_t ring_rd = 0;                   /* 读索引: 仅线程推进 */
static volatile uint32_t ring_overflow = 0;             /* 溢出丢弃字节数 */
static volatile uint32_t idle_irq_cnt = 0;              /* IDLE 中断次数(诊断) */

/*-----------------------------------------------------------------------*/
/* 环形缓冲写入(在 IDLE 中断内调用)                                       */
/*   缓冲满时丢弃新数据并计数: 保留旧数据比覆盖未读数据更安全              */
/*-----------------------------------------------------------------------*/
static void uart_ring_push(const uint8_t *data, uint16_t len)
{
    uint16_t i;
    uint16_t next;

    for (i = 0; i < len; i++)
    {
        next = (uint16_t)((ring_wr + 1U) % BSP_UART_DMA_RING_SIZE);
        if (next == ring_rd)
        {
            ring_overflow++;            /* 满: 丢弃本次剩余数据 */
            break;
        }
        uart_ring[ring_wr] = data[i];
        ring_wr = next;
    }
}

/*-----------------------------------------------------------------------*/
/* 配置并启动指定 DMA 通道(诊断用): 与 UARTDma_Init 的通道配置完全一致    */
/*-----------------------------------------------------------------------*/
static void uart_dma_chan_setup(dma_channel_enum channel)
{
    dma_parameter_struct dma_para;

    dma_deinit(BSP_UART_DMA_PERIPH, channel);
    dma_struct_para_init(&dma_para);
    dma_para.periph_addr  = (uint32_t)&USART_DATA(BSP_UART_DMA_USART);
    dma_para.periph_width = DMA_PERIPHERAL_WIDTH_8BIT;
    dma_para.memory_addr  = (uint32_t)uart_dma_buf;
    dma_para.memory_width = DMA_MEMORY_WIDTH_8BIT;
    dma_para.number       = BSP_UART_DMA_BUF_SIZE;
    dma_para.priority     = DMA_PRIORITY_HIGH;
    dma_para.periph_inc   = DMA_PERIPH_INCREASE_DISABLE;
    dma_para.memory_inc   = DMA_MEMORY_INCREASE_ENABLE;
    dma_para.direction    = DMA_PERIPHERAL_TO_MEMORY;
    dma_init(BSP_UART_DMA_PERIPH, channel, &dma_para);

    dma_channel_enable(BSP_UART_DMA_PERIPH, channel);
}

/*-----------------------------------------------------------------------*/
/* 重启 DMA 通道: disable -> 复位内存地址 -> 重设传输长度 -> enable       */
/*   必须复位内存地址: 普通模式下 DMA 搬运过程会自增 CHxMADDR, 且到达     */
/*   计数 0 停止后地址不会被硬件自动回卷。只改 CNT 而不改 MADDR, 第二帧   */
/*   会从缓冲中间开始写, 最终越界踩内存。                                 */
/*-----------------------------------------------------------------------*/
static void uart_dma_restart(dma_channel_enum channel)
{
    dma_channel_disable(BSP_UART_DMA_PERIPH, channel);
    dma_memory_address_config(BSP_UART_DMA_PERIPH, channel,
                              (uint32_t)uart_dma_buf);
    dma_transfer_number_config(BSP_UART_DMA_PERIPH, channel,
                               BSP_UART_DMA_BUF_SIZE);
    dma_channel_enable(BSP_UART_DMA_PERIPH, channel);
}

/*-----------------------------------------------------------------------*/
/* USART1 中断服务: IDLE 空闲中断 -> 把本轮收到的数据压入环形缓冲          */
/*   GD32 清 IDLE 的方式: 先读 STAT0(usart_interrupt_flag_get 已完成),     */
/*   再读 DATA(usart_data_receive)                                        */
/*-----------------------------------------------------------------------*/
void USART1_IRQHandler(void)
{
    uint16_t received;

    if (usart_interrupt_flag_get(BSP_UART_DMA_USART, USART_INT_FLAG_IDLE) != RESET)
    {
        idle_irq_cnt++;
        (void)usart_data_receive(BSP_UART_DMA_USART);       /* 读 DATA 清 IDLE */

        /* 本轮已收字节数 = 缓冲总长 - DMA 剩余传输计数 */
        received = (uint16_t)dma_transfer_number_get(BSP_UART_DMA_PERIPH,
                                                     BSP_UART_DMA_CHANNEL);
        received = (uint16_t)(BSP_UART_DMA_BUF_SIZE - received);

        if (received > BSP_UART_DMA_BUF_SIZE)
        {
            received = BSP_UART_DMA_BUF_SIZE;               /* 防异常值 */
        }

        if (received > 0)
        {
            uart_ring_push(uart_dma_buf, received);
        }

        uart_dma_restart(BSP_UART_DMA_CHANNEL);             /* 准备接收下一帧 */
    }
}

/*-----------------------------------------------------------------------*/
/* 初始化: GPIO + USART(8N1) + IDLE 中断 + DMA 接收                        */
/*-----------------------------------------------------------------------*/
ret_code_t UARTDma_Init(uint32_t baud)
{
    dma_parameter_struct dma_para;

    if (baud == 0)
    {
        return RET_ERR_PARAM;
    }

    /* 1. 时钟: GPIO + USART + DMA0 */
    rcu_periph_clock_enable(BSP_UART_DMA_GPIO_CLK);
    rcu_periph_clock_enable(BSP_UART_DMA_CLK);
    rcu_periph_clock_enable(BSP_UART_DMA_CLK_RCU);

    /* 2. GPIO: TX 复用推挽, RX 浮空输入 */
    gpio_init(BSP_UART_DMA_TX_GPIO, GPIO_MODE_AF_PP, GPIO_OSPEED_50MHZ,
              BSP_UART_DMA_TX_PIN);
    gpio_init(BSP_UART_DMA_RX_GPIO, GPIO_MODE_IN_FLOATING, GPIO_OSPEED_50MHZ,
              BSP_UART_DMA_RX_PIN);

    /* 3. 串口参数: 8N1, 收发使能 */
    usart_deinit(BSP_UART_DMA_USART);
    usart_baudrate_set(BSP_UART_DMA_USART, baud);
    usart_stop_bit_set(BSP_UART_DMA_USART, USART_STB_1BIT);
    usart_word_length_set(BSP_UART_DMA_USART, USART_WL_8BIT);
    usart_parity_config(BSP_UART_DMA_USART, USART_PM_NONE);
    usart_receive_config(BSP_UART_DMA_USART, USART_RECEIVE_ENABLE);
    usart_transmit_config(BSP_UART_DMA_USART, USART_TRANSMIT_ENABLE);

    /* 4. 使能 IDLE 中断并配置 NVIC */
    usart_interrupt_enable(BSP_UART_DMA_USART, USART_INT_IDLE);
    nvic_irq_enable(BSP_UART_DMA_IRQn, BSP_UART_DMA_IRQ_PREEMPT, BSP_UART_DMA_IRQ_SUB);

    /* 5. DMA: 外设(USART_DATA) -> 内存(uart_dma_buf), 单次模式 */
    dma_deinit(BSP_UART_DMA_PERIPH, BSP_UART_DMA_CHANNEL);
    dma_struct_para_init(&dma_para);
    dma_para.periph_addr  = (uint32_t)&USART_DATA(BSP_UART_DMA_USART);
    dma_para.periph_width = DMA_PERIPHERAL_WIDTH_8BIT;
    dma_para.memory_addr  = (uint32_t)uart_dma_buf;
    dma_para.memory_width = DMA_MEMORY_WIDTH_8BIT;
    dma_para.number       = BSP_UART_DMA_BUF_SIZE;
    dma_para.priority     = DMA_PRIORITY_HIGH;
    dma_para.periph_inc   = DMA_PERIPH_INCREASE_DISABLE;    /* 外设地址固定 */
    dma_para.memory_inc   = DMA_MEMORY_INCREASE_ENABLE;     /* 内存地址递增 */
    dma_para.direction    = DMA_PERIPHERAL_TO_MEMORY;
    dma_init(BSP_UART_DMA_PERIPH, BSP_UART_DMA_CHANNEL, &dma_para);

    /* 6. 使能串口的 DMA 接收请求 */
    usart_dma_receive_config(BSP_UART_DMA_USART, USART_RECEIVE_DMA_ENABLE);

    /* 7. 启动 DMA 与串口 */
    dma_channel_enable(BSP_UART_DMA_PERIPH, BSP_UART_DMA_CHANNEL);
    usart_enable(BSP_UART_DMA_USART);

    /* 8. 索引复位(允许重复初始化) */
    ring_wr = 0;
    ring_rd = 0;
    ring_overflow = 0;
    idle_irq_cnt = 0;

    LOG_I("uart dma rx init ok, baud=%u, ring=%u bytes", baud, BSP_UART_DMA_RING_SIZE);
    return RET_OK;
}

/*-----------------------------------------------------------------------*/
/* 取一包原始字节(非阻塞, 单消费者)                                       */
/*-----------------------------------------------------------------------*/
ret_code_t UART_ReadPacket(uint8_t *buf, uint16_t maxlen, uint16_t *len)
{
    uint16_t count = 0;

    if ((buf == NULL) || (len == NULL) || (maxlen == 0))
    {
        return RET_ERR_PARAM;
    }

    *len = 0;

    if (ring_rd == ring_wr)
    {
        return RET_ERR_TIMEOUT;         /* 无新数据 */
    }

    /* 从读索引取到写索引(最多 maxlen 字节) */
    while ((ring_rd != ring_wr) && (count < maxlen))
    {
        buf[count++] = uart_ring[ring_rd];
        ring_rd = (uint16_t)((ring_rd + 1U) % BSP_UART_DMA_RING_SIZE);
    }

    *len = count;
    return RET_OK;
}

/*-----------------------------------------------------------------------*/
/* 溢出计数(诊断)                                                         */
/*-----------------------------------------------------------------------*/
uint32_t UART_GetOverflowCnt(void)
{
    return ring_overflow;
}

/*-----------------------------------------------------------------------*/
/* 带超时发送 len 字节(仅诊断自检用)                                       */
/*-----------------------------------------------------------------------*/
static ret_code_t uart_test_send(const uint8_t *data, uint16_t len)
{
    uint16_t i;
    uint32_t timeout;
    ret_code_t ret = RET_OK;

    for (i = 0; i < len; i++)
    {
        timeout = BSP_UART_DMA_FLAG_TIMEOUT;
        while (usart_flag_get(BSP_UART_DMA_USART, USART_FLAG_TBE) == RESET)
        {
            if (--timeout == 0U)
            {
                return RET_ERR_TIMEOUT;
            }
        }
        usart_data_transmit(BSP_UART_DMA_USART, data[i]);
    }

    timeout = BSP_UART_DMA_FLAG_TIMEOUT;
    while (usart_flag_get(BSP_UART_DMA_USART, USART_FLAG_TC) == RESET)
    {
        if (--timeout == 0U)
        {
            ret = RET_ERR_TIMEOUT;
            break;
        }
    }
    return ret;
}

/*-----------------------------------------------------------------------*/
/* 内部环回自检(诊断, 无需外部接线) —— 三级分诊                            */
/*   原理: 置 HDEN 单线半双工, TX 输出在片内直连接收器, 不经过 PA2/PA3     */
/*                                                                       */
/*   A 级: 禁 DMA, CPU 边发边收(RBNE 轮询)                                */
/*         通过 => USART 环回 + 接收器正常, 排除引脚复用问题              */
/*   B 级: 使能 DMA(宏通道) + HDEN 环回                                  */
/*         通过 => 全数字链路正常; 失败但 A 通过 => DMA 层问题            */
/*   C 级: 仅当 B 失败, 临时换对照通道再测(宏=CH5 时对照 CH6, 反之亦然)   */
/*                                                                       */
/*   预热: HDEN 首次环回的第 1 字节接收时钟未同步(实测 0x55 收成 0xD5),   */
/*         各级发送 pattern 前先发 1 字节 0x00 丢弃                       */
/*                                                                       */
/*   注意: 半双工会临时释放 PA3(接收引脚), 每级结束均恢复, 最终恢复宏通道 */
/*-----------------------------------------------------------------------*/
ret_code_t UARTDma_SelfTest(uint16_t *out_len)
{
    static const uint8_t pattern[8] = {0x55, 0xAA, 0x5A, 0xA5, 0x00, 0xFF, 0x11, 0x22};
    uint8_t  rx_buf[8];
    uint8_t  ring_buf[16];
    uint16_t rx_cnt = 0;
    uint16_t ring_len = 0;
    uint16_t len;
    uint32_t cnt_left;
    uint32_t timeout;
    uint16_t i;
    uint32_t stat0;
    uint8_t  warm = 0x00;
    ret_code_t ret = RET_OK;

    if (out_len != NULL)
    {
        *out_len = 0;
    }

    /* PA3 空闲电平(接 RS485 芯片 RO): 总线空闲时 RO 应输出高电平 */
    LOG_I("[selftest] PA3 idle=%u (RS485 RO, expect 1)",
          (unsigned int)((gpio_input_bit_get(BSP_UART_DMA_RX_GPIO,
                                             BSP_UART_DMA_RX_PIN) == SET) ? 1U : 0U));

    /* ============ A 级: 禁 DMA, CPU 边发边收 ============ */
    usart_dma_receive_config(BSP_UART_DMA_USART, USART_RECEIVE_DMA_DISABLE);
    /* 先读 STAT0 再读 DATA: 清残留 RBNE/ORE(IDLE 清除序列) */
    (void)USART_STAT0(BSP_UART_DMA_USART);
    (void)usart_data_receive(BSP_UART_DMA_USART);
    idle_irq_cnt = 0;

    usart_halfduplex_enable(BSP_UART_DMA_USART);

    /* 预热: HDEN 首次环回首字节时钟未同步, 发 1 字节丢弃 */
    (void)uart_test_send(&warm, 1);
    rt_thread_mdelay(5);
    (void)USART_STAT0(BSP_UART_DMA_USART);
    (void)usart_data_receive(BSP_UART_DMA_USART);

    for (i = 0; i < (uint16_t)sizeof(pattern); i++)
    {
        timeout = BSP_UART_DMA_FLAG_TIMEOUT;
        while (usart_flag_get(BSP_UART_DMA_USART, USART_FLAG_TBE) == RESET)
        {
            if (--timeout == 0U)
            {
                break;
            }
        }
        usart_data_transmit(BSP_UART_DMA_USART, pattern[i]);

        /* 9600 下环回字节约 1ms 后到达 RDATA(单字节缓冲), 必须边发边收 */
        timeout = BSP_UART_DMA_FLAG_TIMEOUT;
        while (usart_flag_get(BSP_UART_DMA_USART, USART_FLAG_RBNE) == RESET)
        {
            if (--timeout == 0U)
            {
                break;
            }
        }
        if (usart_flag_get(BSP_UART_DMA_USART, USART_FLAG_RBNE) != RESET)
        {
            rx_buf[rx_cnt++] = (uint8_t)usart_data_receive(BSP_UART_DMA_USART);
        }
    }

    rt_thread_mdelay(10);                               /* 等最后字节完成 */
    stat0 = USART_STAT0(BSP_UART_DMA_USART);
    usart_halfduplex_disable(BSP_UART_DMA_USART);

    LOG_I("[selftest] A(cpu-rx): got=%u ORE=%u data=%02X %02X %02X %02X %02X %02X %02X %02X",
          (unsigned int)rx_cnt, (unsigned int)((stat0 >> 3) & 1U),
          (rx_cnt > 0) ? rx_buf[0] : 0, (rx_cnt > 1) ? rx_buf[1] : 0,
          (rx_cnt > 2) ? rx_buf[2] : 0, (rx_cnt > 3) ? rx_buf[3] : 0,
          (rx_cnt > 4) ? rx_buf[4] : 0, (rx_cnt > 5) ? rx_buf[5] : 0,
          (rx_cnt > 6) ? rx_buf[6] : 0, (rx_cnt > 7) ? rx_buf[7] : 0);

    /* ============ B 级: DMA(宏通道) + HDEN 环回 ============ */
    /* 预热在 DENR 关闭时做: 避免预热字节被 DMA 搬入环形缓冲污染统计 */
    usart_dma_receive_config(BSP_UART_DMA_USART, USART_RECEIVE_DMA_DISABLE);
    usart_halfduplex_enable(BSP_UART_DMA_USART);
    (void)uart_test_send(&warm, 1);
    rt_thread_mdelay(5);
    (void)USART_STAT0(BSP_UART_DMA_USART);
    (void)usart_data_receive(BSP_UART_DMA_USART);

    uart_dma_chan_setup(BSP_UART_DMA_CHANNEL);
    usart_dma_receive_config(BSP_UART_DMA_USART, USART_RECEIVE_DMA_ENABLE);
    ring_wr = 0;
    ring_rd = 0;
    ring_overflow = 0;
    idle_irq_cnt = 0;

    ret = uart_test_send(pattern, (uint16_t)sizeof(pattern));
    rt_thread_mdelay(20);                               /* 等 IDLE 触发 ISR 压入 ring */

    stat0    = USART_STAT0(BSP_UART_DMA_USART);
    cnt_left = dma_transfer_number_get(BSP_UART_DMA_PERIPH, BSP_UART_DMA_CHANNEL);

    /* 取出环回数据 */
    ring_len = 0;
    while ((ring_len < sizeof(ring_buf)) &&
           (UART_ReadPacket(&ring_buf[ring_len],
                            (uint16_t)(sizeof(ring_buf) - ring_len), &len) == RET_OK))
    {
        ring_len = (uint16_t)(ring_len + len);
    }

    usart_halfduplex_disable(BSP_UART_DMA_USART);

    LOG_I("[selftest] B(dma-macro): CNT=%u ring=%u idle=%u ORE=%u wr=%u rd=%u",
          (unsigned int)(cnt_left & DMA_CHXCNT_CNT),
          (unsigned int)ring_len, (unsigned int)idle_irq_cnt,
          (unsigned int)((stat0 >> 3) & 1U),
          (unsigned int)ring_wr, (unsigned int)ring_rd);

    /* A 级都没收到: 半双工环回本身不成立, B/C 无意义, 直接返回 */
    if (rx_cnt != (uint16_t)sizeof(pattern))
    {
        LOG_E("[selftest] A FAIL: loopback data not received by USART, DMA test meaningless");
        return (ret != RET_OK) ? ret : RET_ERR_TIMEOUT;
    }

    /* B 级成功: 全数字链路正常 */
    if ((ring_len == sizeof(pattern)) && (memcmp(ring_buf, pattern, sizeof(pattern)) == 0))
    {
        LOG_I("[selftest] PASS: digital chain OK (A+B), RS485 chip/wiring is the suspect");
        if (out_len != NULL)
        {
            *out_len = ring_len;
        }
        return RET_OK;
    }

    /* ============ C 级: 仅当 B 失败, 临时换对照通道鉴别映射 ============ */
    /* 注意: 枚举标识符在预处理阶段不可比较, 这里直接指定对照通道。
     * 当前宏=CH5(实测正确), 对照测 CH6; 若宏日后改动, 此对照仍有参考价值 */
#define UART_DMA_ALT_CHANNEL    DMA_CH6

    usart_dma_receive_config(BSP_UART_DMA_USART, USART_RECEIVE_DMA_DISABLE);
    usart_halfduplex_enable(BSP_UART_DMA_USART);
    (void)uart_test_send(&warm, 1);
    rt_thread_mdelay(5);
    (void)USART_STAT0(BSP_UART_DMA_USART);
    (void)usart_data_receive(BSP_UART_DMA_USART);

    uart_dma_chan_setup(UART_DMA_ALT_CHANNEL);
    usart_dma_receive_config(BSP_UART_DMA_USART, USART_RECEIVE_DMA_ENABLE);
    ring_wr = 0;
    ring_rd = 0;
    ring_overflow = 0;
    idle_irq_cnt = 0;

    (void)uart_test_send(pattern, (uint16_t)sizeof(pattern));
    rt_thread_mdelay(20);

    cnt_left = dma_transfer_number_get(BSP_UART_DMA_PERIPH, UART_DMA_ALT_CHANNEL);

    ring_len = 0;
    while ((ring_len < sizeof(ring_buf)) &&
           (UART_ReadPacket(&ring_buf[ring_len],
                            (uint16_t)(sizeof(ring_buf) - ring_len), &len) == RET_OK))
    {
        ring_len = (uint16_t)(ring_len + len);
    }

    usart_halfduplex_disable(BSP_UART_DMA_USART);

    LOG_I("[selftest] C(dma-alt): CNT=%u ring=%u idle=%u wr=%u",
          (unsigned int)(cnt_left & DMA_CHXCNT_CNT),
          (unsigned int)ring_len, (unsigned int)idle_irq_cnt,
          (unsigned int)ring_wr);

    /* 无论 C 成败, 恢复宏通道, 不影响正常运行 */
    uart_dma_chan_setup(BSP_UART_DMA_CHANNEL);
    ring_wr = 0;
    ring_rd = 0;
    ring_overflow = 0;
    idle_irq_cnt = 0;

    if (ring_len == sizeof(pattern))
    {
        LOG_E("[selftest] C says: USART1_RX DMA request responds on the ALT channel, check BSP_UART_DMA_CHANNEL mapping");
        return RET_ERR_HARDWARE;
    }

    LOG_E("[selftest] FAIL: A ok but DMA(ch6&ch5) both dead -> check DMA clock/config");
    return (ret != RET_OK) ? ret : RET_ERR_TIMEOUT;
}

/*-----------------------------------------------------------------------*/
/* 寄存器快照(诊断): 用于区分"DMA 没搬数据"与"IDLE 中断没触发"            */
/*   CHxCTL/CHxCNT/CHxMADDR 偏移按 GD32 手册: CTL=0x08+ch*0x14            */
/*-----------------------------------------------------------------------*/
void UARTDma_DumpRegs(void)
{
    uint32_t ch_base = 0x08U + ((uint32_t)BSP_UART_DMA_CHANNEL * 0x14U);
    uint32_t ch_addr = (uint32_t)BSP_UART_DMA_PERIPH + ch_base;
    uint32_t ctl;
    uint32_t cnt;
    uint32_t maddr;

    ctl   = REG32(ch_addr);                 /* CHxCTL */
    cnt   = REG32(ch_addr + 0x04U);         /* CHxCNT: 剩余传输次数 */
    maddr = REG32(ch_addr + 0x0CU);         /* CHxMADDR: 当前写地址 */

    LOG_I("USART STAT0=%08X CTL0=%08X CTL2=%08X",
          (unsigned int)USART_STAT0(BSP_UART_DMA_USART),
          (unsigned int)USART_CTL0(BSP_UART_DMA_USART),
          (unsigned int)USART_CTL2(BSP_UART_DMA_USART));
    LOG_I("DMA CHEN=%u CNT=%u MADDR=%08X (buf=%08X)",
          (unsigned int)(ctl & DMA_CHXCTL_CHEN),
          (unsigned int)(cnt & DMA_CHXCNT_CNT),
          (unsigned int)maddr,
          (unsigned int)(uint32_t)uart_dma_buf);
    LOG_I("IDLE irq=%u, ring wr=%u rd=%u ovf=%u",
          (unsigned int)idle_irq_cnt, (unsigned int)ring_wr,
          (unsigned int)ring_rd, (unsigned int)ring_overflow);
}
