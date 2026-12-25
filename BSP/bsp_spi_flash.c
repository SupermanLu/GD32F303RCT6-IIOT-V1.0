/*************************************************************************/
/* bsp_spi_flash.c —— SPI NOR Flash 驱动 (SPI0 + W25Qxx 兼容命令集)      */
/*                                                                       */
/* 硬件: SPI0, SCK=PA5  MISO=PA6  MOSI=PA7, /CS 由普通 IO 手动控制        */
/* 模式: 主机/全双工/8 位/MSB 先/软件 NSS/模式 0(CPOL=0, CPHA=0)/PCLK2 1/8 */
/* 命令: 0x9F 读 ID  0x03 普通读  0x06 写使能  0x02 页编程               */
/*       0x20 扇区擦除(4KB)  0x05 读状态寄存器(bit0=BUSY)                */
/*                                                                       */
/* ★条件编译: 板上 /CS 未接 MCU, board_config.h 中 BSP_SPI_FLASH_CS_GPIO  */
/*   处于注释状态, 此时本文件除注释外不产生任何代码(整个实现被 #ifdef 包  */
/*   裹)。飞线/改版后填入 CS 引脚并取消注释即可自动参与编译。              */
/*************************************************************************/

#define BSP_LOG_TAG "bsp.spi.flash"

#include "bsp_spi_flash.h"
#include "board_config.h"

#ifdef BSP_SPI_FLASH_CS_GPIO

/* W25Qxx 命令集 */
#define SPI_FLASH_CMD_WREN      0x06    /* 写使能 */
#define SPI_FLASH_CMD_READ      0x03    /* 普通读 */
#define SPI_FLASH_CMD_PP        0x02    /* 页编程 */
#define SPI_FLASH_CMD_SE        0x20    /* 扇区擦除(4KB) */
#define SPI_FLASH_CMD_RDSR      0x05    /* 读状态寄存器 */
#define SPI_FLASH_CMD_JEDEC_ID  0x9F    /* 读 JEDEC ID */

#define SPI_FLASH_SR_BUSY       0x01    /* 状态寄存器 bit0: 忙标志 */
#define SPI_FLASH_PAGE_SIZE     256     /* 页大小(字节) */
#define SPI_FLASH_BUSY_TIMEOUT  1000    /* 忙等待超时次数(每次 1ms, 扇区擦除约需 400ms) */
#define SPI_FLASH_FLAG_TIMEOUT  0xFFFF  /* TBE/RBNE 标志等待超时计数 */

/* CS 片选控制(手动, 对应 SPI_NSS_SOFT) */
#define SPI_FLASH_CS_LOW()      gpio_bit_reset(BSP_SPI_FLASH_CS_GPIO, BSP_SPI_FLASH_CS_PIN)
#define SPI_FLASH_CS_HIGH()     gpio_bit_set(BSP_SPI_FLASH_CS_GPIO, BSP_SPI_FLASH_CS_PIN)

/* SPI 全双工收发 1 字节: 等 TBE -> 写数据 -> 等 RBNE -> 读数据。
 * rx 为 RT_NULL 时只发送并丢弃返回值。标志等待带超时计数, 禁止死等。 */
static ret_code_t spi_flash_rw_byte(uint8_t tx, uint8_t *rx)
{
    uint32_t timeout_cnt;
    uint8_t val;

    timeout_cnt = SPI_FLASH_FLAG_TIMEOUT;
    while (spi_i2s_flag_get(BSP_SPI_FLASH_SPI, SPI_FLAG_TBE) == RESET) {
        if (--timeout_cnt == 0) {
            return RET_ERR_TIMEOUT;
        }
    }
    spi_i2s_data_transmit(BSP_SPI_FLASH_SPI, (uint16_t)tx);

    timeout_cnt = SPI_FLASH_FLAG_TIMEOUT;
    while (spi_i2s_flag_get(BSP_SPI_FLASH_SPI, SPI_FLAG_RBNE) == RESET) {
        if (--timeout_cnt == 0) {
            return RET_ERR_TIMEOUT;
        }
    }
    val = (uint8_t)spi_i2s_data_receive(BSP_SPI_FLASH_SPI);
    if (rx != RT_NULL) {
        *rx = val;
    }
    return RET_OK;
}

/* 发送哑字节并读回 1 字节 */
static ret_code_t spi_flash_read_byte(uint8_t *val)
{
    return spi_flash_rw_byte(0xFF, val);
}

/* 写使能(0x06): 页编程/擦除前必须先发 */
static ret_code_t spi_flash_write_enable(void)
{
    ret_code_t ret;

    SPI_FLASH_CS_LOW();
    ret = spi_flash_rw_byte(SPI_FLASH_CMD_WREN, RT_NULL);
    SPI_FLASH_CS_HIGH();
    return ret;
}

/* 等内部操作完成: 轮询状态寄存器(0x05)的 BUSY 位(bit0),
 * 每次间隔 1ms, 总超时 SPI_FLASH_BUSY_TIMEOUT 次 */
static ret_code_t spi_flash_wait_busy(void)
{
    uint32_t timeout_cnt = SPI_FLASH_BUSY_TIMEOUT;
    uint8_t status;
    ret_code_t ret;

    while (timeout_cnt--) {
        SPI_FLASH_CS_LOW();
        ret = spi_flash_rw_byte(SPI_FLASH_CMD_RDSR, RT_NULL);
        if (ret == RET_OK) {
            ret = spi_flash_read_byte(&status);
        }
        SPI_FLASH_CS_HIGH();

        if (ret != RET_OK) {
            return ret;
        }
        if ((status & SPI_FLASH_SR_BUSY) == 0) {
            return RET_OK;              /* BUSY=0, 操作完成 */
        }
        rt_thread_mdelay(1);
    }
    return RET_ERR_TIMEOUT;
}

/* SPI0 + GPIO 初始化: SCK/MOSI 复用推挽, MISO 浮空输入, CS 推挽输出(空闲高) */
ret_code_t SPI_Flash_Init(void)
{
    spi_parameter_struct spi_init_struct;

    rcu_periph_clock_enable(BSP_SPI_FLASH_GPIO_CLK);
    rcu_periph_clock_enable(BSP_SPI_FLASH_CLK);

    gpio_init(BSP_SPI_FLASH_SCK_GPIO, GPIO_MODE_AF_PP, GPIO_OSPEED_50MHZ, BSP_SPI_FLASH_SCK_PIN);
    gpio_init(BSP_SPI_FLASH_MOSI_GPIO, GPIO_MODE_AF_PP, GPIO_OSPEED_50MHZ, BSP_SPI_FLASH_MOSI_PIN);
    gpio_init(BSP_SPI_FLASH_MISO_GPIO, GPIO_MODE_IN_FLOATING, GPIO_OSPEED_50MHZ, BSP_SPI_FLASH_MISO_PIN);

    gpio_init(BSP_SPI_FLASH_CS_GPIO, GPIO_MODE_OUT_PP, GPIO_OSPEED_50MHZ, BSP_SPI_FLASH_CS_PIN);
    SPI_FLASH_CS_HIGH();

    spi_struct_para_init(&spi_init_struct);
    spi_init_struct.device_mode          = SPI_MASTER;
    spi_init_struct.trans_mode           = SPI_TRANSMODE_FULLDUPLEX;
    spi_init_struct.frame_size           = SPI_FRAMESIZE_8BIT;
    spi_init_struct.nss                  = SPI_NSS_SOFT;
    spi_init_struct.endian               = SPI_ENDIAN_MSB;
    spi_init_struct.clock_polarity_phase = SPI_CK_PL_LOW_PH_1EDGE;   /* 模式 0 */
    spi_init_struct.prescale             = SPI_PSC_8;
    spi_init(BSP_SPI_FLASH_SPI, &spi_init_struct);

    spi_enable(BSP_SPI_FLASH_SPI);

    LOG_I("init done");
    return RET_OK;
}

/* 读 JEDEC ID(0x9F), 如 W25Q64=0xEF4017; 全 0/全 1 视为器件无应答 */
ret_code_t SPI_Flash_ReadID(uint32_t *id)
{
    uint8_t raw[3];
    uint8_t i;
    uint32_t id_val;
    ret_code_t ret;

    if (id == RT_NULL) {
        return RET_ERR_PARAM;
    }

    SPI_FLASH_CS_LOW();
    ret = spi_flash_rw_byte(SPI_FLASH_CMD_JEDEC_ID, RT_NULL);
    for (i = 0; (i < 3) && (ret == RET_OK); i++) {
        ret = spi_flash_read_byte(&raw[i]);
    }
    SPI_FLASH_CS_HIGH();

    if (ret != RET_OK) {
        LOG_E("read ID failed, ret=%d", (int)ret);
        return ret;
    }

    id_val = ((uint32_t)raw[0] << 16) | ((uint32_t)raw[1] << 8) | (uint32_t)raw[2];
    if ((id_val == 0x000000) || (id_val == 0xFFFFFF)) {
        LOG_E("no response, id=0x%06X", id_val);
        return RET_ERR_HARDWARE;
    }

    *id = id_val;
    LOG_I("JEDEC ID=0x%06X", id_val);
    return RET_OK;
}

/* 普通读(0x03): 从 addr 起连续读 len 字节, 无跨页限制 */
ret_code_t SPI_Flash_Read(uint32_t addr, uint8_t *buf, uint32_t len)
{
    uint32_t i;
    ret_code_t ret;

    if ((buf == RT_NULL) || (len == 0)) {
        return RET_ERR_PARAM;
    }

    SPI_FLASH_CS_LOW();
    ret = spi_flash_rw_byte(SPI_FLASH_CMD_READ, RT_NULL);
    if (ret == RET_OK) {
        ret = spi_flash_rw_byte((uint8_t)(addr >> 16), RT_NULL);    /* 24 位地址, 高字节先发 */
    }
    if (ret == RET_OK) {
        ret = spi_flash_rw_byte((uint8_t)(addr >> 8), RT_NULL);
    }
    if (ret == RET_OK) {
        ret = spi_flash_rw_byte((uint8_t)addr, RT_NULL);
    }
    for (i = 0; (i < len) && (ret == RET_OK); i++) {
        ret = spi_flash_read_byte(&buf[i]);
    }
    SPI_FLASH_CS_HIGH();

    if (ret != RET_OK) {
        LOG_E("read failed, addr=0x%06X ret=%d", addr, (int)ret);
    }
    return ret;
}

/* 扇区擦除(0x20, 4KB): 擦除 addr 所在整个扇区 */
ret_code_t SPI_Flash_EraseSector(uint32_t addr)
{
    ret_code_t ret;

    ret = spi_flash_write_enable();
    if (ret != RET_OK) {
        LOG_E("write enable failed, ret=%d", (int)ret);
        return ret;
    }

    SPI_FLASH_CS_LOW();
    ret = spi_flash_rw_byte(SPI_FLASH_CMD_SE, RT_NULL);
    if (ret == RET_OK) {
        ret = spi_flash_rw_byte((uint8_t)(addr >> 16), RT_NULL);
    }
    if (ret == RET_OK) {
        ret = spi_flash_rw_byte((uint8_t)(addr >> 8), RT_NULL);
    }
    if (ret == RET_OK) {
        ret = spi_flash_rw_byte((uint8_t)addr, RT_NULL);
    }
    SPI_FLASH_CS_HIGH();

    if (ret != RET_OK) {
        LOG_E("erase command failed, addr=0x%06X ret=%d", addr, (int)ret);
        return ret;
    }

    ret = spi_flash_wait_busy();
    if (ret != RET_OK) {
        LOG_E("erase timeout, addr=0x%06X", addr);
    } else {
        LOG_D("erase done, addr=0x%06X", addr);
    }
    return ret;
}

/* 页编程(0x02): len<=256 且不得跨页, 跨页直接判参数错误(由 SPI_Flash_Write 拆分) */
ret_code_t SPI_Flash_WritePage(uint32_t addr, const uint8_t *buf, uint16_t len)
{
    uint16_t i;
    ret_code_t ret;

    if ((buf == RT_NULL) || (len == 0) || (len > SPI_FLASH_PAGE_SIZE)) {
        return RET_ERR_PARAM;
    }
    if (len > (SPI_FLASH_PAGE_SIZE - (addr & 0xFF))) {
        LOG_E("cross page: addr=0x%06X len=%d", addr, (int)len);
        return RET_ERR_PARAM;
    }

    ret = spi_flash_write_enable();
    if (ret != RET_OK) {
        LOG_E("write enable failed, ret=%d", (int)ret);
        return ret;
    }

    SPI_FLASH_CS_LOW();
    ret = spi_flash_rw_byte(SPI_FLASH_CMD_PP, RT_NULL);
    if (ret == RET_OK) {
        ret = spi_flash_rw_byte((uint8_t)(addr >> 16), RT_NULL);
    }
    if (ret == RET_OK) {
        ret = spi_flash_rw_byte((uint8_t)(addr >> 8), RT_NULL);
    }
    if (ret == RET_OK) {
        ret = spi_flash_rw_byte((uint8_t)addr, RT_NULL);
    }
    for (i = 0; (i < len) && (ret == RET_OK); i++) {
        ret = spi_flash_rw_byte(buf[i], RT_NULL);
    }
    SPI_FLASH_CS_HIGH();

    if (ret != RET_OK) {
        LOG_E("page program failed, addr=0x%06X ret=%d", addr, (int)ret);
        return ret;
    }

    ret = spi_flash_wait_busy();
    if (ret != RET_OK) {
        LOG_E("program timeout, addr=0x%06X", addr);
    }
    return ret;
}

/* 通用写: 从 addr 起写 len 字节, 自动按页边界拆分。注意本函数不含擦除,
 * 调用前必须先擦除对应扇区(NOR Flash 只能把 1 写成 0)。 */
ret_code_t SPI_Flash_Write(uint32_t addr, const uint8_t *buf, uint32_t len)
{
    uint16_t chunk;
    ret_code_t ret;

    if ((buf == RT_NULL) || (len == 0)) {
        return RET_ERR_PARAM;
    }

    while (len) {
        /* 本段长度 = min(本页剩余字节数, 剩余待写字节数) */
        chunk = (uint16_t)(SPI_FLASH_PAGE_SIZE - (addr & 0xFF));
        if (chunk > len) {
            chunk = (uint16_t)len;
        }

        ret = SPI_Flash_WritePage(addr, buf, chunk);
        if (ret != RET_OK) {
            LOG_E("write failed, addr=0x%06X ret=%d", addr, (int)ret);
            return ret;
        }

        addr += chunk;
        buf  += chunk;
        len  -= chunk;
    }
    return RET_OK;
}

#else
/* BSP_SPI_FLASH_CS_GPIO 未定义: /CS 硬件未连接 MCU, 驱动整体不编译。
 * 启用方法: 飞线/改版后在 board_config.h 中填入 CS 引脚并取消注释。 */
#endif /* BSP_SPI_FLASH_CS_GPIO */
