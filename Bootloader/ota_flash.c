#include "ota_flash.h"
#include "gd32f30x.h"
#include <stddef.h>

/*************************************************************************/
/* ota_flash.c —— OTA 底层能力实现: CRC32 / 内部 Flash / 元数据 / 镜像校验   */
/*                                                                       */
/*  依赖: GD32F30x 标准库 FMC, 不依赖 RT-Thread, 可被 Bootloader 与 APP 共用 */
/*  元数据双页轮换: 每次写"非当前最新"的那一页, seq 递增; 上电取 seq 较大的  */
/*  有效记录。写新页中途掉电, 旧页仍完整, 不会丢升级状态。                   */
/*************************************************************************/

#define OTA_FMC_TIMEOUT     0x00FFFFFFU
#define OTA_SRAM_START      0x20000000U
#define OTA_SRAM_END        0x2000C000U     /* 48KB SRAM */

/* 最近一次 OTA_MetaRead 命中的物理页, 供 OTA_MetaWrite 选择另一页 */
static uint32_t s_meta_page = 0U;

/*-----------------------------------------------------------------------*/
/* Modbus CRC16 (0xA001), 与 app_modbus/app_wifi 同算法, 仅用于元数据自检  */
/*-----------------------------------------------------------------------*/
static uint16_t ota_crc16(const uint8_t *buf, uint32_t len)
{
    uint16_t crc = 0xFFFFU;
    uint32_t i;
    uint8_t  j;

    for (i = 0U; i < len; i++)
    {
        crc = (uint16_t)(crc ^ buf[i]);
        for (j = 0U; j < 8U; j++)
        {
            if ((crc & 1U) != 0U)
            {
                crc = (uint16_t)((crc >> 1) ^ 0xA001U);
            }
            else
            {
                crc >>= 1;
            }
        }
    }
    return crc;
}

/*-----------------------------------------------------------------------*/
/* CRC32: 半字节查表(16 项), 比逐位算法快约 4 倍, 表小不占 Flash            */
/*-----------------------------------------------------------------------*/
static const uint32_t s_crc32_table[16] =
{
    0x00000000U, 0x1DB71064U, 0x3B6E20C8U, 0x26D930ACU,
    0x76DC4190U, 0x6B6B51F4U, 0x4DB26158U, 0x5005713CU,
    0xEDB88320U, 0xF00F9344U, 0xD6D6A3E8U, 0xCB61B38CU,
    0x9B64C2B0U, 0x86D3D2D4U, 0xA00AE278U, 0xBDBDF21CU
};

uint32_t OTA_Crc32Start(void)
{
    return 0xFFFFFFFFU;
}

uint32_t OTA_Crc32Update(uint32_t crc, const uint8_t *buf, uint32_t len)
{
    while (len-- != 0U)
    {
        crc ^= *buf++;
        crc = (crc >> 4) ^ s_crc32_table[crc & 0x0FU];
        crc = (crc >> 4) ^ s_crc32_table[crc & 0x0FU];
    }
    return crc;
}

uint32_t OTA_Crc32Finish(uint32_t crc)
{
    return ~crc;
}

uint32_t OTA_Crc32(const uint8_t *buf, uint32_t len)
{
    return OTA_Crc32Finish(OTA_Crc32Update(OTA_Crc32Start(), buf, len));
}

uint32_t OTA_Crc32Flash(uint32_t addr, uint32_t len)
{
    uint32_t crc = OTA_Crc32Start();
    uint32_t i = 0U;
    const uint8_t *p = (const uint8_t *)addr;

    while ((i + 4U) <= len)
    {
        crc = OTA_Crc32Update(crc, &p[i], 4U);
        i += 4U;
    }
    if (i < len)
    {
        crc = OTA_Crc32Update(crc, &p[i], len - i);
    }
    return OTA_Crc32Finish(crc);
}

/*-----------------------------------------------------------------------*/
/* 擦除: size 按页向上取整, 页内任意偏移均可                              */
/*-----------------------------------------------------------------------*/
int OTA_FlashErase(uint32_t addr, uint32_t size)
{
    uint32_t start;
    uint32_t end;
    uint32_t page;
    int ok = 1;

    if (size == 0U)
    {
        return 1;
    }

    start = addr & ~(OTA_PAGE_SIZE - 1U);
    end = (addr + size + OTA_PAGE_SIZE - 1U) & ~(OTA_PAGE_SIZE - 1U);

    fmc_unlock();
    for (page = start; page < end; page += OTA_PAGE_SIZE)
    {
        fmc_flag_clear(FMC_FLAG_BANK0_END | FMC_FLAG_BANK0_WPERR | FMC_FLAG_BANK0_PGERR);
        if (fmc_page_erase(page) != FMC_READY)
        {
            ok = 0;
            break;
        }
    }
    fmc_lock();
    return ok;
}

/*-----------------------------------------------------------------------*/
/* 按 32 位字写入(不足 4 字节尾部补 0xFF), 写后回读比对                    */
/*-----------------------------------------------------------------------*/
int OTA_FlashWrite(uint32_t addr, const uint8_t *buf, uint32_t len)
{
    uint32_t offset = 0U;
    int ok = 1;

    if ((buf == NULL) || ((addr & 0x3U) != 0U))
    {
        return 0;
    }

    fmc_unlock();
    while (offset < len)
    {
        uint32_t word = 0xFFFFFFFFU;
        uint32_t i;

        for (i = 0U; i < 4U; i++)
        {
            if ((offset + i) < len)
            {
                ((uint8_t *)&word)[i] = buf[offset + i];
            }
        }

        fmc_flag_clear(FMC_FLAG_BANK0_END | FMC_FLAG_BANK0_WPERR | FMC_FLAG_BANK0_PGERR);
        if (fmc_word_program(addr + offset, word) != FMC_READY)
        {
            ok = 0;
            break;
        }
        offset += 4U;
    }
    fmc_lock();

    if (ok == 0)
    {
        return 0;
    }

    for (offset = 0U; offset < len; offset++)
    {
        if (*(const volatile uint8_t *)(addr + offset) != buf[offset])
        {
            return 0;
        }
    }
    return 1;
}

/*-----------------------------------------------------------------------*/
/* 元数据有效性: 魔数 + 布局版本 + 状态范围 + crc16 四项全对               */
/*-----------------------------------------------------------------------*/
static int ota_meta_valid(const ota_meta_t *meta)
{
    uint16_t crc;

    if ((meta->magic != OTA_META_MAGIC) || (meta->layout_ver != OTA_META_VERSION))
    {
        return 0;
    }
    if (meta->state > OTA_STATE_FAILED)
    {
        return 0;
    }

    crc = meta->crc16;
    return (ota_crc16((const uint8_t *)meta, (uint32_t)offsetof(ota_meta_t, crc16)) == crc) ? 1 : 0;
}

int OTA_MetaRead(ota_meta_t *meta)
{
    const ota_meta_t *m0 = (const ota_meta_t *)OTA_META_ADDR0;
    const ota_meta_t *m1 = (const ota_meta_t *)OTA_META_ADDR1;
    int v0;
    int v1;

    if (meta == NULL)
    {
        return 0;
    }

    v0 = ota_meta_valid(m0);
    v1 = ota_meta_valid(m1);

    if ((v0 == 0) && (v1 == 0))
    {
        s_meta_page = 0U;
        return 0;
    }

    if ((v0 != 0) && ((v1 == 0) || (m0->seq >= m1->seq)))
    {
        *meta = *m0;
        s_meta_page = OTA_META_ADDR0;
    }
    else
    {
        *meta = *m1;
        s_meta_page = OTA_META_ADDR1;
    }
    return 1;
}

int OTA_MetaWrite(ota_meta_t *meta)
{
    ota_meta_t cur;
    uint32_t target;
    int has_cur;

    if (meta == NULL)
    {
        return 0;
    }

    has_cur = OTA_MetaRead(&cur);
    if (has_cur != 0)
    {
        target = (s_meta_page == OTA_META_ADDR0) ? OTA_META_ADDR1 : OTA_META_ADDR0;
        meta->seq = cur.seq + 1U;
    }
    else
    {
        target = OTA_META_ADDR0;
        meta->seq = 1U;
    }

    meta->magic = OTA_META_MAGIC;
    meta->layout_ver = OTA_META_VERSION;
    meta->crc16 = ota_crc16((const uint8_t *)meta, (uint32_t)offsetof(ota_meta_t, crc16));

    if (OTA_FlashErase(target, OTA_PAGE_SIZE) == 0)
    {
        return 0;
    }
    if (OTA_FlashWrite(target, (const uint8_t *)meta, (uint32_t)sizeof(ota_meta_t)) == 0)
    {
        return 0;
    }

    /* 回读确认: 取到的最新记录必须是刚写的这条 */
    if (OTA_MetaRead(&cur) == 0)
    {
        return 0;
    }
    return (cur.seq == meta->seq) ? 1 : 0;
}

/*-----------------------------------------------------------------------*/
/* 镜像向量表合法性: 初始 MSP 落在 SRAM, 复位向量落在本槽区间且为 Thumb    */
/*-----------------------------------------------------------------------*/
int OTA_ImageSane(uint32_t addr)
{
    uint32_t sp = *(const volatile uint32_t *)addr;
    uint32_t pc = *(const volatile uint32_t *)(addr + 4U);

    if ((sp < OTA_SRAM_START) || (sp > OTA_SRAM_END))
    {
        return 0;
    }
    if ((pc < addr) || (pc >= (addr + OTA_SLOT_SIZE)))
    {
        return 0;
    }
    if ((pc & 1U) == 0U)
    {
        return 0;
    }
    return 1;
}

int OTA_ImageVerify(uint32_t addr, uint32_t size, uint32_t crc32)
{
    if ((size == 0U) || (size > OTA_SLOT_SIZE))
    {
        return 0;
    }
    return (OTA_Crc32Flash(addr, size) == crc32) ? 1 : 0;
}
