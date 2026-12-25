#define BSP_LOG_TAG             "bsp.uart2"
#include "bsp_uart2.h"

/*************************************************************************/
/* bsp_uart2.c —— WiFi 协处理器串口 (USART2, PC10/PC11 重映射) DMA 接收    */
/*                                                                       */
/* 数据流: USART2 RX -> DMA0 CHx(自动搬运) -> IDLE中断 -> 环形缓冲 -> 上层 */
/*                                                                       */
/* 与 bsp_uart_dma.c(USART1/RS485) 的关系:                                 */
/*   - 同一套框架, 但完全独立的通道/中断/缓冲, 两路串口可同时工作          */
/*   - USART1 用 DMA_CH5, 本驱动用 DMA_CH6/CH3(见 board_config.h 注释)     */
/*************************************************************************/

#include "board_config.h"
#include "bsp_uart_dma.h"       /* 自检扫描 CH5 后, 用 UARTDma_Init 恢复 USART1 配置 */
#include <string.h>

/* TBE/TC 标志等待超时计数(约 10ms @120MHz), 禁止死等 */
#define UART2_FLAG_TIMEOUT      0x3FFFFU

/*-----------------------------------------------------------------------*/
/* 内部静态缓冲(禁止动态内存)                                             */
/*-----------------------------------------------------------------------*/
#if BSP_WIFI_RX_USE_DMA
static uint8_t uart2_dma_buf[BSP_WIFI_DMA_BUF_SIZE];    /* DMA 直接写入区 */
#endif

static uint8_t  uart2_ring[BSP_WIFI_RING_SIZE];         /* 环形缓冲 */
static volatile uint16_t ring2_wr = 0;                  /* 写索引: 仅 ISR 推进 */
static volatile uint16_t ring2_rd = 0;                  /* 读索引: 仅线程推进 */
static volatile uint32_t ring2_overflow = 0;            /* 溢出丢弃字节数 */
static volatile uint32_t idle2_irq_cnt = 0;             /* IDLE/RXNE 中断计数(诊断) */

/*-----------------------------------------------------------------------*/
/* 环形缓冲写入(在 IDLE 中断内调用), 满时丢弃新数据并计数                 */
/*-----------------------------------------------------------------------*/
static void uart2_ring_push(const uint8_t *data, uint16_t len)
{
    uint16_t i;
    uint16_t next;

    for (i = 0; i < len; i++)
    {
        next = (uint16_t)((ring2_wr + 1U) % BSP_WIFI_RING_SIZE);
        if (next == ring2_rd)
        {
            ring2_overflow++;
            break;
        }
        uart2_ring[ring2_wr] = data[i];
        ring2_wr = next;
    }
}

#if BSP_WIFI_RX_USE_DMA
/*-----------------------------------------------------------------------*/
/* 配置并启动指定 DMA 通道(自检换通道时也复用)                            */
/*-----------------------------------------------------------------------*/
static void uart2_dma_chan_setup(dma_channel_enum channel)
{
    dma_parameter_struct dma_para;

    dma_deinit(BSP_WIFI_DMA_PERIPH, channel);
    dma_struct_para_init(&dma_para);
    dma_para.periph_addr  = (uint32_t)&USART_DATA(BSP_WIFI_USART);
    dma_para.periph_width = DMA_PERIPHERAL_WIDTH_8BIT;
    dma_para.memory_addr  = (uint32_t)uart2_dma_buf;
    dma_para.memory_width = DMA_MEMORY_WIDTH_8BIT;
    dma_para.number       = BSP_WIFI_DMA_BUF_SIZE;
    dma_para.priority     = DMA_PRIORITY_HIGH;
    dma_para.periph_inc   = DMA_PERIPH_INCREASE_DISABLE;
    dma_para.memory_inc   = DMA_MEMORY_INCREASE_ENABLE;
    dma_para.direction    = DMA_PERIPHERAL_TO_MEMORY;
    dma_init(BSP_WIFI_DMA_PERIPH, channel, &dma_para);

    dma_channel_enable(BSP_WIFI_DMA_PERIPH, channel);
}

/*-----------------------------------------------------------------------*/
/* 重启 DMA: disable -> 复位内存地址 -> 重设长度 -> enable                */
/*   (MADDR 不会自动回卷, 必须手动复位, 否则第二帧写到缓冲中间)            */
/*-----------------------------------------------------------------------*/
static void uart2_dma_restart(dma_channel_enum channel)
{
    dma_channel_disable(BSP_WIFI_DMA_PERIPH, channel);
    dma_memory_address_config(BSP_WIFI_DMA_PERIPH, channel,
                              (uint32_t)uart2_dma_buf);
    dma_transfer_number_config(BSP_WIFI_DMA_PERIPH, channel,
                               BSP_WIFI_DMA_BUF_SIZE);
    dma_channel_enable(BSP_WIFI_DMA_PERIPH, channel);
}
#endif /* BSP_WIFI_RX_USE_DMA */

/*-----------------------------------------------------------------------*/
/* USART2 中断服务                                                       */
/*   DMA 模式: IDLE 空闲中断 -> 把本轮 DMA 收到的数据压入环形缓冲          */
/*   RXNE 模式(默认): 每收到 1 字节进中断 -> 读 DATA 压入环形缓冲          */
/*   清 IDLE/ORE 的方式: 先读 STAT0 再读 DATA                             */
/*-----------------------------------------------------------------------*/
void USART2_IRQHandler(void)
{
#if BSP_WIFI_RX_USE_DMA
    uint16_t received;

    if (usart_interrupt_flag_get(BSP_WIFI_USART, USART_INT_FLAG_IDLE) != RESET)
    {
        idle2_irq_cnt++;
        (void)usart_data_receive(BSP_WIFI_USART);           /* 读 DATA 清 IDLE */

        received = (uint16_t)dma_transfer_number_get(BSP_WIFI_DMA_PERIPH,
                                                     BSP_WIFI_DMA_CHANNEL);
        received = (uint16_t)(BSP_WIFI_DMA_BUF_SIZE - received);

        if (received > BSP_WIFI_DMA_BUF_SIZE)
        {
            received = BSP_WIFI_DMA_BUF_SIZE;
        }

        if (received > 0)
        {
            uart2_ring_push(uart2_dma_buf, received);
        }

        uart2_dma_restart(BSP_WIFI_DMA_CHANNEL);
    }
#else
    uint8_t byte;

    /* RXNE: 接收寄存器非空 -> 立即读走, 否则下一字节会溢出(ORE) */
    if (usart_interrupt_flag_get(BSP_WIFI_USART, USART_INT_FLAG_RBNE) != RESET)
    {
        byte = (uint8_t)usart_data_receive(BSP_WIFI_USART);
        uart2_ring_push(&byte, 1);
        idle2_irq_cnt++;                                    /* 复用为接收中断计数 */
    }

    /* 溢出错误(帧内字节来不及读/线路噪声): 读 STAT0 再读 DATA 清除 */
    if (usart_flag_get(BSP_WIFI_USART, USART_FLAG_ORERR) != RESET)
    {
        (void)USART_STAT0(BSP_WIFI_USART);
        (void)usart_data_receive(BSP_WIFI_USART);
        ring2_overflow++;
    }
#endif
}

/*-----------------------------------------------------------------------*/
/* 初始化: 重映射 + GPIO + USART2(8N1) + 接收中断/DMA                      */
/*-----------------------------------------------------------------------*/
ret_code_t UART2Dma_Init(uint32_t baud)
{
    if (baud == 0)
    {
        return RET_ERR_PARAM;
    }

    /* 1. 时钟: AF(重映射必需) + GPIO + USART2 (+DMA0 仅 DMA 模式) */
    rcu_periph_clock_enable(RCU_AF);
    rcu_periph_clock_enable(BSP_WIFI_GPIO_CLK);
    rcu_periph_clock_enable(BSP_WIFI_CLK);
#if BSP_WIFI_RX_USE_DMA
    rcu_periph_clock_enable(BSP_WIFI_DMA_CLK_RCU);
#endif

    /* 2. USART2 部分重映射: PC10=TX / PC11=RX (10b -> 部分重映射 PC10/PC11)
     * ★不用库 gpio_pin_remap_config(): GD32F30x 该实现里有
     *   "temp_reg |= ~PCF_SWJCFG_MASK"(=0x07000000) 会把 SWJ_CFG 写成 111
     *   即禁用 SWD, 且对多 bit 字段的置位依赖库内部实现, 易写错。
     *   这里直接读-改-写 AFIO_PCF0 的 USART2_REMAP[1:0], 不影响其他位。 */
    AFIO_PCF0 = (AFIO_PCF0 & ~AFIO_PCF0_USART2_REMAP) | (0x01U << 4);

    /* 3. GPIO: TX 复用推挽, RX 浮空输入 */
    gpio_init(BSP_WIFI_TX_GPIO, GPIO_MODE_AF_PP, GPIO_OSPEED_50MHZ,
              BSP_WIFI_TX_PIN);
    gpio_init(BSP_WIFI_RX_GPIO, GPIO_MODE_IN_FLOATING, GPIO_OSPEED_50MHZ,
              BSP_WIFI_RX_PIN);

    /* 诊断: 确认重映射与引脚模式真的写进去了
     *   期望 AFIO_PCF0 bits[5:4]=01; GPIOC_CTL1 的 PC10 段=0xB(AF_PP 50M), PC11 段=0x4(浮空输入) */
    LOG_I("remap check: AFIO_PCF0=%08X GPIOC_CTL1=%08X",
          (unsigned int)AFIO_PCF0, (unsigned int)REG32(GPIOC + 0x04U));

    /* 4. 串口参数: 8N1, 收发使能 */
    usart_deinit(BSP_WIFI_USART);
    usart_baudrate_set(BSP_WIFI_USART, baud);
    usart_stop_bit_set(BSP_WIFI_USART, USART_STB_1BIT);
    usart_word_length_set(BSP_WIFI_USART, USART_WL_8BIT);
    usart_parity_config(BSP_WIFI_USART, USART_PM_NONE);
    usart_receive_config(BSP_WIFI_USART, USART_RECEIVE_ENABLE);
    usart_transmit_config(BSP_WIFI_USART, USART_TRANSMIT_ENABLE);

#if BSP_WIFI_RX_USE_DMA
    {
        dma_parameter_struct dma_para;

        /* 5. IDLE 中断 + NVIC */
        usart_interrupt_enable(BSP_WIFI_USART, USART_INT_IDLE);
        nvic_irq_enable(BSP_WIFI_IRQn, BSP_WIFI_IRQ_PREEMPT, BSP_WIFI_IRQ_SUB);

        /* 6. DMA: 外设(USART_DATA) -> 内存, 普通模式 */
        dma_deinit(BSP_WIFI_DMA_PERIPH, BSP_WIFI_DMA_CHANNEL);
        dma_struct_para_init(&dma_para);
        dma_para.periph_addr  = (uint32_t)&USART_DATA(BSP_WIFI_USART);
        dma_para.periph_width = DMA_PERIPHERAL_WIDTH_8BIT;
        dma_para.memory_addr  = (uint32_t)uart2_dma_buf;
        dma_para.memory_width = DMA_MEMORY_WIDTH_8BIT;
        dma_para.number       = BSP_WIFI_DMA_BUF_SIZE;
        dma_para.priority     = DMA_PRIORITY_HIGH;
        dma_para.periph_inc   = DMA_PERIPH_INCREASE_DISABLE;
        dma_para.memory_inc   = DMA_MEMORY_INCREASE_ENABLE;
        dma_para.direction    = DMA_PERIPHERAL_TO_MEMORY;
        dma_init(BSP_WIFI_DMA_PERIPH, BSP_WIFI_DMA_CHANNEL, &dma_para);

        usart_dma_receive_config(BSP_WIFI_USART, USART_RECEIVE_DMA_ENABLE);
        dma_channel_enable(BSP_WIFI_DMA_PERIPH, BSP_WIFI_DMA_CHANNEL);
    }
#else
    /* 5. RXNE 中断逐字节接收(不占 DMA 通道) + NVIC */
    usart_interrupt_enable(BSP_WIFI_USART, USART_INT_RBNE);
    nvic_irq_enable(BSP_WIFI_IRQn, BSP_WIFI_IRQ_PREEMPT, BSP_WIFI_IRQ_SUB);
#endif

    usart_enable(BSP_WIFI_USART);

    /* 6. 索引复位(允许重复初始化) */
    ring2_wr = 0;
    ring2_rd = 0;
    ring2_overflow = 0;
    idle2_irq_cnt = 0;

#if BSP_WIFI_RX_USE_DMA
    LOG_I("usart2 init ok (dma+idle), baud=%u, ring=%u bytes",
          baud, BSP_WIFI_RING_SIZE);
#else
    LOG_I("usart2 init ok (rxne irq), baud=%u, ring=%u bytes",
          baud, BSP_WIFI_RING_SIZE);
#endif
    return RET_OK;
}

/*-----------------------------------------------------------------------*/
/* 发送 len 字节: CPU 轮询 TBE/TC, 全程带超时                              */
/*   帧长 <=70B @115200 约 6ms; 仅 APP 上报任务调用, 无 ISR 并发问题       */
/*-----------------------------------------------------------------------*/
ret_code_t UART2_Write(const uint8_t *data, uint16_t len)
{
    uint16_t i;
    uint32_t timeout;
    ret_code_t ret = RET_OK;

    if ((data == NULL) || (len == 0))
    {
        return RET_ERR_PARAM;
    }

    for (i = 0; i < len; i++)
    {
        timeout = UART2_FLAG_TIMEOUT;
        while (usart_flag_get(BSP_WIFI_USART, USART_FLAG_TBE) == RESET)
        {
            if (--timeout == 0U)
            {
                return RET_ERR_TIMEOUT;
            }
        }
        usart_data_transmit(BSP_WIFI_USART, data[i]);
    }

    timeout = UART2_FLAG_TIMEOUT;
    while (usart_flag_get(BSP_WIFI_USART, USART_FLAG_TC) == RESET)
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
/* 取一包原始字节(非阻塞, 单消费者)                                       */
/*-----------------------------------------------------------------------*/
ret_code_t UART2_ReadPacket(uint8_t *buf, uint16_t maxlen, uint16_t *len)
{
    uint16_t count = 0;

    if ((buf == NULL) || (len == NULL) || (maxlen == 0))
    {
        return RET_ERR_PARAM;
    }

    *len = 0;

    if (ring2_rd == ring2_wr)
    {
        return RET_ERR_TIMEOUT;
    }

    while ((ring2_rd != ring2_wr) && (count < maxlen))
    {
        buf[count++] = uart2_ring[ring2_rd];
        ring2_rd = (uint16_t)((ring2_rd + 1U) % BSP_WIFI_RING_SIZE);
    }

    *len = count;
    return RET_OK;
}

uint32_t UART2_GetOverflowCnt(void)
{
    return ring2_overflow;
}

uint32_t UART2_GetIdleCnt(void)
{
    return idle2_irq_cnt;
}

/*-----------------------------------------------------------------------*/
/* 寄存器快照(诊断)                                                       */
/*-----------------------------------------------------------------------*/
void UART2Dma_DumpRegs(void)
{
    LOG_I("USART2 STAT0=%08X CTL0=%08X CTL2=%08X",
          (unsigned int)USART_STAT0(BSP_WIFI_USART),
          (unsigned int)USART_CTL0(BSP_WIFI_USART),
          (unsigned int)USART_CTL2(BSP_WIFI_USART));

#if BSP_WIFI_RX_USE_DMA
    {
        uint32_t ch_base = 0x08U + ((uint32_t)BSP_WIFI_DMA_CHANNEL * 0x14U);
        uint32_t ch_addr = (uint32_t)BSP_WIFI_DMA_PERIPH + ch_base;

        LOG_I("DMA CHEN=%u CNT=%u MADDR=%08X (buf=%08X)",
              (unsigned int)(REG32(ch_addr) & DMA_CHXCTL_CHEN),
              (unsigned int)(REG32(ch_addr + 0x04U) & DMA_CHXCNT_CNT),
              (unsigned int)REG32(ch_addr + 0x0CU),
              (unsigned int)(uint32_t)uart2_dma_buf);
    }
#endif

    LOG_I("rx irq=%u, ring wr=%u rd=%u ovf=%u",
          (unsigned int)idle2_irq_cnt, (unsigned int)ring2_wr,
          (unsigned int)ring2_rd, (unsigned int)ring2_overflow);
}

/*-----------------------------------------------------------------------*/
/* 内部环回自检: 置 HDEN 单线半双工, TX 在片内直连 RX, 不经 PC10/PC11      */
/*                                                                       */
/* DMA 模式: 扫描 CH0~CH7 定位 USART2_RX 的真实 DMA 通道(GD32 映射与      */
/*           STM32F103 不完全一致, 本工程 USART1_RX 就实测在 CH5)。        */
/* RXNE 模式: 直接环回发 8 字节, 校验环形缓冲(RXNE 中断逐字节接收)。       */
/*-----------------------------------------------------------------------*/
ret_code_t UART2Dma_SelfTest(uint16_t *out_len)
{
    static const uint8_t pattern[8] = {0x55, 0xAA, 0x5A, 0xA5, 0x00, 0xFF, 0x11, 0x22};
    uint8_t  ring_buf[16];
    uint16_t ring_len;
    uint16_t len;
    uint8_t  warm = 0x00;
#if BSP_WIFI_RX_USE_DMA
    uint8_t  ch;
    uint8_t  found_ch = 0xFF;
#endif

    if (out_len != NULL)
    {
        *out_len = 0;
    }

#if BSP_WIFI_RX_USE_DMA
    LOG_I("[selftest] scan DMA channels for USART2_RX (incl. CH5/RS485)");
    LOG_I("[selftest] USART2 CTL0=%08X CTL2=%08X STAT0=%08X",
          (unsigned int)USART_CTL0(BSP_WIFI_USART),
          (unsigned int)USART_CTL2(BSP_WIFI_USART),
          (unsigned int)USART_STAT0(BSP_WIFI_USART));

    for (ch = 0; ch < 8; ch++)
    {
        /* CH5 是 USART1(RS485) 的通道, 但仍要测: 若 USART2_RX 与它共用通道,
         * 这是唯一能发现的方式; 函数末尾重新初始化 USART1 恢复。 */
        usart_dma_receive_config(BSP_WIFI_USART, USART_RECEIVE_DMA_DISABLE);
        usart_halfduplex_enable(BSP_WIFI_USART);
        (void)UART2_Write(&warm, 1);
        rt_thread_mdelay(5);
        (void)USART_STAT0(BSP_WIFI_USART);
        (void)usart_data_receive(BSP_WIFI_USART);

        uart2_dma_chan_setup((dma_channel_enum)ch);
        usart_dma_receive_config(BSP_WIFI_USART, USART_RECEIVE_DMA_ENABLE);
        ring2_wr = 0;
        ring2_rd = 0;
        ring2_overflow = 0;
        idle2_irq_cnt = 0;

        (void)UART2_Write(pattern, (uint16_t)sizeof(pattern));
        rt_thread_mdelay(20);

        ring_len = 0;
        while ((ring_len < sizeof(ring_buf)) &&
               (UART2_ReadPacket(&ring_buf[ring_len],
                                 (uint16_t)(sizeof(ring_buf) - ring_len), &len) == RET_OK))
        {
            ring_len = (uint16_t)(ring_len + len);
        }

        dma_channel_disable(BSP_WIFI_DMA_PERIPH, (dma_channel_enum)ch);
        usart_halfduplex_disable(BSP_WIFI_USART);

        LOG_I("[selftest] ch%u: ring=%u idle=%u", (unsigned int)ch,
              (unsigned int)ring_len, (unsigned int)idle2_irq_cnt);

        if ((ring_len == sizeof(pattern)) &&
            (memcmp(ring_buf, pattern, sizeof(pattern)) == 0))
        {
            found_ch = ch;
            break;
        }
    }

    /* 恢复宏通道 + 扫描改写的 CH5(USART1), 不影响正常运行 */
    uart2_dma_chan_setup(BSP_WIFI_DMA_CHANNEL);
    usart_dma_receive_config(BSP_WIFI_USART, USART_RECEIVE_DMA_ENABLE);
    (void)UARTDma_Init(BSP_UART_DMA_BAUD);

    if (found_ch == 0xFF)
    {
        LOG_E("[selftest] FAIL: no DMA channel responded (checked CH0-7)");
        LOG_E("[selftest] USART2 rx works (RBNE seen) but no DMA request -> use RXNE mode");
        return RET_ERR_HARDWARE;
    }
    if (found_ch == 5)
    {
        LOG_E("[selftest] USART2_RX shares DMA_CH5 with USART1(RS485)! -> use RXNE mode");
        return RET_ERR_HARDWARE;
    }
    if (found_ch != (uint8_t)BSP_WIFI_DMA_CHANNEL)
    {
        LOG_E("[selftest] real channel = CH%u -> change BSP_WIFI_DMA_CHANNEL to DMA_CH%u",
              (unsigned int)found_ch, (unsigned int)found_ch);
        return RET_ERR_HARDWARE;
    }

    ring2_wr = 0;
    ring2_rd = 0;
    ring2_overflow = 0;
    idle2_irq_cnt = 0;
    LOG_I("[selftest] PASS: USART2 dma rx chain OK (ch%u)", (unsigned int)found_ch);
    return RET_OK;

#else  /* RXNE 中断模式: 直接环回校验 */

    /* 预热: HDEN 首字节时钟未同步, 且把预热字节从 ring 里清出去 */
    usart_halfduplex_enable(BSP_WIFI_USART);
    (void)UART2_Write(&warm, 1);
    rt_thread_mdelay(5);
    (void)USART_STAT0(BSP_WIFI_USART);
    (void)usart_data_receive(BSP_WIFI_USART);

    ring2_wr = 0;
    ring2_rd = 0;
    ring2_overflow = 0;
    idle2_irq_cnt = 0;

    (void)UART2_Write(pattern, (uint16_t)sizeof(pattern));
    rt_thread_mdelay(20);

    ring_len = 0;
    while ((ring_len < sizeof(ring_buf)) &&
           (UART2_ReadPacket(&ring_buf[ring_len],
                             (uint16_t)(sizeof(ring_buf) - ring_len), &len) == RET_OK))
    {
        ring_len = (uint16_t)(ring_len + len);
    }

    usart_halfduplex_disable(BSP_WIFI_USART);

    LOG_I("[selftest] rxne loopback: ring=%u irq=%u", (unsigned int)ring_len,
          (unsigned int)idle2_irq_cnt);

    if ((ring_len == sizeof(pattern)) &&
        (memcmp(ring_buf, pattern, sizeof(pattern)) == 0))
    {
        if (out_len != NULL)
        {
            *out_len = ring_len;
        }
        LOG_I("[selftest] PASS: USART2 rxne rx chain OK");
        return RET_OK;
    }

    LOG_E("[selftest] FAIL: rxne loopback got %u bytes (expect 8)", (unsigned int)ring_len);
    return RET_ERR_HARDWARE;
#endif
}
