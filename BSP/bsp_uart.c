#define BSP_LOG_TAG             "bsp.uart"
#include "bsp_uart.h"

/*************************************************************************/
/* bsp_uart.c —— 调试串口 USART0 初始化 (接 CH340X USB 转串口)            */
/*   波特率由调用方传入(通常 BSP_UART_BAUD=115200), 8N1, 收/发均使能        */
/*   接收: RXNE 中断 + 128B 静态环形缓冲(单生产者/单消费者, 无需加锁),     */
/*         供 finsh_port 的 rt_hw_console_getchar() 轮询取字节。           */
/*   原因: 轮询收字符会被高优先级任务(如 CAN 发送超时忙等)饿死, USART      */
/*         只有单字节数据寄存器, 一个溢出就丢字符(表现为命令变 ccfg)。     */
/*************************************************************************/

#include "board_config.h"

/* 接收环形缓冲(ISR 写 / finsh 线程读) */
static uint8_t           s_rx_ring[BSP_UART_RX_RING_SIZE];
static volatile uint16_t s_rx_head = 0;     /* 生产者: 中断 */
static volatile uint16_t s_rx_tail = 0;     /* 消费者: finsh 线程 */

/*-----------------------------------------------------------------------*/
/* USART0 中断服务: 收 1 字节压环形缓冲; 处理溢出错误                      */
/*-----------------------------------------------------------------------*/
void USART0_IRQHandler(void)
{
    uint8_t  byte;
    uint16_t next;

    if (usart_interrupt_flag_get(BSP_UART_PERIPH, USART_INT_FLAG_RBNE) != RESET)
    {
        byte = (uint8_t)usart_data_receive(BSP_UART_PERIPH);    /* 读 DATA 清 RBNE */
        next = (uint16_t)((s_rx_head + 1U) % BSP_UART_RX_RING_SIZE);
        if (next != s_rx_tail)                                  /* 满则丢弃新字节 */
        {
            s_rx_ring[s_rx_head] = byte;
            s_rx_head = next;
        }
    }

    if (usart_flag_get(BSP_UART_PERIPH, USART_FLAG_ORERR) != RESET)
    {
        (void)USART_STAT0(BSP_UART_PERIPH);                     /* 先读 STAT 再读 DATA 清除 */
        (void)usart_data_receive(BSP_UART_PERIPH);
    }
}

/* 取 1 字节: 无数据返回 -1 (finsh 轮询入口) */
char BSP_UartRxGet(void)
{
    char ch = (char)-1;

    if (s_rx_tail != s_rx_head)
    {
        ch = (char)s_rx_ring[s_rx_tail];
        s_rx_tail = (uint16_t)((s_rx_tail + 1U) % BSP_UART_RX_RING_SIZE);
    }
    return ch;
}

ret_code_t BSP_UartInit(uint32_t baud)
{
    /* 1. 时钟: 复用功能 + 串口 + TX/RX 所在端口 */
    rcu_periph_clock_enable(RCU_AF);
    rcu_periph_clock_enable(BSP_UART_GPIO_CLK);
    rcu_periph_clock_enable(RCU_USART0);

    /* 2. 引脚重映射: 组1(PB6/PB7)必须开 AFIO 重映射 */
#if (BSP_UART_PIN_GROUP == 1)
    gpio_pin_remap_config(GPIO_USART0_REMAP, ENABLE);
#endif

    /* 3. GPIO: TX=复用推挽, RX=浮空输入 */
    gpio_init(BSP_UART_TX_GPIO, GPIO_MODE_AF_PP, GPIO_OSPEED_50MHZ, BSP_UART_TX_PIN);
    gpio_init(BSP_UART_RX_GPIO, GPIO_MODE_IN_FLOATING, GPIO_OSPEED_50MHZ, BSP_UART_RX_PIN);

    /* 4. 串口参数: 8N1, 无流控 */
    usart_deinit(BSP_UART_PERIPH);
    usart_baudrate_set(BSP_UART_PERIPH, baud);
    usart_stop_bit_set(BSP_UART_PERIPH, USART_STB_1BIT);
    usart_word_length_set(BSP_UART_PERIPH, USART_WL_8BIT);
    usart_parity_config(BSP_UART_PERIPH, USART_PM_NONE);
    usart_receive_config(BSP_UART_PERIPH, USART_RECEIVE_ENABLE);
    usart_transmit_config(BSP_UART_PERIPH, USART_TRANSMIT_ENABLE);
    usart_enable(BSP_UART_PERIPH);

    /* 5. 接收中断: RXNE -> 环形缓冲, 避免轮询被任务饿死导致丢字符 */
    s_rx_head = 0;
    s_rx_tail = 0;
    usart_interrupt_enable(BSP_UART_PERIPH, USART_INT_RBNE);
    nvic_irq_enable(BSP_UART_IRQn, BSP_UART_IRQ_PREEMPT, BSP_UART_IRQ_SUB);

    LOG_I("uart0 init ok, baud=%u, pin group=%d", baud, BSP_UART_PIN_GROUP);
    return RET_OK;
}
