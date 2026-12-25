/*************************************************************************/
/* bsp_at24c.c —— AT24Cxx I2C EEPROM 驱动 (软件模拟 I2C)                 */
/*                                                                       */
/* 硬件: SCL->PB8  SDA->PB9 (A0/A1/A2=GND, WP=GND 允许写)                */
/*       引脚/器件地址/地址字节数/页大小全部来自 board_config.h 的        */
/*       BSP_AT24C_* 宏, 本文件不出现任何引脚字面量。                    */
/* 时序: START/STOP、写字节收 ACK、收字节发 ACK; 读 ACK 时 SDA 切 IPU     */
/*       输入, 读完恢复推挽输出(无外部上拉时推挽拉高更稳)。               */
/* 约束: 每页写后 ACK 轮询等内部写周期, 带最大次数限制, 禁止死等。        */
/*************************************************************************/

#define BSP_LOG_TAG "bsp.at24c"

#include "bsp_at24c.h"
#include "board_config.h"

/* 引脚操作宏(引脚全部来自 board_config.h) */
#define AT24C_SCL_H()       gpio_bit_set(BSP_AT24C_SCL_GPIO, BSP_AT24C_SCL_PIN)
#define AT24C_SCL_L()       gpio_bit_reset(BSP_AT24C_SCL_GPIO, BSP_AT24C_SCL_PIN)
#define AT24C_SDA_H()       gpio_bit_set(BSP_AT24C_SDA_GPIO, BSP_AT24C_SDA_PIN)
#define AT24C_SDA_L()       gpio_bit_reset(BSP_AT24C_SDA_GPIO, BSP_AT24C_SDA_PIN)
#define AT24C_SDA_READ()    (gpio_input_bit_get(BSP_AT24C_SDA_GPIO, BSP_AT24C_SDA_PIN) != RESET)

#define AT24C_ACK_POLL_MAX  50      /* 写周期 ACK 轮询最大次数(每次约 1ms) */

/* I2C 半周期延时(约 5~6us, SCL 约 100kHz)
 * 计数变量必须 volatile: ARMCC6 -O1 会把非 volatile 空循环整体删除 */
static void at24c_iic_delay(void)
{
    volatile uint8_t t = 150;

    while (t--);
}

/* SDA 切上拉输入(读 ACK / 读数据时释放总线, 交给从机驱动) */
static void at24c_sda_in(void)
{
    gpio_init(BSP_AT24C_SDA_GPIO, GPIO_MODE_IPU, GPIO_OSPEED_50MHZ, BSP_AT24C_SDA_PIN);
}

/* SDA 切回推挽输出 */
static void at24c_sda_out(void)
{
    gpio_init(BSP_AT24C_SDA_GPIO, GPIO_MODE_OUT_PP, GPIO_OSPEED_50MHZ, BSP_AT24C_SDA_PIN);
}

/* 起始信号: SCL 高电平期间 SDA 下降沿 */
static void at24c_start(void)
{
    AT24C_SDA_H();
    AT24C_SCL_H();
    at24c_iic_delay();
    AT24C_SDA_L();
    at24c_iic_delay();
    AT24C_SCL_L();
    at24c_iic_delay();
}

/* 停止信号: SCL 高电平期间 SDA 上升沿 */
static void at24c_stop(void)
{
    AT24C_SDA_L();
    at24c_iic_delay();
    AT24C_SCL_H();
    at24c_iic_delay();
    AT24C_SDA_H();
    at24c_iic_delay();
}

/* 发送 1 字节(MSB 先发), 不含应答处理 */
static void at24c_send_byte(uint8_t dat)
{
    uint8_t i;

    for (i = 0; i < 8; i++) {
        if (dat & 0x80) {
            AT24C_SDA_H();
        } else {
            AT24C_SDA_L();
        }
        dat <<= 1;
        at24c_iic_delay();
        AT24C_SCL_H();
        at24c_iic_delay();
        AT24C_SCL_L();
        at24c_iic_delay();
    }
}

/* 等待从机应答: 0=收到 ACK(低电平), 1=NACK */
static uint8_t at24c_wait_ack(void)
{
    uint8_t ack;

    at24c_sda_in();                 /* 释放 SDA, 交给从机 */
    at24c_iic_delay();
    AT24C_SCL_H();
    at24c_iic_delay();
    ack = AT24C_SDA_READ() ? 1 : 0;  /* 第 9 个时钟读 SDA: 低=ACK */
    AT24C_SCL_L();
    at24c_iic_delay();
    at24c_sda_out();                /* 恢复推挽输出 */
    return ack;
}

/* 接收 1 字节: ack=0 回 ACK(继续读), ack=1 回 NACK(最后一字节) */
static uint8_t at24c_recv_byte(uint8_t ack)
{
    uint8_t i;
    uint8_t dat = 0;

    at24c_sda_in();
    for (i = 0; i < 8; i++) {
        dat <<= 1;
        AT24C_SCL_H();
        at24c_iic_delay();
        if (AT24C_SDA_READ()) {
            dat |= 0x01;
        }
        AT24C_SCL_L();
        at24c_iic_delay();
    }
    at24c_sda_out();
    if (ack) {
        AT24C_SDA_H();              /* NACK */
    } else {
        AT24C_SDA_L();              /* ACK */
    }
    at24c_iic_delay();
    AT24C_SCL_H();
    at24c_iic_delay();
    AT24C_SCL_L();
    at24c_iic_delay();
    return dat;
}

/* 发送存储单元地址并等 ACK: 按 BSP_AT24C_ADDR_BYTES 发 1 或 2 字节,
 * 2 字节时高字节先发。返回 0=成功, 1=NACK */
static uint8_t at24c_send_addr(uint16_t addr)
{
#if (BSP_AT24C_ADDR_BYTES == 2)
    at24c_send_byte((uint8_t)(addr >> 8));      /* 地址高字节先发 */
    if (at24c_wait_ack()) {
        return 1;
    }
#endif
    at24c_send_byte((uint8_t)(addr & 0xFF));
    if (at24c_wait_ack()) {
        return 1;
    }
    return 0;
}

/* 等内部写周期结束(ACK 轮询法): 写周期内器件不应答, 先等 5ms(典型值),
 * 再反复发器件地址探测 ACK, 收到 ACK 表示写完成。
 * 带最大次数限制, 禁止死等。返回 0=完成, 1=超时 */
static uint8_t at24c_wait_write_cycle(void)
{
    uint16_t retry = AT24C_ACK_POLL_MAX;

    rt_thread_mdelay(5);
    while (retry--) {
        at24c_start();
        at24c_send_byte(BSP_AT24C_DEV_ADDR & 0xFE);     /* 器件地址+写位探测 */
        if (at24c_wait_ack() == 0) {
            at24c_stop();
            return 0;
        }
        at24c_stop();
        rt_thread_mdelay(1);
    }
    return 1;
}

/* EEPROM 初始化: SCL/SDA 推挽输出, 总线空闲为高电平 */
ret_code_t AT24C_Init(void)
{
    rcu_periph_clock_enable(BSP_AT24C_SCL_CLK);
    rcu_periph_clock_enable(BSP_AT24C_SDA_CLK);

    gpio_init(BSP_AT24C_SCL_GPIO, GPIO_MODE_OUT_PP, GPIO_OSPEED_50MHZ, BSP_AT24C_SCL_PIN);
    gpio_init(BSP_AT24C_SDA_GPIO, GPIO_MODE_OUT_PP, GPIO_OSPEED_50MHZ, BSP_AT24C_SDA_PIN);
    AT24C_SCL_H();
    AT24C_SDA_H();

    LOG_I("init done (addr=0x%02X, page=%d)", BSP_AT24C_DEV_ADDR, BSP_AT24C_PAGE_SIZE);
    return RET_OK;
}

/* 读 1 字节: 器件无应答返回 RET_ERR_HARDWARE */
ret_code_t AT24C_ReadByte(uint16_t addr, uint8_t *data)
{
    if (data == RT_NULL) {
        return RET_ERR_PARAM;
    }

    at24c_start();
    at24c_send_byte(BSP_AT24C_DEV_ADDR & 0xFE);         /* 器件地址+写位 */
    if (at24c_wait_ack()) {
        at24c_stop();
        LOG_E("device NACK while reading addr=0x%04X", addr);
        return RET_ERR_HARDWARE;
    }

    if (at24c_send_addr(addr)) {
        at24c_stop();
        LOG_E("memory addr NACK: 0x%04X", addr);
        return RET_ERR_HARDWARE;
    }

    at24c_start();                                      /* 重复起始, 转为读 */
    at24c_send_byte(BSP_AT24C_DEV_ADDR | 0x01);         /* 器件地址+读位 */
    if (at24c_wait_ack()) {
        at24c_stop();
        LOG_E("read command NACK");
        return RET_ERR_HARDWARE;
    }

    *data = at24c_recv_byte(1);                         /* 只读 1 字节: 回 NACK */
    at24c_stop();
    return RET_OK;
}

/* 写 1 字节, 写完等内部写周期结束 */
ret_code_t AT24C_WriteByte(uint16_t addr, uint8_t data)
{
    at24c_start();
    at24c_send_byte(BSP_AT24C_DEV_ADDR & 0xFE);
    if (at24c_wait_ack()) {
        at24c_stop();
        LOG_E("device NACK while writing addr=0x%04X", addr);
        return RET_ERR_HARDWARE;
    }

    if (at24c_send_addr(addr)) {
        at24c_stop();
        LOG_E("memory addr NACK: 0x%04X", addr);
        return RET_ERR_HARDWARE;
    }

    at24c_send_byte(data);
    if (at24c_wait_ack()) {
        at24c_stop();
        LOG_E("data NACK: addr=0x%04X", addr);
        return RET_ERR_HARDWARE;
    }

    at24c_stop();
    if (at24c_wait_write_cycle()) {
        LOG_E("write cycle timeout: addr=0x%04X", addr);
        return RET_ERR_TIMEOUT;
    }
    return RET_OK;
}

/* 连续读 len 字节 */
ret_code_t AT24C_Read(uint16_t addr, uint8_t *buf, uint16_t len)
{
    uint16_t i;

    if (buf == RT_NULL || len == 0) {
        return RET_ERR_PARAM;
    }

    at24c_start();
    at24c_send_byte(BSP_AT24C_DEV_ADDR & 0xFE);
    if (at24c_wait_ack()) {
        at24c_stop();
        LOG_E("device NACK while reading addr=0x%04X", addr);
        return RET_ERR_HARDWARE;
    }

    if (at24c_send_addr(addr)) {
        at24c_stop();
        LOG_E("memory addr NACK: 0x%04X", addr);
        return RET_ERR_HARDWARE;
    }

    at24c_start();                                      /* 重复起始, 转为读 */
    at24c_send_byte(BSP_AT24C_DEV_ADDR | 0x01);
    if (at24c_wait_ack()) {
        at24c_stop();
        LOG_E("read command NACK");
        return RET_ERR_HARDWARE;
    }

    for (i = 0; i < len; i++) {
        /* 最后一字节回 NACK, 其余回 ACK */
        buf[i] = at24c_recv_byte((i == (uint16_t)(len - 1)) ? 1 : 0);
    }
    at24c_stop();
    return RET_OK;
}

/* 连续写 len 字节(自动按页拆分跨页写)
 * 页写限制: 一次最多写 BSP_AT24C_PAGE_SIZE 字节且不能跨页,
 *           故按"当前页剩余空间"逐段拆分, 每段写完等内部写周期。 */
ret_code_t AT24C_Write(uint16_t addr, const uint8_t *buf, uint16_t len)
{
    uint16_t chunk;

    if (buf == RT_NULL || len == 0) {
        return RET_ERR_PARAM;
    }

    while (len) {
        /* 本段长度 = min(本页剩余字节数, 剩余待写字节数), 保证不跨页 */
        chunk = BSP_AT24C_PAGE_SIZE - (addr % BSP_AT24C_PAGE_SIZE);
        if (chunk > len) {
            chunk = len;
        }

        at24c_start();
        at24c_send_byte(BSP_AT24C_DEV_ADDR & 0xFE);
        if (at24c_wait_ack()) {
            at24c_stop();
            LOG_E("device NACK while writing addr=0x%04X", addr);
            return RET_ERR_HARDWARE;
        }

        if (at24c_send_addr(addr)) {
            at24c_stop();
            LOG_E("memory addr NACK: 0x%04X", addr);
            return RET_ERR_HARDWARE;
        }

        while (chunk--) {
            at24c_send_byte(*buf++);
            if (at24c_wait_ack()) {
                at24c_stop();
                LOG_E("data NACK: addr=0x%04X", addr);
                return RET_ERR_HARDWARE;
            }
            addr++;
            len--;
        }

        at24c_stop();
        if (at24c_wait_write_cycle()) {
            LOG_E("write cycle timeout: addr=0x%04X", addr);
            return RET_ERR_TIMEOUT;
        }
    }
    return RET_OK;
}
