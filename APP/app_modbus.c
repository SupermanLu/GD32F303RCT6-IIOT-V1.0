#define BSP_LOG_TAG             "app.modbus"
#include "app_modbus.h"

/*************************************************************************/
/* app_modbus.c —— Modbus RTU 从机: 判帧 + CRC16 + 帧处理                  */
/*                                                                       */
/* 判帧原理 (时间戳方案, 不占硬件定时器):                                  */
/*   1. RTU 帧内字节连续 (间隔 < 1.5 字符), 帧间静默 >= 3.5 字符;          */
/*   2. 轮询 UART_ReadPacket(), 每次取包追加到当前帧缓冲并刷新时间戳;      */
/*   3. 每轮先检查: 缓冲非空 且 距最后字节 >= T35 => 帧完成, 交给解析。     */
/*   局限: 帧间隔可分辨下限 = 轮询周期 + T35 ≈ 8ms (主机帧间隔典型 20ms+)。*/
/*   异常容忍: 帧中断/超长直接丢弃; 内容错误由 CRC 兜底, 不会误响应。       */
/*                                                                       */
/* 初始化顺序: RS485_Init (配 DE 引脚) -> UARTDma_Init (重配串口+DMA接收)。*/
/*************************************************************************/

#include <rtthread.h>
#include <stdio.h>
#include <string.h>
#include "bsp_rs485.h"
#include "bsp_uart_dma.h"
#include "app_data.h"
#include "app_config.h"
#include "app_health.h"
#include "app_time.h"
#include "app_ota.h"

/* 从机地址兜底值: 正常运行时以持久化配置(app_config)为准 */
#define APP_MODBUS_SLAVE_ADDR       0x01

#define APP_MODBUS_TASK_PRIO        3       /* 必须高于 OLED 刷新(4): 9600 下响应帧 13.5ms,
                                             * 被显示任务抢占会造成帧内断流、主站判帧失败 */
#define APP_MODBUS_TASK_STACK       1536    /* 含 192B 帧缓冲的 hex 日志临时数组 */
#define APP_MODBUS_POLL_MS          5       /* 轮询周期: 兼顾判帧精度与 CPU 占用 */
#define APP_MODBUS_T35_NUM          35000U  /* 3.5 字符 * 10bit = 35 位; 35*1000/baud = T35(ms) */
#define APP_MODBUS_RX_MAX           192     /* 从机请求帧上限: 需容纳 OTA 数据帧(105B) */
#define APP_MODBUS_MIN_FRAME        4       /* 最短帧: addr + func + crc2 */

#define APP_MODBUS_FUNC_READ_HOLD   0x03    /* 读保持寄存器 */
#define APP_MODBUS_FUNC_WRITE_SINGLE 0x06   /* 写单寄存器(控制区/配置区) */
#define APP_MODBUS_FUNC_WRITE_MULTI 0x10    /* 写多寄存器(控制区/配置区) */
#define APP_MODBUS_FUNC_OTA_BEGIN   0x41    /* OTA: 开始升级(声明大小/CRC/版本) */
#define APP_MODBUS_FUNC_OTA_DATA    0x42    /* OTA: 数据块(偏移+96B) */
#define APP_MODBUS_FUNC_OTA_END     0x43    /* OTA: 结束校验并置升级标志 */
#define APP_MODBUS_FUNC_OTA_STATUS  0x44    /* OTA: 查询状态/进度/版本 */
#define APP_MODBUS_EXCP_ILLEGAL_FUNC 0x01   /* 例外码: 非法功能码 */
#define APP_MODBUS_EXCP_ILLEGAL_ADDR 0x02   /* 例外码: 非法寄存器地址 */
#define APP_MODBUS_EXCP_ILLEGAL_VALUE 0x03  /* 例外码: 非法数据值(配置越界) */
#define APP_MODBUS_EXCP_DEVICE_FAIL  0x04   /* 例外码: 从站设备故障(EEPROM 写失败) */
#define APP_MODBUS_MAX_READ_QTY     16      /* 单次最多读 16 个寄存器(响应 <= 37B) */
#define APP_MODBUS_MAX_WRITE_QTY    8       /* 单次最多写 8 个寄存器 */

/*-----------------------------------------------------------------------*/
/* 保持寄存器映射 (Modbus 地址 <-> g_sys_data / app_config)                 */
/*   0x0000~0x0005: 采集值 (只读语义)                                      */
/*   0x0010~0x0012: 控制指令 (读写): 继电器/蜂鸣器/运行模式(AUTO/MANUAL)    */
/*   0x0020~0x002F: 网关状态区 (只读): 网络/ESP 诊断/健康/告警码            */
/*   0x0030~0x0034: 配置区 (0x06 可写, 写入即持久化到 EEPROM)              */
/*   其余地址: 空洞, 读返回 0, 写入回例外 0x02                             */
/*-----------------------------------------------------------------------*/
enum {
    MB_REG_TEMPERATURE = 0,                 /* 0x0000: 温度 0.1℃ (int16) */
    MB_REG_LIGHT,                           /* 0x0001: 光照 0~4095 */
    MB_REG_KEY_STATE,                       /* 0x0002: 按键 bit0~2 */
    MB_REG_TOUCH_STATE,                     /* 0x0003: 触摸 */
    MB_REG_TIME_L,                          /* 0x0004: Unix 时间低 16 位(0=无时间) */
    MB_REG_TIME_H,                          /* 0x0005: Unix 时间高 16 位 */

    MB_REG_RELAY_CTRL   = 0x0010,           /* 0x0010: 继电器 0/1 */
    MB_REG_BEEP_CTRL    = 0x0011,           /* 0x0011: 蜂鸣器 0/1 */
    MB_REG_MODE_CTRL    = 0x0012,           /* 0x0012: 运行模式 0=AUTO 1=MANUAL */

    MB_REG_NET_STATUS   = 0x0020,           /* 网络位图: bit0=WiFi bit1=MQTT */
    MB_REG_ESP_RESET,                       /* ESP 复位原因码 0~3 */
    MB_REG_ESP_BOOT,                        /* ESP 启动次数 */
    MB_REG_ESP_OFFLINE,                     /* 当前离线缓存包数 */
    MB_REG_ESP_DROP,                        /* 离线缓存丢弃包数 */
    MB_REG_ESP_CRC,                         /* ESP 侧串口 CRC 错误数 */
    MB_REG_ESP_RECONN,                      /* MQTT 成功重连次数 */
    MB_REG_ESP_AGE,                         /* 诊断帧年龄(秒), 0xFFFF=未收到 */
    MB_REG_UPTIME_L,                        /* 运行秒数低 16 位 */
    MB_REG_UPTIME_H,                        /* 运行秒数高 16 位 */
    MB_REG_GW_BOOT,                         /* 网关(MCU)累计启动次数 */
    MB_REG_GW_LAST_RST,                     /* 上次复位原因 0~4 */
    MB_REG_GW_FAULT,                        /* 上次故障码 0~4 */
    MB_REG_GW_FAULT_PC_L,                   /* 故障 PC 低 16 位 */
    MB_REG_GW_FAULT_PC_H,                   /* 故障 PC 高 16 位 */
    MB_REG_ALARM,                           /* 0x002F: 告警码 0=正常 1=传感器 2=网络 3=OTA */

    MB_REG_CFG_ADDR     = 0x0030,           /* 读写: Modbus 从机地址 1~247 */
    MB_REG_CFG_PERIOD,                      /* 读写: 采样周期 1~60 秒 */
    MB_REG_CFG_RELAY,                       /* 读写: 继电器上电态 0/1 */
    MB_REG_CFG_RULE,                        /* 读写: 边缘联动规则使能 0/1 */
    MB_REG_CFG_THRESH,                      /* 读写: 光照阈值 0~4095 */

    MB_REG_COUNT        = 0x0035            /* 地址空间上限: 0x0000~0x0034 */
};

static rt_thread_t modbus_thread = RT_NULL;
static uint32_t    modbus_baud   = 0;
static uint32_t    modbus_t35_ticks = 4;        /* T35 静默间隔, 由波特率换算 */
static uint8_t     mb_broadcast  = 0;           /* 1=当前帧是广播地址0: 执行但不回应 */

/* 当前从机地址: 每帧现取配置快照, `cfg set addr` 后可即时生效(无需重启) */
static uint8_t modbus_my_addr(void)
{
    app_cfg_t cfg;

    App_ConfigSnapshot(&cfg);
    return (cfg.modbus_addr >= 1U) ? cfg.modbus_addr : APP_MODBUS_SLAVE_ADDR;
}

/* 判帧状态 (单消费者, 无需加锁) */
static uint8_t   mb_rx_buf[APP_MODBUS_RX_MAX];
static uint16_t  mb_rx_len = 0;
static rt_tick_t mb_last_byte_tick = 0;

/* 统计 (OLED 显示用): 32 位对齐读写原子, 显示用途无需加锁 */
static uint32_t mb_frame_cnt = 0;
static uint32_t mb_total_rx  = 0;

/*-----------------------------------------------------------------------*/
/* CRC16 (Modbus: 多项式 0xA001 反射, 初值 0xFFFF, 低字节在前)             */
/*-----------------------------------------------------------------------*/
static uint16_t modbus_crc16(const uint8_t *data, uint16_t len)
{
    uint16_t crc = 0xFFFF;
    uint16_t i;
    uint8_t  j;

    for (i = 0; i < len; i++)
    {
        crc = (uint16_t)(crc ^ data[i]);
        for (j = 0; j < 8; j++)
        {
            if (crc & 1U)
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
/* 发送响应帧: 自动追加 CRC (低字节在前)                                   */
/*-----------------------------------------------------------------------*/
static void modbus_send_response(uint8_t *frame, uint16_t len_no_crc)
{
    uint16_t crc;

    if (mb_broadcast != 0U)
    {
        LOG_D("broadcast frame, no reply");
        return;                             /* Modbus 规范: 广播不回应 */
    }

    crc = modbus_crc16(frame, len_no_crc);
    frame[len_no_crc]     = (uint8_t)(crc & 0xFFU);         /* 低字节在前 */
    frame[len_no_crc + 1] = (uint8_t)((crc >> 8) & 0xFFU);

    if (RS485_SendBuf(frame, (uint16_t)(len_no_crc + 2)) != RET_OK)
    {
        LOG_W("response send failed");
    }
}

/*-----------------------------------------------------------------------*/
/* 0x03 读保持寄存器: 请求(addr+03+start2+qty2+crc2=8字节)                 */
/*   响应(addr+03+byteCnt+data*2n+crc) / 例外(addr+83+code+crc)            */
/*   数据取自 g_sys_data 快照 (加锁拷贝, 与采集任务无竞争)                 */
/*-----------------------------------------------------------------------*/
static void modbus_handle_read_hold(const uint8_t *req, uint16_t len)
{
    uint16_t        start;
    uint16_t        qty;
    app_sys_data_t  snap;
    app_cfg_t       cfg;
    uint8_t         resp[64];
    uint16_t        resp_len = 0;
    uint16_t        regs[MB_REG_COUNT];
    uint16_t        i;
    uint32_t        uptime;
    uint32_t        age;

    if (len != 8)
    {
        LOG_W("read-hold bad len %u", len);
        return;
    }
    start = (uint16_t)(((uint16_t)req[2] << 8) | req[3]);
    qty   = (uint16_t)(((uint16_t)req[4] << 8) | req[5]);

    /* 非法数量/越界: 例外响应 (func|0x80 + 0x02) */
    if ((qty == 0) || (qty > APP_MODBUS_MAX_READ_QTY) || (start + qty > MB_REG_COUNT))
    {
        LOG_W("read-hold illegal: start=%u qty=%u", start, qty);
        resp[0] = modbus_my_addr();
        resp[1] = (uint8_t)(APP_MODBUS_FUNC_READ_HOLD | 0x80U);
        resp[2] = APP_MODBUS_EXCP_ILLEGAL_ADDR;
        modbus_send_response(resp, 3);
        return;
    }

    /* 取数据中心快照, 填充寄存器值 */
    if (App_DataGetSnapshot(&snap) != RET_OK)
    {
        LOG_W("data snapshot failed, ignore");
        return;
    }
    memset(regs, 0, sizeof(regs));                                  /* 空洞区固定读 0 */

    /* 采集区 */
    regs[MB_REG_TEMPERATURE] = (uint16_t)snap.status.temperature;   /* int16 直接按 uint16 传输 */
    regs[MB_REG_LIGHT]       = snap.status.light;
    regs[MB_REG_KEY_STATE]   = snap.status.key_state;
    regs[MB_REG_TOUCH_STATE] = snap.status.touch_state;
    {
        uint32_t now_unix = App_TimeUnix();        /* RTC 时间戳: 0=不可用 */

        regs[MB_REG_TIME_L] = (uint16_t)(now_unix & 0xFFFFU);
        regs[MB_REG_TIME_H] = (uint16_t)(now_unix >> 16);
    }

    /* 控制区回读 */
    regs[MB_REG_RELAY_CTRL]  = snap.ctrl.relay_state;
    regs[MB_REG_BEEP_CTRL]   = snap.ctrl.beep_state;
    regs[MB_REG_MODE_CTRL]   = snap.ctrl.mode;

    /* 网关状态区: 网络位图 + ESP 自诊断 + 运行时长(32 位拆两寄存器) */
    regs[MB_REG_NET_STATUS]  = snap.info.net_connected;
    regs[MB_REG_ESP_RESET]   = snap.diag.reset_reason;
    regs[MB_REG_ESP_BOOT]    = snap.diag.boot_count;
    regs[MB_REG_ESP_OFFLINE] = snap.diag.offline_cached;
    regs[MB_REG_ESP_DROP]    = snap.diag.drop_count;
    regs[MB_REG_ESP_CRC]     = snap.diag.crc_err;
    regs[MB_REG_ESP_RECONN]  = snap.diag.mqtt_reconn;
    if (snap.diag.diag_tick == 0)
    {
        regs[MB_REG_ESP_AGE] = 0xFFFFU;                             /* 从未收到诊断帧 */
    }
    else
    {
        age = (rt_tick_get() - snap.diag.diag_tick) / 1000U;
        regs[MB_REG_ESP_AGE] = (age > 0xFFFFU) ? 0xFFFFU : (uint16_t)age;
    }
    uptime = rt_tick_get() / 1000U;
    regs[MB_REG_UPTIME_L] = (uint16_t)(uptime & 0xFFFFU);
    regs[MB_REG_UPTIME_H] = (uint16_t)(uptime >> 16);

    /* 网关自身可靠性信息(看门狗/复位/故障黑匣子) */
    regs[MB_REG_GW_BOOT]        = Health_GetBootCount();
    regs[MB_REG_GW_LAST_RST]    = Health_GetLastReset();
    regs[MB_REG_GW_FAULT]       = Health_GetLastFault();
    regs[MB_REG_GW_FAULT_PC_L]  = (uint16_t)(Health_GetLastFaultPc() & 0xFFFFU);
    regs[MB_REG_GW_FAULT_PC_H]  = (uint16_t)(Health_GetLastFaultPc() >> 16);
    regs[MB_REG_ALARM]          = snap.info.alarm_code;

    /* 配置区回读(来自 app_config 内存副本) */
    App_ConfigSnapshot(&cfg);
    regs[MB_REG_CFG_ADDR]   = cfg.modbus_addr;
    regs[MB_REG_CFG_PERIOD] = cfg.sensor_period_s;
    regs[MB_REG_CFG_RELAY]  = cfg.relay_boot;
    regs[MB_REG_CFG_RULE]   = cfg.rule_enable;
    regs[MB_REG_CFG_THRESH] = cfg.light_threshold;

    /* 组响应 */
    resp[resp_len++] = modbus_my_addr();
    resp[resp_len++] = APP_MODBUS_FUNC_READ_HOLD;
    resp[resp_len++] = (uint8_t)(qty * 2U);
    for (i = 0; i < qty; i++)
    {
        resp[resp_len++] = (uint8_t)(regs[start + i] >> 8);
        resp[resp_len++] = (uint8_t)(regs[start + i] & 0xFFU);
    }
    modbus_send_response(resp, resp_len);

    LOG_I("read-hold: start=%u qty=%u -> %u bytes sent", start, qty, resp_len + 2);
}

/*-----------------------------------------------------------------------*/
/* 0x06 写单寄存器: 请求(addr+06+reg2+val2+crc2=8字节)                     */
/*   正常响应 = 请求原样回显 (Modbus 规范)                                 */
/*   控制区(0x0010~0x0011): 写 g_sys_data.ctrl, app_ctrl 100ms 内执行      */
/*   配置区(0x0030~0x0032): 校验 + 写 EEPROM(app_config), 即写即持久化     */
/*     越界值回例外 0x03, EEPROM 写失败回例外 0x04                        */
/*-----------------------------------------------------------------------*/
static void modbus_handle_write_single(const uint8_t *req, uint16_t len)
{
    uint16_t   reg;
    uint16_t   val;
    uint8_t    resp[6];
    app_cfg_t  cfg;
    ret_code_t ret;

    if (len != 8)
    {
        LOG_W("write-single bad len %u", len);
        return;
    }
    reg = (uint16_t)(((uint16_t)req[2] << 8) | req[3]);
    val = (uint16_t)(((uint16_t)req[4] << 8) | req[5]);

    /* 配置区: 修改 -> 校验 -> 落盘(EEPROM), 响应回显请求(旧地址), 新地址下一帧生效 */
    if ((reg == MB_REG_CFG_ADDR) || (reg == MB_REG_CFG_PERIOD) || (reg == MB_REG_CFG_RELAY) ||
        (reg == MB_REG_CFG_RULE) || (reg == MB_REG_CFG_THRESH))
    {
        App_ConfigSnapshot(&cfg);
        if (reg == MB_REG_CFG_ADDR)
        {
            cfg.modbus_addr = (uint8_t)val;
        }
        else if (reg == MB_REG_CFG_PERIOD)
        {
            cfg.sensor_period_s = (uint8_t)val;
        }
        else if (reg == MB_REG_CFG_THRESH)
        {
            cfg.light_threshold = val;      /* u16 全量程, 范围由 cfg_valid 校验 */
        }
        else if (reg == MB_REG_CFG_RULE)
        {
            cfg.rule_enable = (val != 0U) ? 1U : 0U;
        }
        else
        {
            cfg.relay_boot = (val != 0U) ? 1U : 0U;
        }

        ret = App_ConfigSave(&cfg);
        if (ret == RET_ERR_PARAM)
        {
            LOG_W("cfg write value illegal: reg=%04X val=%u", reg, val);
            resp[0] = modbus_my_addr();
            resp[1] = (uint8_t)(APP_MODBUS_FUNC_WRITE_SINGLE | 0x80U);
            resp[2] = APP_MODBUS_EXCP_ILLEGAL_VALUE;
            modbus_send_response(resp, 3);
            return;
        }
        if (ret != RET_OK)
        {
            LOG_E("cfg write eeprom fail: reg=%04X ret=%d", reg, (int)ret);
            resp[0] = modbus_my_addr();
            resp[1] = (uint8_t)(APP_MODBUS_FUNC_WRITE_SINGLE | 0x80U);
            resp[2] = APP_MODBUS_EXCP_DEVICE_FAIL;
            modbus_send_response(resp, 3);
            return;
        }

        memcpy(resp, req, 6);
        modbus_send_response(resp, 6);
        LOG_I("cfg write reg=%04X val=%u -> eeprom", reg, val);
        return;
    }

    /* 只允许写控制区(继电器/蜂鸣器/模式) */
    if ((reg != MB_REG_RELAY_CTRL) && (reg != MB_REG_BEEP_CTRL) &&
        (reg != MB_REG_MODE_CTRL))
    {
        LOG_W("write-single illegal reg=%04X", reg);
        resp[0] = modbus_my_addr();
        resp[1] = (uint8_t)(APP_MODBUS_FUNC_WRITE_SINGLE | 0x80U);
        resp[2] = APP_MODBUS_EXCP_ILLEGAL_ADDR;
        modbus_send_response(resp, 3);
        return;
    }

    /* 写数据中心 (加锁), app_ctrl 任务轮询执行 */
    if (App_DataLock() == RET_OK)
    {
        if (reg == MB_REG_RELAY_CTRL)
        {
            g_sys_data.ctrl.relay_state = (val != 0) ? 1U : 0U;
        }
        else if (reg == MB_REG_BEEP_CTRL)
        {
            g_sys_data.ctrl.beep_state = (val != 0) ? 1U : 0U;
        }
        else
        {
            g_sys_data.ctrl.mode = (val != 0) ? APP_MODE_MANUAL : APP_MODE_AUTO;
        }
        g_sys_data.ctrl.ctrl_tick = rt_tick_get();
        App_DataMarkChanged();
        App_DataUnlock();
    }
    else
    {
        LOG_W("data lock timeout, write dropped");
        return;                             /* 不回显: 主站超时重发 */
    }

    /* 正常响应 = 请求原样回显 (前 6 字节) + CRC */
    memcpy(resp, req, 6);
    modbus_send_response(resp, 6);
    LOG_I("write reg=%04X val=%u -> ctrl", reg, val);
}

/*-----------------------------------------------------------------------*/
/* 0x10 写多寄存器: 请求(addr+10+start2+qty2+byteCnt+data2n+crc2)           */
/*   可写范围同 0x06: 控制区 0x0010~0x0012 / 配置区 0x0030~0x0034          */
/*   先整体校验地址, 任一非法 -> 整帧拒绝(例外 0x02), 不做部分写入         */
/*-----------------------------------------------------------------------*/
static void modbus_handle_write_multi(const uint8_t *req, uint16_t len)
{
    uint16_t   start;
    uint16_t   qty;
    uint16_t   byte_cnt;
    uint16_t   i;
    uint16_t   reg;
    uint16_t   val;
    uint8_t    resp[6];
    uint8_t    relay = 0xFFU;               /* 0xFF = 本帧未涉及 */
    uint8_t    beep  = 0xFFU;
    uint8_t    mode  = 0xFFU;
    rt_bool_t  cfg_dirty = RT_FALSE;
    app_cfg_t  cfg;
    ret_code_t ret;

    if (len < 9U)
    {
        LOG_W("write-multi bad len %u", len);
        return;
    }
    start    = (uint16_t)(((uint16_t)req[2] << 8) | req[3]);
    qty      = (uint16_t)(((uint16_t)req[4] << 8) | req[5]);
    byte_cnt = req[6];

    if ((qty == 0U) || (qty > APP_MODBUS_MAX_WRITE_QTY) ||
        (byte_cnt != (uint16_t)(qty * 2U)) ||
        (len != (uint16_t)(9U + byte_cnt)))
    {
        LOG_W("write-multi illegal qty=%u bytecnt=%u len=%u", qty, byte_cnt, len);
        resp[0] = modbus_my_addr();
        resp[1] = (uint8_t)(APP_MODBUS_FUNC_WRITE_MULTI | 0x80U);
        resp[2] = APP_MODBUS_EXCP_ILLEGAL_VALUE;
        modbus_send_response(resp, 3);
        return;
    }

    /* 1. 地址合法性整体校验(防止部分写入) */
    for (i = 0; i < qty; i++)
    {
        reg = (uint16_t)(start + i);
        if (!((reg == MB_REG_RELAY_CTRL) || (reg == MB_REG_BEEP_CTRL) ||
              (reg == MB_REG_MODE_CTRL) ||
              ((reg >= MB_REG_CFG_ADDR) && (reg <= MB_REG_CFG_THRESH))))
        {
            LOG_W("write-multi illegal reg=%04X", reg);
            resp[0] = modbus_my_addr();
            resp[1] = (uint8_t)(APP_MODBUS_FUNC_WRITE_MULTI | 0x80U);
            resp[2] = APP_MODBUS_EXCP_ILLEGAL_ADDR;
            modbus_send_response(resp, 3);
            return;
        }
    }

    /* 2. 汇总写入(控制项合并一次加锁, 配置项合并一次落盘) */
    App_ConfigSnapshot(&cfg);
    for (i = 0; i < qty; i++)
    {
        reg = (uint16_t)(start + i);
        val = (uint16_t)(((uint16_t)req[7U + i * 2U] << 8) | req[8U + i * 2U]);

        if (reg == MB_REG_RELAY_CTRL)
        {
            relay = (val != 0U) ? 1U : 0U;
        }
        else if (reg == MB_REG_BEEP_CTRL)
        {
            beep = (val != 0U) ? 1U : 0U;
        }
        else if (reg == MB_REG_MODE_CTRL)
        {
            mode = (val != 0U) ? APP_MODE_MANUAL : APP_MODE_AUTO;
        }
        else
        {
            if (reg == MB_REG_CFG_ADDR)
            {
                cfg.modbus_addr = (uint8_t)val;
            }
            else if (reg == MB_REG_CFG_PERIOD)
            {
                cfg.sensor_period_s = (uint8_t)val;
            }
            else if (reg == MB_REG_CFG_RELAY)
            {
                cfg.relay_boot = (val != 0U) ? 1U : 0U;
            }
            else if (reg == MB_REG_CFG_RULE)
            {
                cfg.rule_enable = (val != 0U) ? 1U : 0U;
            }
            else
            {
                cfg.light_threshold = val;
            }
            cfg_dirty = RT_TRUE;
        }
    }

    if (cfg_dirty == RT_TRUE)
    {
        ret = App_ConfigSave(&cfg);
        if (ret == RET_ERR_PARAM)
        {
            LOG_W("write-multi cfg value illegal");
            resp[0] = modbus_my_addr();
            resp[1] = (uint8_t)(APP_MODBUS_FUNC_WRITE_MULTI | 0x80U);
            resp[2] = APP_MODBUS_EXCP_ILLEGAL_VALUE;
            modbus_send_response(resp, 3);
            return;
        }
        if (ret != RET_OK)
        {
            LOG_E("write-multi cfg save fail ret=%d", (int)ret);
            resp[0] = modbus_my_addr();
            resp[1] = (uint8_t)(APP_MODBUS_FUNC_WRITE_MULTI | 0x80U);
            resp[2] = APP_MODBUS_EXCP_DEVICE_FAIL;
            modbus_send_response(resp, 3);
            return;
        }
    }

    if ((relay != 0xFFU) || (beep != 0xFFU) || (mode != 0xFFU))
    {
        if (App_DataLock() == RET_OK)
        {
            if (relay != 0xFFU)
            {
                g_sys_data.ctrl.relay_state = relay;
            }
            if (beep != 0xFFU)
            {
                g_sys_data.ctrl.beep_state = beep;
            }
            if (mode != 0xFFU)
            {
                g_sys_data.ctrl.mode = mode;
            }
            g_sys_data.ctrl.ctrl_tick = rt_tick_get();
            App_DataMarkChanged();
            App_DataUnlock();
        }
        else
        {
            LOG_W("write-multi data lock timeout");
            return;
        }
    }

    /* 3. 正常响应: addr + 0x10 + start + qty */
    resp[0] = modbus_my_addr();
    resp[1] = APP_MODBUS_FUNC_WRITE_MULTI;
    resp[2] = req[2];
    resp[3] = req[3];
    resp[4] = req[4];
    resp[5] = req[5];
    modbus_send_response(resp, 6);
    LOG_I("write-multi: start=%u qty=%u ok", start, qty);
}

/*-----------------------------------------------------------------------*/
/* Modbus 自定义功能码: OTA 0x41~0x44 (协议定义见 app_ota.h)               */
/*   多字节字段一律小端(与 ESP 0xAA55 帧协议一致), 便于上位机拼包           */
/*-----------------------------------------------------------------------*/
static void mb_put_u32_le(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8) & 0xFFU);
    p[2] = (uint8_t)((v >> 16) & 0xFFU);
    p[3] = (uint8_t)((v >> 24) & 0xFFU);
}

static uint32_t mb_get_u32_le(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void modbus_handle_ota_begin(const uint8_t *req, uint16_t len)
{
    uint8_t resp[3];
    uint8_t st;

    /* 整帧长度 = addr1 + func1 + size4 + crc32_4 + version4 + crc2 = 16 */
    if (len != 16U)
    {
        st = APP_OTA_ERR_PARAM;
    }
    else
    {
        st = App_OtaBegin(mb_get_u32_le(&req[2]), mb_get_u32_le(&req[6]),
                          mb_get_u32_le(&req[10]));
    }

    resp[0] = modbus_my_addr();
    resp[1] = APP_MODBUS_FUNC_OTA_BEGIN;
    resp[2] = st;
    modbus_send_response(resp, 3);
}

static void modbus_handle_ota_data(const uint8_t *req, uint16_t len)
{
    uint8_t resp[3];
    uint8_t st;
    uint8_t dlen;

    if (len < 9U)
    {
        st = APP_OTA_ERR_PARAM;
    }
    else
    {
        dlen = req[6];
        if ((len != (uint16_t)(9U + dlen)) || (dlen == 0U) || (dlen > APP_OTA_CHUNK_MAX))
        {
            st = APP_OTA_ERR_PARAM;
        }
        else
        {
            st = App_OtaWrite(mb_get_u32_le(&req[2]), &req[7], dlen);
        }
    }

    resp[0] = modbus_my_addr();
    resp[1] = APP_MODBUS_FUNC_OTA_DATA;
    resp[2] = st;
    modbus_send_response(resp, 3);
}

static void modbus_handle_ota_end(const uint8_t *req, uint16_t len)
{
    uint8_t resp[3];
    uint8_t st;

    (void)req;
    st = (len == 4U) ? App_OtaFinish() : APP_OTA_ERR_PARAM;

    resp[0] = modbus_my_addr();
    resp[1] = APP_MODBUS_FUNC_OTA_END;
    resp[2] = st;
    modbus_send_response(resp, 3);
}

static void modbus_handle_ota_status(const uint8_t *req, uint16_t len)
{
    uint8_t  resp[24];
    uint8_t  state = 0U;
    uint32_t received = 0U;
    uint32_t total = 0U;
    uint32_t version = 0U;
    uint32_t crc = 0U;

    (void)req;
    if (len != 4U)
    {
        resp[0] = modbus_my_addr();
        resp[1] = APP_MODBUS_FUNC_OTA_STATUS;
        resp[2] = APP_OTA_ERR_PARAM;
        modbus_send_response(resp, 3);
        return;
    }

    App_OtaStatus(&state, &received, &total, &version, &crc);

    resp[0] = modbus_my_addr();
    resp[1] = APP_MODBUS_FUNC_OTA_STATUS;
    resp[2] = state;
    mb_put_u32_le(&resp[3], received);
    mb_put_u32_le(&resp[7], total);
    mb_put_u32_le(&resp[11], version);
    mb_put_u32_le(&resp[15], crc);
    modbus_send_response(resp, 19);
}

/*-----------------------------------------------------------------------*/
/* 完整帧处理: 最小长度/地址/CRC 校验 -> 功能码分发                        */
/*-----------------------------------------------------------------------*/
static void modbus_frame_process(const uint8_t *frame, uint16_t len)
{
    uint16_t crc_calc;
    uint16_t crc_recv;
    uint16_t i;
    uint8_t  hex_line[64 * 3 + 1];

    /* 1. 最短帧检查 */
    if (len < APP_MODBUS_MIN_FRAME)
    {
        LOG_W("frame too short (%u bytes), drop", len);
        return;
    }

    /* 2. CRC 校验 (低字节在前) */
    crc_calc = modbus_crc16(frame, (uint16_t)(len - 2));
    crc_recv = (uint16_t)(frame[len - 2] | ((uint16_t)frame[len - 1] << 8));
    if (crc_calc != crc_recv)
    {
        LOG_W("crc fail: calc=%04X recv=%04X, drop", crc_calc, crc_recv);
        return;
    }

    /* 3. 地址过滤: 0=广播(仅写操作, 执行但不回应); 其余必须匹配本机地址 */
    mb_broadcast = 0U;
    if (frame[0] == 0U)
    {
        if ((frame[1] != APP_MODBUS_FUNC_WRITE_SINGLE) &&
            (frame[1] != APP_MODBUS_FUNC_WRITE_MULTI))
        {
            LOG_D("broadcast read ignored");
            return;
        }
        mb_broadcast = 1U;
    }
    else if (frame[0] != modbus_my_addr())
    {
        LOG_W("addr=%02X not me (%02X), ignore", frame[0], modbus_my_addr());
        return;
    }

    /* 4. 有效帧统计 (仅 CRC+地址均通过, OLED 显示口径) */
    mb_frame_cnt++;

    /* 5. 帧日志: 小帧打完整 hex; OTA 数据帧只打摘要(避免日志拖慢与栈开销) */
    if (len <= 64U)
    {
        for (i = 0; i < len; i++)
        {
            (void)snprintf((char *)&hex_line[i * 3], 4, "%02X ", frame[i]);
        }
        hex_line[len * 3 - 1] = '\0';
        LOG_I("frame ok: %s", hex_line);
    }
    else
    {
        LOG_D("frame ok: len=%u func=%02X", len, frame[1]);
    }

    /* 6. 功能码分发 */
    switch (frame[1])
    {
    case APP_MODBUS_FUNC_READ_HOLD:
        modbus_handle_read_hold(frame, len);
        break;
    case APP_MODBUS_FUNC_WRITE_SINGLE:
        modbus_handle_write_single(frame, len);
        break;
    case APP_MODBUS_FUNC_WRITE_MULTI:
        modbus_handle_write_multi(frame, len);
        break;
    case APP_MODBUS_FUNC_OTA_BEGIN:
        modbus_handle_ota_begin(frame, len);
        break;
    case APP_MODBUS_FUNC_OTA_DATA:
        modbus_handle_ota_data(frame, len);
        break;
    case APP_MODBUS_FUNC_OTA_END:
        modbus_handle_ota_end(frame, len);
        break;
    case APP_MODBUS_FUNC_OTA_STATUS:
        modbus_handle_ota_status(frame, len);
        break;
    default:
        LOG_W("func %02X unsupported", frame[1]);
        {
            uint8_t resp[3];

            resp[0] = modbus_my_addr();
            resp[1] = (uint8_t)(frame[1] | 0x80U);
            resp[2] = APP_MODBUS_EXCP_ILLEGAL_FUNC;
            modbus_send_response(resp, 3);
        }
        break;
    }

    mb_broadcast = 0U;                      /* 帧处理结束, 恢复正常应答 */
}

/*-----------------------------------------------------------------------*/
/* 判帧轮询: 先结算 (静默超时) 再取包, 避免新帧混入旧帧缓冲               */
/*-----------------------------------------------------------------------*/
static void modbus_poll(void)
{
    uint8_t   chunk[64];
    uint16_t  len = 0;

    /* 1. 先取包: 环形缓冲有数据就继续追加(长帧会跨多轮),
     *    本轮取到数据则不做帧结算, 避免把 105B 的 OTA 数据帧拦腰截断 */
    if (UART_ReadPacket(chunk, (uint16_t)sizeof(chunk), &len) == RET_OK)
    {
        if (mb_rx_len + len > APP_MODBUS_RX_MAX)
        {
            LOG_W("frame overflow (%u+%u), drop", mb_rx_len, len);
            mb_rx_len = 0;
            return;
        }
        memcpy(&mb_rx_buf[mb_rx_len], chunk, len);
        mb_rx_len    = (uint16_t)(mb_rx_len + len);
        mb_total_rx  += len;
        mb_last_byte_tick = rt_tick_get();
        return;
    }

    /* 2. 无新数据: 缓冲非空且静默 >= T35 才判帧完成(Modbus 1.5/3.5 字符规则) */
    if ((mb_rx_len > 0) &&
        ((rt_tick_get() - mb_last_byte_tick) >= modbus_t35_ticks))
    {
        modbus_frame_process(mb_rx_buf, mb_rx_len);
        mb_rx_len = 0;
    }
}

/* Modbus 从机任务入口 */
static void app_modbus_thread_entry(void *parameter)
{
    (void)parameter;

    /* 1. RS485: 配 DE 方向引脚, TTL 旁路模式下 DE 常高让出 PA3 */
    if (RS485_Init(modbus_baud) != RET_OK)
    {
        LOG_E("rs485 init failed");
    }

    /* 2. DMA 接收框架: 必须后于 RS485_Init (内部 usart_deinit 重配串口) */
    if (UARTDma_Init(modbus_baud) != RET_OK)
    {
        LOG_E("uart dma init failed");
    }

    /* T35 按波特率自适应: 3.5 字符 * 10bit = 35 位; ceil(35000/baud) ms, 最少 1 tick */
    modbus_t35_ticks = (APP_MODBUS_T35_NUM + modbus_baud - 1U) / modbus_baud;
    if (modbus_t35_ticks == 0U)
    {
        modbus_t35_ticks = 1U;
    }

    LOG_I("modbus rtu slave ready, addr=%02X baud=%u t35=%ums poll=%ums",
          modbus_my_addr(), modbus_baud, modbus_t35_ticks, APP_MODBUS_POLL_MS);

    while (1)
    {
        Health_Heartbeat(HEALTH_BIT_MODBUS);
        modbus_poll();
        rt_thread_mdelay(APP_MODBUS_POLL_MS);
    }
}

/* 创建 Modbus 从机任务 */
ret_code_t App_ModbusInit(uint32_t baud)
{
    if (baud == 0)
    {
        return RET_ERR_PARAM;
    }

    modbus_baud = baud;

    modbus_thread = rt_thread_create("app_modbus", app_modbus_thread_entry, RT_NULL,
                                     APP_MODBUS_TASK_STACK, APP_MODBUS_TASK_PRIO, 20);
    if (modbus_thread == RT_NULL)
    {
        LOG_E("create modbus thread failed");
        return RET_ERR_HARDWARE;
    }

    rt_thread_startup(modbus_thread);
    LOG_I("modbus task started");
    return RET_OK;
}

/* 读取接收统计 (OLED 显示/诊断用), 任一输出指针可为 RT_NULL */
void App_ModbusGetStats(uint32_t *frames, uint32_t *bytes, uint32_t *overflow)
{
    if (frames != RT_NULL)   *frames   = mb_frame_cnt;
    if (bytes != RT_NULL)    *bytes    = mb_total_rx;
    if (overflow != RT_NULL) *overflow = UART_GetOverflowCnt();
}
