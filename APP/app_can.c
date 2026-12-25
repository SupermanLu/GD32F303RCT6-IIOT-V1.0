#define BSP_LOG_TAG             "app.can"
#include "app_can.h"

/*************************************************************************/
/* app_can.c —— CAN 业务: 回环自检 + 周期心跳 + 接收打印                  */
/*                                                                       */
/* 验证链路:                                                             */
/*   第一步(无需外部硬件): Loopback 自检 -> 验证控制器位时序/邮箱/过滤器   */
/*   第二步(需总线对端)  : 正常模式心跳 ID=0x100 -> 验证收发器/总线/接线   */
/*                                                                       */
/* 心跳帧 ID=0x100, 8 字节:                                               */
/*   [0] 序号递增  [1..2] 温度(0.1℃, 小端)  [3..4] 光照(小端)             */
/*   [5] 继电器   [6] 蜂鸣器               [7] 固定 0x5A 帧头尾校验       */
/* 数据一律取自 g_sys_data 快照, 不直接访问传感器驱动。                   */
/*************************************************************************/

#include <rtthread.h>
#include "bsp_can.h"
#include "app_data.h"
#include "app_health.h"

#define APP_CAN_TASK_PRIO       7       /* 低于 Modbus(5)/传感器(6), 周期任务 */
#define APP_CAN_TASK_STACK      512
#define APP_CAN_POLL_MS         20      /* 接收轮询周期 */
#define APP_CAN_HB_TICKS        (1000 / APP_CAN_POLL_MS)    /* 心跳间隔 1s */
#define APP_CAN_HB_ID           0x100

/* 硬件排查开关: 置 1 后上电先跑"强制显性/隐性各 8s"测量模式, 配合万用表
 * 量收发器 D(pin1)/R(pin4)/CANH/CANL 定位断点。已定位并修复(PA12 虚焊), 回 0 */
#define APP_CAN_MEASURE_BOOT    0

/* 心跳开关: 新 VP230 模块到货、总线接好后恢复 1, 每秒发 ID=0x100 周期心跳并统计 */
#define APP_CAN_HB_ENABLE       1

static rt_thread_t app_can_thread = RT_NULL;
static uint32_t s_can_baud = 0;

static uint32_t s_rx_cnt = 0;
#if APP_CAN_HB_ENABLE
static uint32_t s_tx_ok = 0;
static uint32_t s_tx_err = 0;
#endif

/* 十六进制帧日志(不依赖 libc 的 sprintf, 数据最多 8 字节) */
static void app_can_log_frame(const char *tag, uint32_t id,
                              const uint8_t *data, uint8_t len)
{
    static const char hex[] = "0123456789ABCDEF";
    char buf[8 * 3 + 1];
    uint8_t i;

    for (i = 0; (i < len) && (i < 8); i++) {
        buf[i * 3]     = hex[data[i] >> 4];
        buf[i * 3 + 1] = hex[data[i] & 0x0F];
        buf[i * 3 + 2] = ' ';
    }
    if (i > 0) {
        buf[i * 3 - 1] = '\0';              /* 去掉末尾空格 */
    } else {
        buf[0] = '\0';
    }

    LOG_I("%s id=0x%03X len=%u data=%s", tag, id, len, buf);
}

/* 收干 FIFO0 中的帧(非阻塞) */
static void app_can_rx_drain(void)
{
    uint32_t id;
    uint8_t data[8];
    uint8_t len;

    while (CAN_Recv(&id, data, &len, 0) == RET_OK) {
        s_rx_cnt++;
        app_can_log_frame("rx", id, data, len);
    }
}

/* CAN 业务任务入口 */
static void app_can_thread_entry(void *parameter)
{
#if APP_CAN_HB_ENABLE
    app_sys_data_t snap = {0};
    uint8_t hb[8];
    uint8_t seq = 0;
    uint32_t tick = 0;
    uint32_t err_log_div = 0;
#endif
    ret_code_t ret;

    (void)parameter;

    ret = CAN_Init(s_can_baud);
    if (ret != RET_OK) {
        LOG_E("can init failed, ret=%d", ret);
        return;
    }

    /* 第零步: 收发器模拟通路自检(TX->收发器->总线->RX 跟随性) */
    ret = CAN_TransceiverTest();
    if (ret == RET_OK) {
        LOG_I("transceiver selftest PASS");
    } else {
        LOG_E("transceiver selftest FAIL (查供电/焊接/Rs 脚/走线)");
    }

#if APP_CAN_MEASURE_BOOT
    /* 硬件排查: 强制显性/隐性各 8s, 配合万用表量 D/R/CANH/CANL */
    CAN_TransceiverMeasureHold();
#endif

    /* 第一步验证: 内部回环(自发自收), 不依赖总线对端 */
    ret = CAN_LoopbackTest();
    if (ret == RET_OK) {
        LOG_I("loopback selftest PASS");
    } else {
        LOG_E("loopback selftest FAIL, ret=%d", ret);
    }

    while (1) {
        Health_Heartbeat(HEALTH_BIT_CAN);
        app_can_rx_drain();

#if APP_CAN_HB_ENABLE
        if (++tick >= APP_CAN_HB_TICKS) {
            tick = 0;

            (void)App_DataGetSnapshot(&snap);
            hb[0] = seq++;
            hb[1] = (uint8_t)((uint16_t)snap.status.temperature & 0xFF);
            hb[2] = (uint8_t)((uint16_t)snap.status.temperature >> 8);
            hb[3] = (uint8_t)(snap.status.light & 0xFF);
            hb[4] = (uint8_t)(snap.status.light >> 8);
            hb[5] = snap.ctrl.relay_state;
            hb[6] = snap.ctrl.beep_state;
            hb[7] = 0x5A;

            ret = CAN_Send(APP_CAN_HB_ID, hb, sizeof(hb));
            if (ret == RET_OK) {
                s_tx_ok++;
                app_can_log_frame("tx", APP_CAN_HB_ID, hb, sizeof(hb));
            } else {
                s_tx_err++;
                /* 无总线对端时 ACK 超时会持续发生, 限频打印 */
                if ((err_log_div++ % 10) == 0) {
                    LOG_W("tx fail ret=%d", ret);
                    CAN_DumpRegs();
                }
            }

            LOG_I("stats tx_ok=%u tx_err=%u rx=%u", s_tx_ok, s_tx_err, s_rx_cnt);
        }
#endif

        rt_thread_mdelay(APP_CAN_POLL_MS);
    }
}

/* 创建 CAN 业务任务 */
ret_code_t App_CanInit(uint32_t baud)
{
    if (baud == 0) {
        return RET_ERR_PARAM;
    }
    s_can_baud = baud;

    app_can_thread = rt_thread_create("app_can", app_can_thread_entry, RT_NULL,
                                      APP_CAN_TASK_STACK, APP_CAN_TASK_PRIO, 20);
    if (app_can_thread == RT_NULL) {
        LOG_E("create can thread failed");
        return RET_ERR_HARDWARE;
    }

    rt_thread_startup(app_can_thread);
    LOG_I("can task started");
    return RET_OK;
}
