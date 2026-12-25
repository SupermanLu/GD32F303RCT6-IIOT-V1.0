#define BSP_LOG_TAG             "app.wifi"
#include "app_wifi.h"

/*************************************************************************/
/* app_wifi.c —— WiFi 协处理器业务: 帧协议解析 + 上报/心跳/控制下发         */
/*                                                                       */
/* 数据流(与 ESP 端镜像):                                                 */
/*   收: USART2 环形缓冲 -> 逐字节解析状态机 -> CRC 校验 -> 分发           */
/*       0x20 CTRL_CMD  -> g_sys_data.ctrl(加锁) -> app_ctrl 执行          */
/*       0x21 NET_STATUS-> g_sys_data.info.net_connected(位图)             */
/*       0x22 DIAG_STATUS-> g_sys_data.diag(ESP 复位原因/启动次数/缓存等)   */
/*   发: 0x10 传感器(变化即发, >=500ms 间隔) / 0x11 心跳(1s)               */
/*       0x30 ACK(收到控制指令后回执)                                     */
/*                                                                       */
/* 可靠性设计:                                                            */
/*   - 解析器帧中间态静默 >50ms 强制重同步(对方复位/掉线不会卡死状态机)     */
/*   - CRC16(0xA001) 与 Modbus RTU 同算法, 增量累计无需二次遍历            */
/*   - 发送为带超时轮询(70B@115200 约 6ms), 只在任务上下文调用             */
/*************************************************************************/

#include <rtthread.h>
#include <string.h>
#include "bsp_uart2.h"
#include "app_data.h"
#include "app_health.h"
#include "app_config.h"
#include "app_ota.h"

/*--------------------- 任务参数 ---------------------*/
#define APP_WIFI_TASK_PRIO          5       /* 低于 Modbus(3)/显示(4), 上报非硬实时 */
#define APP_WIFI_TASK_STACK         768
#define APP_WIFI_POLL_MS            10      /* 接收轮询周期 */
#define APP_WIFI_HB_INTERVAL_MS     1000    /* 心跳周期(ESP 端 15s 超时判定用) */
#define APP_WIFI_SENSOR_MIN_GAP_MS  500     /* 传感器最小上报间隔(防抖动洪泛) */
#define APP_WIFI_CFG_INTERVAL_MS    2000    /* 配置/告警/版本上报周期(云端同步用) */
#define APP_WIFI_STAT_INTERVAL_MS   5000    /* 健康统计日志周期(排障/运维) */

/* 上电环回自检开关: 1 = 启动时跑一次 USART2 内部环回(排查链路用)
 * 注意: ESP 已接入并正在发帧时自检可能收到杂帧导致 FAIL 误判, 联机后置 0 */
#define APP_WIFI_SELFTEST_ON_BOOT   0

/* 台架调试: 1 = 把收到的每个原始字节以 hex 打印(判断对端是否在发/波特率是否错)
 *   收到 "5B 49 5D ..." (ASCII "[I]") = ESP 日志片段, 链路通但大量丢字节
 *   收到随机值 = 线路噪声; 一直无输出 = 对端没发数据 */
#define APP_WIFI_DEBUG_RAW_RX       0

/*--------------------- 帧协议常量(与 ESP 端一致) ---------------------*/
#define WF_HEAD1                    0xAA
#define WF_HEAD2                    0x55
#define WF_MAX_PAYLOAD              64
#define WF_MAX_SIZE                 (6 + WF_MAX_PAYLOAD)
#define WF_RESYNC_TIMEOUT_MS        50

/* CTRL_CMD 目标编码(与 Modbus 寄存器 0x0010/0x0011 语义对齐) */
#define WF_TARGET_RELAY             1
#define WF_TARGET_BUZZER            2

/*--------------------- 解析状态机 ---------------------*/
typedef enum {
    WPS_HEAD1 = 0,
    WPS_HEAD2,
    WPS_LEN,
    WPS_TYPE,
    WPS_PAYLOAD,
    WPS_CRC_L,
    WPS_CRC_H
} wf_parse_state_t;

static wf_parse_state_t ps_state = WPS_HEAD1;
static uint8_t  ps_len;
static uint8_t  ps_type;
static uint8_t  ps_payload[WF_MAX_PAYLOAD];
static uint8_t  ps_idx;
static uint16_t ps_crc;             /* 增量累计 CRC */
static uint8_t  ps_crc_l;
static rt_tick_t ps_last_tick;

/*--------------------- 运行状态 ---------------------*/
static rt_thread_t wifi_thread = RT_NULL;
static uint32_t wifi_baud = 0;

/* 统计(32 位对齐读写原子, 显示用途无需加锁) */
static uint32_t wf_rx_frame_cnt = 0;
static uint32_t wf_crc_err_cnt  = 0;
static uint32_t wf_tx_frame_cnt = 0;

/*-----------------------------------------------------------------------*/
/* CRC16 单字节增量更新 (Modbus: 多项式 0xA001 反射, 初值 0xFFFF)          */
/*   与 app_modbus.c 的 modbus_crc16 同算法, 帧协议双端一致                */
/*-----------------------------------------------------------------------*/
static uint16_t wf_crc16_update(uint16_t crc, uint8_t byte)
{
    uint8_t j;

    crc = (uint16_t)(crc ^ byte);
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
    return crc;
}

/*-----------------------------------------------------------------------*/
/* 打包一帧, 返回总字节数(0 = 参数非法)                                    */
/*-----------------------------------------------------------------------*/
static uint16_t wf_frame_pack(uint8_t *buf, uint8_t type,
                              const uint8_t *payload, uint8_t len)
{
    uint16_t crc = 0xFFFF;
    uint16_t i = 0;
    uint8_t  j;

    if ((buf == NULL) || (len > WF_MAX_PAYLOAD) ||
        ((payload == NULL) && (len > 0)))
    {
        return 0;
    }

    buf[i++] = WF_HEAD1;
    buf[i++] = WF_HEAD2;

    buf[i++] = len;
    crc = wf_crc16_update(crc, len);

    buf[i++] = type;
    crc = wf_crc16_update(crc, type);

    for (j = 0; j < len; j++)
    {
        buf[i++] = payload[j];
        crc = wf_crc16_update(crc, payload[j]);
    }

    buf[i++] = (uint8_t)(crc & 0xFFU);          /* CRC 低字节在前 */
    buf[i++] = (uint8_t)((crc >> 8) & 0xFFU);

    return i;
}

/*-----------------------------------------------------------------------*/
/* 发送一帧: 打包 + UART2 发送 + 统计                                     */
/*-----------------------------------------------------------------------*/
static ret_code_t wf_send_frame(uint8_t type, const uint8_t *payload, uint8_t len)
{
    uint8_t  frame[WF_MAX_SIZE];
    uint16_t total;
    ret_code_t ret;

    total = wf_frame_pack(frame, type, payload, len);
    if (total == 0)
    {
        return RET_ERR_PARAM;
    }

    ret = UART2_Write(frame, total);
    if (ret == RET_OK)
    {
        wf_tx_frame_cnt++;
    }
    else
    {
        LOG_W("send frame 0x%02X failed", type);
    }
    return ret;
}

/*-----------------------------------------------------------------------*/
/* 下行分发: 0x20 控制指令 -> 数据中心; 0x21 网络状态 -> 系统信息          */
/*-----------------------------------------------------------------------*/
static void wf_handle_ctrl(const uint8_t *payload, uint8_t len)
{
    uint8_t target;
    uint8_t value;
    uint8_t ack[2];

    if (len < 2)
    {
        LOG_W("ctrl frame bad len %u", len);
        return;
    }

    target = payload[0];
    value  = (payload[1] != 0) ? 1U : 0U;

    if (App_DataLock() != RET_OK)
    {
        LOG_W("ctrl drop: data lock busy");
        return;
    }

    if (target == WF_TARGET_RELAY)
    {
        g_sys_data.ctrl.relay_state = value;
    }
    else if (target == WF_TARGET_BUZZER)
    {
        g_sys_data.ctrl.beep_state = value;
    }
    else
    {
        App_DataUnlock();
        LOG_W("ctrl unknown target %u", target);
        return;
    }
    g_sys_data.ctrl.ctrl_tick = rt_tick_get();
    App_DataUnlock();

    App_DataMarkChanged();
    LOG_I("cloud ctrl: target=%u value=%u -> g_sys_data", target, value);

    /* 回执: [0]=被回执帧类型 [1]=结果(0=成功) */
    ack[0] = APP_WIFI_TYPE_CTRL_CMD;
    ack[1] = 0;
    (void)wf_send_frame(APP_WIFI_TYPE_CMD_ACK, ack, 2);
}

static void wf_handle_net_status(const uint8_t *payload, uint8_t len)
{
    static uint8_t last_flags = 0xFF;           /* 0xFF = 未初始化, 首帧必打日志 */
    uint8_t flags;

    if (len < 1)
    {
        return;
    }

    flags = (uint8_t)(payload[0] & 0x03U);      /* bit0=WiFi bit1=MQTT */

    if (App_DataLock() == RET_OK)
    {
        g_sys_data.info.net_connected = flags;
        App_DataUnlock();
    }

    /* ESP 每收到一次心跳都会回本帧(1s 一次), 只在状态变化时打日志防刷屏 */
    if (flags != last_flags)
    {
        last_flags = flags;
        App_DataMarkChanged();
        LOG_I("net status: wifi=%u mqtt=%u", flags & 1U, (flags >> 1) & 1U);
    }
}

/* 0x22 自诊断帧: 14B 小端载荷 -> g_sys_data.diag(供 OLED/运维查看)
 *   [0]复位原因 [1]启动次数 [2]状态位 [3]离线缓存数
 *   [4-5]缓存丢弃 [6-7]ESP串口CRC错 [8-9]收帧数 [10-11]发帧数 [12-13]MQTT重连数
 * 注意: 与 0x21 不同, 本帧同时携带 WiFi/MQTT 状态位, 一并刷新 net_connected,
 *       ESP 侧 10s 一帧, 即使漏收 0x21 状态也不会长期过期。 */
static void wf_handle_diag_status(const uint8_t *payload, uint8_t len)
{
    uint16_t drop_cnt;
    uint16_t crc_cnt;
    uint16_t rx_cnt;
    uint16_t tx_cnt;
    uint16_t reconn_cnt;

    if (len < 14)
    {
        LOG_W("diag frame too short: len=%u (expect 14)", len);
        return;
    }

    drop_cnt   = (uint16_t)(payload[4]  | ((uint16_t)payload[5]  << 8));
    crc_cnt    = (uint16_t)(payload[6]  | ((uint16_t)payload[7]  << 8));
    rx_cnt     = (uint16_t)(payload[8]  | ((uint16_t)payload[9]  << 8));
    tx_cnt     = (uint16_t)(payload[10] | ((uint16_t)payload[11] << 8));
    reconn_cnt = (uint16_t)(payload[12] | ((uint16_t)payload[13] << 8));

    if (App_DataLock() == RET_OK)
    {
        g_sys_data.diag.reset_reason   = payload[0];
        g_sys_data.diag.boot_count     = payload[1];
        g_sys_data.diag.offline_cached = payload[3];
        g_sys_data.diag.drop_count     = drop_cnt;
        g_sys_data.diag.crc_err        = crc_cnt;
        g_sys_data.diag.rx_frames      = rx_cnt;
        g_sys_data.diag.tx_frames      = tx_cnt;
        g_sys_data.diag.mqtt_reconn    = reconn_cnt;
        g_sys_data.diag.diag_tick      = rt_tick_get();
        g_sys_data.info.net_connected  = (uint8_t)(payload[2] & 0x03U);
        App_DataUnlock();
    }

    App_DataMarkChanged();

    /* 10s 一帧, 用 D 级避免刷屏; 排障时把日志级别放开即可看到 */
    LOG_D("esp diag: rst=%u boot=%u off=%u crc=%u reconn=%u",
          payload[0], payload[1], payload[3], crc_cnt, reconn_cnt);
}

/*-----------------------------------------------------------------------*/
/* 0x23 云端配置下发: [0]=配置项 [1-2]=值 u16 LE                            */
/*   1=光照阈值 2=规则使能 3=运行模式; 应答 0x30 [0x23,结果]               */
/*-----------------------------------------------------------------------*/
static void wf_handle_config_cmd(const uint8_t *payload, uint8_t len)
{
    uint8_t  ack[2] = { APP_WIFI_TYPE_CONFIG_CMD, 1U };
    uint8_t  item;
    uint16_t value;
    app_cfg_t cfg;

    if (len != 3U)
    {
        (void)wf_send_frame(APP_WIFI_TYPE_CMD_ACK, ack, 2);
        return;
    }

    item  = payload[0];
    value = (uint16_t)(payload[1] | ((uint16_t)payload[2] << 8));

    if (item == APP_WIFI_CFG_MODE)
    {
        if (value <= 1U)
        {
            if (App_DataLock() == RET_OK)
            {
                g_sys_data.ctrl.mode = (value != 0U) ? APP_MODE_MANUAL : APP_MODE_AUTO;
                g_sys_data.ctrl.ctrl_tick = rt_tick_get();
                App_DataUnlock();
                App_DataMarkChanged();
                ack[1] = 0U;
            }
        }
    }
    else if ((item == APP_WIFI_CFG_THRESHOLD) || (item == APP_WIFI_CFG_RULE))
    {
        App_ConfigSnapshot(&cfg);
        if (item == APP_WIFI_CFG_THRESHOLD)
        {
            cfg.light_threshold = value;        /* 0~4095 由 App_ConfigSave 校验 */
        }
        else
        {
            cfg.rule_enable = (value != 0U) ? 1U : 0U;
        }

        if (App_ConfigSave(&cfg) == RET_OK)
        {
            ack[1] = 0U;
        }
    }

    (void)wf_send_frame(APP_WIFI_TYPE_CMD_ACK, ack, 2);
    LOG_I("cloud cfg: item=%u value=%u result=%u", item, value, ack[1]);
}

static void wf_dispatch(uint8_t type, const uint8_t *payload, uint8_t len)
{
    wf_rx_frame_cnt++;

    switch (type)
    {
    case APP_WIFI_TYPE_CTRL_CMD:
        wf_handle_ctrl(payload, len);
        break;

    case APP_WIFI_TYPE_NET_STATUS:
        wf_handle_net_status(payload, len);
        break;

    case APP_WIFI_TYPE_DIAG_STATUS:
        wf_handle_diag_status(payload, len);
        break;

    case APP_WIFI_TYPE_CONFIG_CMD:
        wf_handle_config_cmd(payload, len);
        break;

    case APP_WIFI_TYPE_CONFIG_REPORT:
    case APP_WIFI_TYPE_SENSOR:
    case APP_WIFI_TYPE_HEARTBEAT:
    case APP_WIFI_TYPE_CMD_ACK:
        LOG_D("unexpected frame 0x%02X from ESP, ignore", type);
        break;

    default:
        LOG_D("unknown frame type 0x%02X len=%u", type, len);
        break;
    }
}

/*-----------------------------------------------------------------------*/
/* 逐字节喂解析状态机                                                      */
/*   返回 1 = 凑成一帧(type/payload/len 有效), 0 = 继续                       */
/*-----------------------------------------------------------------------*/
static int wf_parse_feed(uint8_t byte, uint8_t *out_type,
                         const uint8_t **out_payload, uint8_t *out_len)
{
    switch (ps_state)
    {
    case WPS_HEAD1:
        if (byte == WF_HEAD1)
        {
            ps_state = WPS_HEAD2;
            ps_last_tick = rt_tick_get();
        }
        break;

    case WPS_HEAD2:
        if (byte == WF_HEAD2)
        {
            ps_state = WPS_LEN;
            ps_last_tick = rt_tick_get();
        }
        else if (byte == WF_HEAD1)
        {
            ps_last_tick = rt_tick_get();       /* 连续 0xAA: 保持在等第二帧头 */
        }
        else
        {
            ps_state = WPS_HEAD1;
        }
        break;

    case WPS_LEN:
        if (byte > WF_MAX_PAYLOAD)
        {
            ps_state = WPS_HEAD1;               /* 长度非法: 重同步 */
            break;
        }
        ps_len = byte;
        ps_crc = 0xFFFF;
        ps_crc = wf_crc16_update(ps_crc, byte);
        ps_idx = 0;
        ps_state = WPS_TYPE;
        ps_last_tick = rt_tick_get();
        break;

    case WPS_TYPE:
        ps_type = byte;
        ps_crc = wf_crc16_update(ps_crc, byte);
        ps_state = (ps_len > 0) ? WPS_PAYLOAD : WPS_CRC_L;
        ps_last_tick = rt_tick_get();
        break;

    case WPS_PAYLOAD:
        ps_payload[ps_idx++] = byte;
        ps_crc = wf_crc16_update(ps_crc, byte);
        if (ps_idx >= ps_len)
        {
            ps_state = WPS_CRC_L;
        }
        ps_last_tick = rt_tick_get();
        break;

    case WPS_CRC_L:
        ps_crc_l = byte;
        ps_state = WPS_CRC_H;
        ps_last_tick = rt_tick_get();
        break;

    case WPS_CRC_H:
    {
        uint16_t rx_crc = (uint16_t)(((uint16_t)byte << 8) | ps_crc_l);

        ps_state = WPS_HEAD1;

        if (rx_crc == ps_crc)
        {
            *out_type    = ps_type;
            *out_payload = ps_payload;
            *out_len     = ps_len;
            return 1;
        }

        wf_crc_err_cnt++;
        LOG_W("frame crc err: calc=%04X recv=%04X", ps_crc, rx_crc);

        if (byte == WF_HEAD1)                   /* 末字节恰是新帧头: 不浪费 */
        {
            ps_state = WPS_HEAD2;
            ps_last_tick = rt_tick_get();
        }
        break;
    }

    default:
        ps_state = WPS_HEAD1;
        break;
    }

    return 0;
}

/*-----------------------------------------------------------------------*/
/* 帧中间态静默超时 -> 强制重同步(对方复位/掉线不会卡死状态机)              */
/*-----------------------------------------------------------------------*/
static void wf_parse_check_timeout(void)
{
    if (ps_state == WPS_HEAD1)
    {
        return;
    }

    if ((rt_tick_get() - ps_last_tick) >= rt_tick_from_millisecond(WF_RESYNC_TIMEOUT_MS))
    {
        ps_state = WPS_HEAD1;
        LOG_D("parse resync (half frame timeout)");
    }
}

/*-----------------------------------------------------------------------*/
/* 心跳: [0-3]=运行秒数 uint32 LE                                         */
/*-----------------------------------------------------------------------*/
static void wf_send_heartbeat(void)
{
    uint32_t uptime_sec = rt_tick_get() / RT_TICK_PER_SECOND;
    uint8_t  payload[4];

    payload[0] = (uint8_t)(uptime_sec & 0xFFU);
    payload[1] = (uint8_t)((uptime_sec >> 8) & 0xFFU);
    payload[2] = (uint8_t)((uptime_sec >> 16) & 0xFFU);
    payload[3] = (uint8_t)((uptime_sec >> 24) & 0xFFU);

    (void)wf_send_frame(APP_WIFI_TYPE_HEARTBEAT, payload, 4);
}

/*-----------------------------------------------------------------------*/
/* 传感器上报: [0-1]=温度 int16 LE(0.1℃) [2-3]=光照 u16 LE [4]=按键 [5]=触摸 */
/*-----------------------------------------------------------------------*/
static void wf_send_sensor(const app_sys_data_t *snap)
{
    int16_t  temp = snap->status.temperature;
    uint16_t light = snap->status.light;
    uint8_t  payload[6];

    payload[0] = (uint8_t)((uint16_t)temp & 0xFFU);
    payload[1] = (uint8_t)(((uint16_t)temp >> 8) & 0xFFU);
    payload[2] = (uint8_t)(light & 0xFFU);
    payload[3] = (uint8_t)((light >> 8) & 0xFFU);
    payload[4] = snap->status.key_state;
    payload[5] = snap->status.touch_state;

    (void)wf_send_frame(APP_WIFI_TYPE_SENSOR, payload, 6);
}

/*-----------------------------------------------------------------------*/
/* 配置/告警/版本上报: [0]=模式 [1]=规则 [2-3]=阈值 [4]=周期                */
/*                    [5]=继电器 [6]=蜂鸣器 [7]=告警码 [8]=OTAV版本        */
/*-----------------------------------------------------------------------*/
static void wf_send_config(void)
{
    app_sys_data_t snap;
    app_cfg_t      cfg;
    uint8_t        payload[9];

    if (App_DataGetSnapshot(&snap) != RET_OK)
    {
        return;
    }
    App_ConfigSnapshot(&cfg);

    payload[0] = snap.ctrl.mode;
    payload[1] = cfg.rule_enable;
    payload[2] = (uint8_t)(cfg.light_threshold & 0xFFU);
    payload[3] = (uint8_t)(cfg.light_threshold >> 8);
    payload[4] = cfg.sensor_period_s;
    payload[5] = snap.ctrl.relay_state;
    payload[6] = snap.ctrl.beep_state;
    payload[7] = snap.info.alarm_code;
    payload[8] = (uint8_t)(App_OtaGetVersion() & 0xFFU);

    (void)wf_send_frame(APP_WIFI_TYPE_CONFIG_REPORT, payload, 9);
}

/*-----------------------------------------------------------------------*/
/* WiFi 业务任务                                                          */
/*-----------------------------------------------------------------------*/
static void app_wifi_thread_entry(void *parameter)
{
    uint8_t  chunk[32];
    uint16_t len;
    uint8_t  type;
    const uint8_t *payload;
    uint8_t  plen;
    uint16_t i;

    rt_tick_t last_hb_tick = 0;
    rt_tick_t last_sensor_tick = 0;
    rt_tick_t last_cfg_tick = 0;
    rt_tick_t last_stat_tick = 0;

    app_sys_data_t snap;
    int16_t  last_temp  = 0x7FFF;               /* 不可能的值 -> 首轮必发 */
    uint16_t last_light = 0xFFFF;
    uint8_t  last_key   = 0xFF;
    uint8_t  last_touch = 0xFF;

    (void)parameter;

    if (UART2Dma_Init(wifi_baud) != RET_OK)
    {
        LOG_E("uart2 dma init failed");
    }

#if APP_WIFI_SELFTEST_ON_BOOT
    (void)UART2Dma_SelfTest(RT_NULL);
#endif

    LOG_I("wifi task ready, baud=%u, poll=%ums", wifi_baud, APP_WIFI_POLL_MS);

    /* 上电立即发一帧心跳: 链路是否正常在启动 10ms 内即可见(失败会打 W 日志) */
    wf_send_heartbeat();
    LOG_I("boot heartbeat sent");

    while (1)
    {
        rt_tick_t now = rt_tick_get();

        Health_Heartbeat(HEALTH_BIT_WIFI);

        /* ---------- 接收: 取包 -> 逐字节喂解析器 ---------- */
        while (UART2_ReadPacket(chunk, (uint16_t)sizeof(chunk), &len) == RET_OK)
        {
            if (len == 0)
            {
                break;
            }
#if APP_WIFI_DEBUG_RAW_RX
            rt_kprintf("[wifi raw %u]", (unsigned)len);
            for (i = 0; (i < len) && (i < 8); i++)
            {
                rt_kprintf(" %02X", chunk[i]);
            }
            rt_kprintf("\r\n");
#endif
            for (i = 0; i < len; i++)
            {
                if (wf_parse_feed(chunk[i], &type, &payload, &plen) == 1)
                {
                    wf_dispatch(type, payload, plen);
                }
            }
        }
        wf_parse_check_timeout();

        /* ---------- 心跳(1s) ---------- */
        if ((now - last_hb_tick) >= rt_tick_from_millisecond(APP_WIFI_HB_INTERVAL_MS))
        {
            last_hb_tick = now;
            wf_send_heartbeat();
        }

        /* ---------- 配置/告警/版本上报(2s) ---------- */
        if ((now - last_cfg_tick) >= rt_tick_from_millisecond(APP_WIFI_CFG_INTERVAL_MS))
        {
            last_cfg_tick = now;
            wf_send_config();
        }

        /* ---------- 传感器变化上报(最小间隔 500ms) ---------- */
        if (App_DataGetSnapshot(&snap) == RET_OK)
        {
            if ((snap.status.temperature != last_temp) ||
                (snap.status.light != last_light) ||
                (snap.status.key_state != last_key) ||
                (snap.status.touch_state != last_touch))
            {
                if ((now - last_sensor_tick) >=
                    rt_tick_from_millisecond(APP_WIFI_SENSOR_MIN_GAP_MS))
                {
                    last_sensor_tick = now;
                    last_temp  = snap.status.temperature;
                    last_light = snap.status.light;
                    last_key   = snap.status.key_state;
                    last_touch = snap.status.touch_state;
                    wf_send_sensor(&snap);
                }
            }
        }

        /* ---------- 周期健康统计(10s): 判断链路是"发不出"还是"收不到" ---------- */
        if ((now - last_stat_tick) >= rt_tick_from_millisecond(APP_WIFI_STAT_INTERVAL_MS))
        {
            last_stat_tick = now;
            LOG_I("stat: rx=%u tx=%u crc=%u idle=%u ovf=%u",
                  (unsigned)wf_rx_frame_cnt, (unsigned)wf_tx_frame_cnt,
                  (unsigned)wf_crc_err_cnt,
                  (unsigned)UART2_GetIdleCnt(), (unsigned)UART2_GetOverflowCnt());
        }

        rt_thread_mdelay(APP_WIFI_POLL_MS);
    }
}

/*-----------------------------------------------------------------------*/
/* 创建 WiFi 业务任务                                                    */
/*-----------------------------------------------------------------------*/
ret_code_t App_WifiInit(uint32_t baud)
{
    if (baud == 0)
    {
        return RET_ERR_PARAM;
    }

    wifi_baud = baud;

    wifi_thread = rt_thread_create("app_wifi", app_wifi_thread_entry, RT_NULL,
                                   APP_WIFI_TASK_STACK, APP_WIFI_TASK_PRIO, 20);
    if (wifi_thread == RT_NULL)
    {
        LOG_E("create wifi thread failed");
        return RET_ERR_HARDWARE;
    }

    rt_thread_startup(wifi_thread);
    LOG_I("wifi task started");
    return RET_OK;
}

void App_WifiGetStats(uint32_t *frames, uint32_t *crc_err, uint32_t *tx_frames)
{
    if (frames != NULL)
    {
        *frames = wf_rx_frame_cnt;
    }
    if (crc_err != NULL)
    {
        *crc_err = wf_crc_err_cnt;
    }
    if (tx_frames != NULL)
    {
        *tx_frames = wf_tx_frame_cnt;
    }
}
