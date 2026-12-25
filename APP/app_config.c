#define BSP_LOG_TAG             "app.config"
#include "app_config.h"

/*************************************************************************/
/* app_config.c —— 网关配置持久化 (AT24C02 EEPROM)                         */
/*                                                                       */
/* 设计要点:                                                              */
/*   1. 静态互斥锁保护内存副本(不用动态内存, 符合网关长期运行防碎片要求)    */
/*   2. 记录 = 魔数 + 版本 + 配置 + CRC16, 任一不符即回退默认值并重写盘    */
/*   3. 运行期修改走 FinSH `cfg` 命令; 地址/采样周期即时生效, 波特率与      */
/*      继电器上电态在下次上电时生效                                       */
/*   4. APP 层铁律: 只包含 bsp_*.h 与 RT-Thread 头, 不出现 gd32f30x.h       */
/*************************************************************************/

#include <rtthread.h>
#include <finsh.h>
#include <string.h>
#include "bsp_at24c.h"

/* EEPROM 存储布局(与 app_config.h 注释一致)
 *   A/B 双槽轮换写: 每次保存写到"非当前"槽并 seq+1, 上电取 seq 较新的有效槽。
 *   写新槽过程中掉电, 旧槽仍完整可回退 -> 配置不会丢。 */
#define APP_CFG_SLOT0_ADDR      0x0000U
#define APP_CFG_SLOT1_ADDR      0x0020U
#define APP_CFG_SLOT_STRIDE     0x0020U
#define APP_CFG_MAGIC           0x4744U     /* 'G''D' */
#define APP_CFG_VERSION         4U          /* v4: A/B 双槽 + seq */
#define APP_CFG_RECORD_LEN      20U

#define APP_CFG_ITEM_ADDR       3U          /* 各字段在记录中的偏移 */
#define APP_CFG_ITEM_BAUD       4U          /* u32, 小端 4 字节 */
#define APP_CFG_ITEM_RELAY      8U
#define APP_CFG_ITEM_PERIOD     9U
#define APP_CFG_ITEM_RULE       10U         /* 边缘联动规则使能 */
#define APP_CFG_ITEM_THRESH     11U         /* 光照阈值 u16, 小端 */
#define APP_CFG_ITEM_SEQ        14U         /* 轮换序号 u16, 小端 */
#define APP_CFG_CRC_OFFSET      18U         /* CRC 覆盖 [0..17] 共 18 字节 */

static struct rt_mutex cfg_mutex;           /* 静态互斥锁对象 */
static app_cfg_t        g_cfg;              /* 内存副本(权威值) */
static uint16_t         g_seq = 0;          /* 当前有效记录的序号 */
static uint8_t          g_active_slot = 0;  /* 当前有效槽: 0/1 */
static rt_bool_t        cfg_ready = RT_FALSE;

/* CRC16: 多项式 0xA001, 与 Modbus RTU / ESP 帧协议同算法 */
static uint16_t cfg_crc16(const uint8_t *buf, uint16_t len)
{
    uint16_t crc = 0xFFFFU;
    uint16_t i;
    uint8_t  bit;

    for (i = 0; i < len; i++)
    {
        crc ^= buf[i];
        for (bit = 0; bit < 8U; bit++)
        {
            if (crc & 0x0001U)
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

/* 波特率白名单: RS485 通道只允许标准档位, 防止写错导致失联 */
static rt_bool_t cfg_baud_valid(uint32_t baud)
{
    switch (baud)
    {
    case 9600:
    case 19200:
    case 38400:
    case 57600:
    case 115200:
        return RT_TRUE;

    default:
        return RT_FALSE;
    }
}

/* 全字段范围校验 */
static rt_bool_t cfg_valid(const app_cfg_t *cfg)
{
    if ((cfg->modbus_addr < 1U) || (cfg->modbus_addr > 247U))
    {
        return RT_FALSE;
    }
    if (cfg_baud_valid(cfg->modbus_baud) != RT_TRUE)
    {
        return RT_FALSE;
    }
    if (cfg->relay_boot > 1U)
    {
        return RT_FALSE;
    }
    if ((cfg->sensor_period_s < 1U) || (cfg->sensor_period_s > 60U))
    {
        return RT_FALSE;
    }
    if (cfg->rule_enable > 1U)
    {
        return RT_FALSE;
    }
    if (cfg->light_threshold > 4095U)
    {
        return RT_FALSE;                    /* ADC 12 位量程外 */
    }
    return RT_TRUE;
}

/* 内存副本整体替换(加锁), 同时更新序号/有效槽 */
static void cfg_store_all(const app_cfg_t *cfg, uint16_t seq, uint8_t slot)
{
    if (cfg_ready == RT_TRUE)
    {
        rt_mutex_take(&cfg_mutex, RT_WAITING_FOREVER);
    }
    g_cfg = *cfg;
    g_seq = seq;
    g_active_slot = slot;
    if (cfg_ready == RT_TRUE)
    {
        rt_mutex_release(&cfg_mutex);
    }
}

/* 取当前序号/有效槽(加锁) */
static void cfg_get_seq_slot(uint16_t *seq, uint8_t *slot)
{
    if (cfg_ready == RT_TRUE)
    {
        rt_mutex_take(&cfg_mutex, RT_WAITING_FOREVER);
    }
    *seq = g_seq;
    *slot = g_active_slot;
    if (cfg_ready == RT_TRUE)
    {
        rt_mutex_release(&cfg_mutex);
    }
}

/* 配置 -> EEPROM 记录(含 seq 与 CRC) */
static void cfg_pack(const app_cfg_t *cfg, uint16_t seq, uint8_t *buf)
{
    uint16_t crc;

    buf[0] = (uint8_t)(APP_CFG_MAGIC & 0xFFU);
    buf[1] = (uint8_t)(APP_CFG_MAGIC >> 8);
    buf[2] = APP_CFG_VERSION;
    buf[APP_CFG_ITEM_ADDR]      = cfg->modbus_addr;
    buf[APP_CFG_ITEM_BAUD]      = (uint8_t)(cfg->modbus_baud & 0xFFU);
    buf[APP_CFG_ITEM_BAUD + 1U] = (uint8_t)((cfg->modbus_baud >> 8) & 0xFFU);
    buf[APP_CFG_ITEM_BAUD + 2U] = (uint8_t)((cfg->modbus_baud >> 16) & 0xFFU);
    buf[APP_CFG_ITEM_BAUD + 3U] = (uint8_t)((cfg->modbus_baud >> 24) & 0xFFU);
    buf[APP_CFG_ITEM_RELAY]     = cfg->relay_boot;
    buf[APP_CFG_ITEM_PERIOD]    = cfg->sensor_period_s;
    buf[APP_CFG_ITEM_RULE]      = cfg->rule_enable;
    buf[APP_CFG_ITEM_THRESH]    = (uint8_t)(cfg->light_threshold & 0xFFU);
    buf[APP_CFG_ITEM_THRESH + 1U] = (uint8_t)(cfg->light_threshold >> 8);
    buf[13] = 0U;                           /* 保留字节, 参与 CRC 便于日后启用 */
    buf[APP_CFG_ITEM_SEQ]       = (uint8_t)(seq & 0xFFU);
    buf[APP_CFG_ITEM_SEQ + 1U]  = (uint8_t)(seq >> 8);
    buf[16] = 0U;                           /* 保留 */
    buf[17] = 0U;                           /* 保留 */

    crc = cfg_crc16(buf, APP_CFG_CRC_OFFSET);
    buf[APP_CFG_CRC_OFFSET]      = (uint8_t)(crc & 0xFFU);
    buf[APP_CFG_CRC_OFFSET + 1U] = (uint8_t)(crc >> 8);
}

/* EEPROM 记录 -> 配置; 魔数/版本/CRC/范围任一不符返回 RT_FALSE */
static rt_bool_t cfg_unpack(const uint8_t *buf, app_cfg_t *cfg, uint16_t *seq)
{
    uint16_t magic;
    uint16_t crc_recv;
    uint16_t crc_calc;

    magic    = (uint16_t)((uint16_t)buf[0] | ((uint16_t)buf[1] << 8));
    crc_recv = (uint16_t)((uint16_t)buf[APP_CFG_CRC_OFFSET] |
                          ((uint16_t)buf[APP_CFG_CRC_OFFSET + 1U] << 8));
    crc_calc = cfg_crc16(buf, APP_CFG_CRC_OFFSET);

    if ((magic != APP_CFG_MAGIC) || (buf[2] != APP_CFG_VERSION) || (crc_recv != crc_calc))
    {
        return RT_FALSE;
    }

    cfg->modbus_addr     = buf[APP_CFG_ITEM_ADDR];
    cfg->modbus_baud     = (uint32_t)buf[APP_CFG_ITEM_BAUD] |
                           ((uint32_t)buf[APP_CFG_ITEM_BAUD + 1U] << 8) |
                           ((uint32_t)buf[APP_CFG_ITEM_BAUD + 2U] << 16) |
                           ((uint32_t)buf[APP_CFG_ITEM_BAUD + 3U] << 24);
    cfg->relay_boot      = buf[APP_CFG_ITEM_RELAY];
    cfg->sensor_period_s = buf[APP_CFG_ITEM_PERIOD];
    cfg->rule_enable     = buf[APP_CFG_ITEM_RULE];
    cfg->light_threshold = (uint16_t)((uint16_t)buf[APP_CFG_ITEM_THRESH] |
                                      ((uint16_t)buf[APP_CFG_ITEM_THRESH + 1U] << 8));
    *seq = (uint16_t)((uint16_t)buf[APP_CFG_ITEM_SEQ] |
                      ((uint16_t)buf[APP_CFG_ITEM_SEQ + 1U] << 8));

    return cfg_valid(cfg);
}

/* 初始化: 读 EEPROM, 无效则写默认值 */
/* 初始化: 读 A/B 双槽, 选 seq 较新的有效记录; 都无效则写默认 */
ret_code_t App_ConfigInit(void)
{
    uint8_t    buf0[APP_CFG_RECORD_LEN];
    uint8_t    buf1[APP_CFG_RECORD_LEN];
    app_cfg_t  c0;
    app_cfg_t  c1;
    app_cfg_t  def;
    uint16_t   s0 = 0;
    uint16_t   s1 = 0;
    rt_bool_t  ok0;
    rt_bool_t  ok1;
    uint8_t    use_slot;
    uint16_t   use_seq;
    const app_cfg_t *use_cfg;
    ret_code_t ret;

    def.modbus_addr     = APP_CFG_DEFAULT_ADDR;
    def.modbus_baud     = APP_CFG_DEFAULT_BAUD;
    def.relay_boot      = APP_CFG_DEFAULT_RELAY_BOOT;
    def.sensor_period_s = APP_CFG_DEFAULT_PERIOD_S;
    def.rule_enable     = APP_CFG_DEFAULT_RULE_ENABLE;
    def.light_threshold = APP_CFG_DEFAULT_LIGHT_THRESH;

    g_cfg = def;                            /* 先放默认值: 后续任何失败都有可用配置 */
    rt_mutex_init(&cfg_mutex, "cfg", RT_IPC_FLAG_PRIO);
    cfg_ready = RT_TRUE;

    if (AT24C_Init() != RET_OK)
    {
        LOG_E("at24c init failed, use defaults");
        return RET_ERR_HARDWARE;
    }

    ok0 = (AT24C_Read(APP_CFG_SLOT0_ADDR, buf0, APP_CFG_RECORD_LEN) == RET_OK) &&
          (cfg_unpack(buf0, &c0, &s0) == RT_TRUE);
    ok1 = (AT24C_Read(APP_CFG_SLOT1_ADDR, buf1, APP_CFG_RECORD_LEN) == RET_OK) &&
          (cfg_unpack(buf1, &c1, &s1) == RT_TRUE);

    if ((ok0 == RT_TRUE) || (ok1 == RT_TRUE))
    {
        if ((ok0 == RT_TRUE) && (ok1 == RT_TRUE))
        {
            /* 序号回绕安全比较: 有符号差 >= 0 视为 s0 更新 */
            use_slot = ((int16_t)(s0 - s1) >= 0) ? 0U : 1U;
        }
        else
        {
            use_slot = (ok0 == RT_TRUE) ? 0U : 1U;
        }

        use_cfg = (use_slot == 0U) ? &c0 : &c1;
        use_seq = (use_slot == 0U) ? s0 : s1;
        cfg_store_all(use_cfg, use_seq, use_slot);

        LOG_I("loaded: slot=%u seq=%u addr=%u baud=%u relay_boot=%u period=%us rule=%u thresh=%u",
              use_slot, use_seq, use_cfg->modbus_addr, use_cfg->modbus_baud,
              use_cfg->relay_boot, use_cfg->sensor_period_s,
              use_cfg->rule_enable, use_cfg->light_threshold);
        return RET_OK;
    }

    LOG_W("config blank/invalid (both slots), write defaults");
    g_cfg = def;
    g_seq = 0U;
    g_active_slot = 0U;
    ret = App_ConfigSave(&def);             /* 首次上电: 默认值写入另一槽 */
    if (ret != RET_OK)
    {
        LOG_E("write defaults failed (ret=%d)", (int)ret);
        return ret;
    }
    return RET_OK;
}

/* 取快照(互斥保护) */
void App_ConfigSnapshot(app_cfg_t *out)
{
    if (out == RT_NULL)
    {
        return;
    }

    if (cfg_ready == RT_TRUE)
    {
        rt_mutex_take(&cfg_mutex, RT_WAITING_FOREVER);
    }
    *out = g_cfg;
    if (cfg_ready == RT_TRUE)
    {
        rt_mutex_release(&cfg_mutex);
    }
}

/* 校验 + A/B 轮换落盘 + 更新内存 */
ret_code_t App_ConfigSave(const app_cfg_t *in)
{
    uint8_t    buf[APP_CFG_RECORD_LEN];
    uint16_t   cur_seq;
    uint8_t    cur_slot;
    uint16_t   next_seq;
    uint8_t    target_slot;
    uint16_t   target_addr;
    ret_code_t ret;

    if ((in == RT_NULL) || (cfg_valid(in) != RT_TRUE))
    {
        LOG_W("save rejected: param invalid");
        return RET_ERR_PARAM;
    }

    cfg_get_seq_slot(&cur_seq, &cur_slot);
    next_seq    = (uint16_t)(cur_seq + 1U);
    target_slot = (uint8_t)(cur_slot ^ 1U);     /* 永远写非当前槽, 旧槽保持可回退 */
    target_addr = (target_slot == 0U) ? APP_CFG_SLOT0_ADDR : APP_CFG_SLOT1_ADDR;

    cfg_pack(in, next_seq, buf);
    ret = AT24C_Write(target_addr, buf, APP_CFG_RECORD_LEN);
    if (ret != RET_OK)
    {
        LOG_E("eeprom write failed (ret=%d, slot=%u), keep old record", (int)ret, target_slot);
        return ret;
    }

    cfg_store_all(in, next_seq, target_slot);
    LOG_I("saved: slot=%u seq=%u addr=%u baud=%u relay_boot=%u period=%us rule=%u thresh=%u",
          target_slot, next_seq, in->modbus_addr, in->modbus_baud,
          in->relay_boot, in->sensor_period_s, in->rule_enable, in->light_threshold);
    return RET_OK;
}

/*-----------------------------------------------------------------------*/
/* FinSH 命令: cfg                                                         */
/*   cfg                                 显示当前配置                     */
/*   cfg set addr|baud|relay|period <v>  改内存(不落盘, 校验范围)          */
/*   cfg save                            落盘                            */
/*   cfg default                         恢复出厂默认并落盘                */
/*-----------------------------------------------------------------------*/
static int cfg_atoi(const char *s)
{
    int v = 0;

    while ((*s >= '0') && (*s <= '9'))
    {
        v = v * 10 + (*s - '0');
        s++;
    }
    return v;
}

static int cmd_cfg(int argc, char **argv)
{
    app_cfg_t cfg;
    app_cfg_t def;
    int       v;

    App_ConfigSnapshot(&cfg);

    if (argc == 1)
    {
        rt_kprintf("modbus : addr=%u baud=%u\n", cfg.modbus_addr, cfg.modbus_baud);
        rt_kprintf("sensor : period=%us  relay_boot=%u\n", cfg.sensor_period_s, cfg.relay_boot);
        rt_kprintf("rule   : enable=%u  light_threshold=%u\n", cfg.rule_enable, cfg.light_threshold);
        rt_kprintf("usage  : cfg set <addr|baud|relay|period|rule|thresh> <v> | cfg save | cfg default\n");
        return 0;
    }

    if (strcmp(argv[1], "set") == 0)
    {
        if (argc != 4)
        {
            rt_kprintf("usage: cfg set <addr|baud|relay|period|rule|thresh> <v>\n");
            return -1;
        }

        v = cfg_atoi(argv[3]);
        if (strcmp(argv[2], "addr") == 0)
        {
            cfg.modbus_addr = (uint8_t)v;
        }
        else if (strcmp(argv[2], "baud") == 0)
        {
            cfg.modbus_baud = (uint32_t)v;
        }
        else if (strcmp(argv[2], "relay") == 0)
        {
            cfg.relay_boot = (uint8_t)v;
        }
        else if (strcmp(argv[2], "period") == 0)
        {
            cfg.sensor_period_s = (uint8_t)v;
        }
        else if (strcmp(argv[2], "rule") == 0)
        {
            cfg.rule_enable = (uint8_t)v;
        }
        else if (strcmp(argv[2], "thresh") == 0)
        {
            cfg.light_threshold = (uint16_t)v;
        }
        else
        {
            rt_kprintf("unknown item: %s\n", argv[2]);
            return -1;
        }

        if (cfg_valid(&cfg) != RT_TRUE)
        {
            rt_kprintf("invalid value (addr 1-247 / baud whitelist / relay 0-1 / period 1-60 / rule 0-1 / thresh 0-4095)\n");
            return -1;
        }

        {
            uint16_t seq;
            uint8_t  slot;

            cfg_get_seq_slot(&seq, &slot);
            cfg_store_all(&cfg, seq, slot);     /* 仅改内存, 序列号/槽保持不变 */
        }
        rt_kprintf("ram updated. `cfg save` to persist; reboot for baud/relay_boot\n");
        return 0;
    }

    if (strcmp(argv[1], "save") == 0)
    {
        if (App_ConfigSave(&cfg) != RET_OK)
        {
            rt_kprintf("save failed\n");
            return -1;
        }
        rt_kprintf("saved to eeprom\n");
        return 0;
    }

    if (strcmp(argv[1], "default") == 0)
    {
        def.modbus_addr     = APP_CFG_DEFAULT_ADDR;
        def.modbus_baud     = APP_CFG_DEFAULT_BAUD;
        def.relay_boot      = APP_CFG_DEFAULT_RELAY_BOOT;
        def.sensor_period_s = APP_CFG_DEFAULT_PERIOD_S;
        def.rule_enable     = APP_CFG_DEFAULT_RULE_ENABLE;
        def.light_threshold = APP_CFG_DEFAULT_LIGHT_THRESH;
        if (App_ConfigSave(&def) != RET_OK)
        {
            rt_kprintf("restore default failed\n");
            return -1;
        }
        rt_kprintf("restored default and saved\n");
        return 0;
    }

    rt_kprintf("unknown subcommand: %s\n", argv[1]);
    rt_kprintf("usage: cfg [set <item> <v> | save | default]\n");
    return -1;
}

MSH_CMD_EXPORT_ALIAS(cmd_cfg, cfg, "gateway config: show / set / save / default");
