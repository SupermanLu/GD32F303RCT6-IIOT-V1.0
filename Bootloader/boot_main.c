#include "gd32f30x.h"
#include <stdio.h>
#include <stdarg.h>
#include "ota_layout.h"
#include "ota_flash.h"

/*************************************************************************/
/* boot_main.c —— OTA Bootloader (0x08000000, 32KB)                       */
/*                                                                       */
/*  上电流程:                                                             */
/*   1. 读 A/B 双页元数据, 取 seq 较新的有效记录;                          */
/*   2. 若状态为 PENDING/INSTALLING:                                      */
/*        - 校验 Slot B(size + CRC32)                                    */
/*        - 通过: 置 INSTALLING(先落盘) -> 擦 Slot A -> B 搬运到 A        */
/*                -> 校验 A -> 置 IDLE;                                   */
/*        - 不通过: 置 FAILED, 保留旧 A 继续启动(不砖机);                  */
/*   3. 向量表合法则跳转 Slot A(SCB->VTOR + MSP + 复位向量);              */
/*   4. 无合法 app: 留在 Bootloader, LED 闪烁, 等 SWD/ISP 恢复。            */
/*                                                                       */
/*  说明: 本文件只做"搬运/跳转", 不实现通信协议; OTA 数据接收在 APP 侧.     */
/*************************************************************************/

#define BOOT_LED_GPIO       GPIOB
#define BOOT_LED_PIN        GPIO_PIN_2      /* LED1, 低电平点亮 */

/*-----------------------------------------------------------------------*/
/* 调试串口 USART0: PB6=TX / PB7=RX (与 APP 的 COM10 同一路, 115200)       */
/*-----------------------------------------------------------------------*/
static void boot_uart_init(void)
{
    rcu_periph_clock_enable(RCU_AF);
    rcu_periph_clock_enable(RCU_GPIOB);
    rcu_periph_clock_enable(RCU_USART0);

    gpio_pin_remap_config(GPIO_USART0_REMAP, ENABLE);

    gpio_init(GPIOB, GPIO_MODE_AF_PP, GPIO_OSPEED_50MHZ, GPIO_PIN_6);
    gpio_init(GPIOB, GPIO_MODE_IN_FLOATING, GPIO_OSPEED_50MHZ, GPIO_PIN_7);

    usart_deinit(USART0);
    usart_baudrate_set(USART0, 115200U);
    usart_word_length_set(USART0, USART_WL_8BIT);
    usart_stop_bit_set(USART0, USART_STB_1BIT);
    usart_parity_config(USART0, USART_PM_NONE);
    usart_receive_config(USART0, USART_RECEIVE_ENABLE);
    usart_transmit_config(USART0, USART_TRANSMIT_ENABLE);
    usart_enable(USART0);
}

static void boot_putc(char ch)
{
    while (usart_flag_get(USART0, USART_FLAG_TBE) == RESET)
    {
    }
    usart_data_transmit(USART0, (uint8_t)ch);
}

static void boot_printf(const char *fmt, ...)
{
    char buf[160];
    va_list ap;
    int n;
    int i;

    va_start(ap, fmt);
    n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);

    if (n <= 0)
    {
        return;
    }
    if (n > (int)(sizeof(buf) - 1U))
    {
        n = (int)(sizeof(buf) - 1U);
    }
    for (i = 0; i < n; i++)
    {
        boot_putc(buf[i]);
    }
}

static void boot_led_init(void)
{
    rcu_periph_clock_enable(RCU_GPIOB);
    gpio_init(BOOT_LED_GPIO, GPIO_MODE_OUT_PP, GPIO_OSPEED_2MHZ, BOOT_LED_PIN);
    gpio_bit_set(BOOT_LED_GPIO, BOOT_LED_PIN);      /* 高电平=灭 */
}

static void boot_delay(volatile uint32_t loops)
{
    while (loops-- != 0U)
    {
    }
}

/*-----------------------------------------------------------------------*/
/* 无合法 app: 停在这里, LED 1Hz 闪烁提示, 可 SWD/ISP 重烧                */
/*-----------------------------------------------------------------------*/
static void boot_stay(void)
{
    for (;;)
    {
        gpio_bit_reset(BOOT_LED_GPIO, BOOT_LED_PIN);
        boot_delay(6000000U);
        gpio_bit_set(BOOT_LED_GPIO, BOOT_LED_PIN);
        boot_delay(6000000U);
    }
}

/*-----------------------------------------------------------------------*/
/* 跳转前清理: 关中断/关 SysTick/清 NVIC 挂起, 再设 VTOR/MSP 跳复位向量     */
/*-----------------------------------------------------------------------*/
static void boot_jump(uint32_t app_addr)
{
    uint32_t sp = *(const volatile uint32_t *)app_addr;
    uint32_t pc = *(const volatile uint32_t *)(app_addr + 4U);
    uint32_t i;

    __disable_irq();

    SysTick->CTRL = 0U;
    SysTick->LOAD = 0U;
    SysTick->VAL  = 0U;

    for (i = 0U; i < 8U; i++)
    {
        NVIC->ICER[i] = 0xFFFFFFFFU;
        NVIC->ICPR[i] = 0xFFFFFFFFU;
    }

    SCB->VTOR = app_addr;
    __DSB();
    __ISB();

    __set_MSP(sp);
    __enable_irq();

    ((void (*)(void))pc)();
}

/*-----------------------------------------------------------------------*/
/* 搬运: 擦 A -> B 写 A -> CRC 校验; 任一步失败返回 0                     */
/*-----------------------------------------------------------------------*/
static int boot_install(ota_meta_t *meta)
{
    boot_printf("[boot] erase A (%u bytes) ...\r\n", (unsigned)meta->image_size);
    if (OTA_FlashErase(OTA_SLOT_A_ADDR, meta->image_size) == 0)
    {
        boot_printf("[boot] erase A FAILED\r\n");
        return 0;
    }

    boot_printf("[boot] copy B -> A ...\r\n");
    if (OTA_FlashWrite(OTA_SLOT_A_ADDR, (const uint8_t *)OTA_SLOT_B_ADDR,
                       meta->image_size) == 0)
    {
        boot_printf("[boot] copy FAILED\r\n");
        return 0;
    }

    boot_printf("[boot] verify A ...\r\n");
    if (OTA_ImageVerify(OTA_SLOT_A_ADDR, meta->image_size, meta->image_crc32) == 0)
    {
        boot_printf("[boot] verify A FAILED\r\n");
        return 0;
    }

    meta->state = OTA_STATE_IDLE;
    if (OTA_MetaWrite(meta) == 0)
    {
        boot_printf("[boot] meta update WARN\r\n");
    }
    return 1;
}

int main(void)
{
    ota_meta_t meta;
    int meta_ok;

    boot_led_init();
    boot_uart_init();

    boot_printf("\r\n[boot] OTA Bootloader v1.0 (%s %s)\r\n", __DATE__, __TIME__);
    boot_printf("[boot] sysclk=%uHz\r\n", (unsigned)SystemCoreClock);

    meta_ok = OTA_MetaRead(&meta);
    if (meta_ok != 0)
    {
        boot_printf("[boot] meta: seq=%u state=%u size=%u crc=%08X ver=%u try=%u\r\n",
                    (unsigned)meta.seq, (unsigned)meta.state,
                    (unsigned)meta.image_size, (unsigned)meta.image_crc32,
                    (unsigned)meta.image_version, (unsigned)meta.try_count);
    }
    else
    {
        boot_printf("[boot] meta: none\r\n");
    }

    if ((meta_ok != 0) &&
        ((meta.state == OTA_STATE_PENDING) || (meta.state == OTA_STATE_INSTALLING)))
    {
        boot_printf("[boot] verify slot B ...\r\n");
        if ((meta.image_size == 0U) || (meta.image_size > OTA_SLOT_SIZE) ||
            (OTA_ImageVerify(OTA_SLOT_B_ADDR, meta.image_size, meta.image_crc32) == 0))
        {
            boot_printf("[boot] slot B INVALID, keep old A\r\n");
            meta.state = OTA_STATE_FAILED;
            (void)OTA_MetaWrite(&meta);
        }
        else
        {
            meta.state = OTA_STATE_INSTALLING;
            meta.try_count++;
            if (OTA_MetaWrite(&meta) == 0)
            {
                boot_printf("[boot] meta write WARN\r\n");
            }

            if (boot_install(&meta) == 0)
            {
                boot_printf("[boot] install FAILED, keep old A\r\n");
                meta.state = OTA_STATE_FAILED;
                (void)OTA_MetaWrite(&meta);
            }
            else
            {
                boot_printf("[boot] install OK\r\n");
            }
        }
    }

    if (OTA_ImageSane(OTA_SLOT_A_ADDR) != 0)
    {
        boot_printf("[boot] jump app @%08X\r\n", (unsigned)OTA_SLOT_A_ADDR);
        boot_jump(OTA_SLOT_A_ADDR);
    }

    boot_printf("[boot] no valid app, stay in bootloader (SWD/ISP recovery)\r\n");
    boot_stay();
    return 0;
}
