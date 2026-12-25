/*************************************************************************/
/* bsp_can.c —— CAN0 驱动                                                */
/*                                                                       */
/* 引脚: PA11=CAN0_RX(浮空输入)  PA12=CAN0_TX(复用推挽), 默认引脚无需重映射 */
/* 位时序: 12tq(同步段 1 + BS1=9tq + BS2=2tq, 采样点约 83%),              */
/*         分频 = APB1 时钟 / (波特率 * 12), 必须整除否则判参数错误。     */
/* 过滤器: 32 位掩码模式, 掩码全 0 = 接收全部帧进 FIFO0。                 */
/* 约束: 发送邮箱完成标志与接收等待均带超时计数, 禁止死等。               */
/*                                                                       */
/* ★工作模式坑: 位时序的 mode 字段必须用 CAN_NORMAL_MODE(0x00) /         */
/*   CAN_LOOPBACK_MODE(0x01); 不可用 CAN_MODE_NORMAL(0x02) —— 后者是     */
/*   CTL 寄存器旧宏, 写进 BTR 会变成 SILENT 静默模式(只收不发、不应答)。  */
/*************************************************************************/

#define BSP_LOG_TAG "bsp.can"

#include "bsp_can.h"
#include "board_config.h"

#define CAN_FLAG_TIMEOUT        100000  /* 发送完成标志等待超时计数 */
#define CAN_SELFTEST_TIMEOUT_MS 100     /* 回环自检接收超时 */
#define CAN_SELFTEST_ID         0x123   /* 回环自检帧 ID */

static uint32_t s_can_baud = 0;         /* CAN_Init 记录的波特率, 供自检复用 */

/* 等指定邮箱发送完成(超时保护)。mailbox: 0~2
 * 注意: CAN_FLAG_TME0/1/2 是"寄存器索引+位号"打包枚举, 不可移位换算, 用查表 */
static ret_code_t can_wait_tx_done(uint8_t mailbox)
{
    static const can_flag_enum tme_flag[3] = {
        CAN_FLAG_TME0, CAN_FLAG_TME1, CAN_FLAG_TME2
    };
    uint32_t timeout_cnt = CAN_FLAG_TIMEOUT;

    if (mailbox > 2) {
        return RET_ERR_PARAM;
    }

    while (can_flag_get(BSP_CAN_PERIPH, tme_flag[mailbox]) == RESET) {
        if (--timeout_cnt == 0) {
            return RET_ERR_TIMEOUT;
        }
    }
    return RET_OK;
}

/* 按指定工作模式配置 CAN0: 时钟 + GPIO + 位时序 + 过滤器
 * mode: CAN_NORMAL_MODE / CAN_LOOPBACK_MODE (gd32f30x_can.h 中的 BTR 模式值) */
static ret_code_t can_hw_config(uint32_t baud, uint8_t mode)
{
    uint32_t pclk1;
    uint32_t presc;
    can_parameter_struct can_para;
    can_filter_parameter_struct can_filter;

    if (baud == 0) {
        return RET_ERR_PARAM;
    }

    /* 1. 时钟: GPIOA + CAN0 */
    rcu_periph_clock_enable(BSP_CAN_GPIO_CLK);
    rcu_periph_clock_enable(BSP_CAN_CLK);

    /* 2. GPIO: TX 复用推挽, RX 上拉输入
     *    (收发器 R 脚为推挽输出, 上拉无害; 若 PA11 悬空, 上拉可避免误读成显性) */
    gpio_init(BSP_CAN_TX_GPIO, GPIO_MODE_AF_PP, GPIO_OSPEED_50MHZ, BSP_CAN_TX_PIN);
    gpio_init(BSP_CAN_RX_GPIO, GPIO_MODE_IPU, GPIO_OSPEED_50MHZ, BSP_CAN_RX_PIN);

    /* 3. 位时序: 总 tq = 1(同步) + 9(BS1) + 2(BS2) = 12
     *    分频 = APB1 时钟 / (波特率 * 12), 必须整除, 否则波特率有误差 */
    pclk1 = rcu_clock_freq_get(CK_APB1);
    if ((pclk1 % (baud * 12)) != 0) {
        LOG_E("baud %u not divisible, pclk1=%u", baud, pclk1);
        return RET_ERR_PARAM;
    }
    presc = pclk1 / (baud * 12);

    /* 4. CAN 参数 */
    can_struct_para_init(CAN_INIT_STRUCT, &can_para);
    can_para.working_mode          = mode;
    can_para.resync_jump_width     = CAN_BT_SJW_1TQ;
    can_para.time_segment_1        = CAN_BT_BS1_9TQ;
    can_para.time_segment_2        = CAN_BT_BS2_2TQ;
    can_para.time_triggered        = DISABLE;
    can_para.auto_bus_off_recovery = ENABLE;    /* 总线错误后自动恢复 */
    can_para.auto_wake_up          = ENABLE;
    can_para.auto_retrans          = ENABLE;    /* 自动重发 */
    can_para.prescaler             = (uint16_t)presc;

    if (can_init(BSP_CAN_PERIPH, &can_para) == ERROR) {
        LOG_E("can_init failed, presc=%u mode=%u", presc, mode);
        return RET_ERR_HARDWARE;
    }

    /* 5. 过滤器: 32 位掩码模式, 掩码全 0 = 全部帧都收, 送进 FIFO0 */
    can_struct_para_init(CAN_FILTER_STRUCT, &can_filter);
    can_filter.filter_number      = 0;
    can_filter.filter_mode        = CAN_FILTERMODE_MASK;
    can_filter.filter_bits        = CAN_FILTERBITS_32BIT;
    can_filter.filter_list_high   = 0;
    can_filter.filter_list_low    = 0;
    can_filter.filter_mask_high   = 0;
    can_filter.filter_mask_low    = 0;
    can_filter.filter_fifo_number = CAN_FIFO0;
    can_filter.filter_enable      = ENABLE;
    can_filter_init(&can_filter);

    /* 6. 模式证据: BTR[31:30] 应为 00(正常)/01(回环), 且 CTL.IWMOD=0;
     *    RX 电平应=1(隐性); 若=0 说明收发器/接线把 CAN_RX 拉成显性 */
    LOG_I("mode=%u BTR=0x%08X CTL=0x%08X RX=%d",
          mode, (unsigned)CAN_BT(BSP_CAN_PERIPH), (unsigned)CAN_CTL(BSP_CAN_PERIPH),
          gpio_input_bit_get(BSP_CAN_RX_GPIO, BSP_CAN_RX_PIN));

    return RET_OK;
}

/* 初始化 CAN0 为正常通信模式 */
ret_code_t CAN_Init(uint32_t baud)
{
    ret_code_t ret;

    ret = can_hw_config(baud, CAN_NORMAL_MODE);
    if (ret == RET_OK) {
        s_can_baud = baud;
        LOG_I("init done, baud=%u presc=%u mode=normal",
              baud, rcu_clock_freq_get(CK_APB1) / (baud * 12));
    }
    return ret;
}

/* 发送标准数据帧(11 位 ID, 0~8 字节) */
ret_code_t CAN_Send(uint32_t id, const uint8_t *data, uint8_t len)
{
    can_trasnmit_message_struct tx_msg;     /* 库内结构体名即 trasnmit(拼写如此) */
    uint8_t mailbox;
    uint8_t i;
    ret_code_t ret;

    if (len > 8) {
        return RET_ERR_PARAM;
    }
    if ((len > 0) && (data == RT_NULL)) {
        return RET_ERR_PARAM;
    }

    can_struct_para_init(CAN_TX_MESSAGE_STRUCT, &tx_msg);
    tx_msg.tx_sfid = id & 0x7FF;            /* 标准帧 11 位 ID */
    tx_msg.tx_efid = 0;
    tx_msg.tx_ff   = CAN_FF_STANDARD;
    tx_msg.tx_ft   = CAN_FT_DATA;
    tx_msg.tx_dlen = len;
    for (i = 0; i < len; i++) {
        tx_msg.tx_data[i] = data[i];
    }

    mailbox = can_message_transmit(BSP_CAN_PERIPH, &tx_msg);
    if (mailbox == CAN_NOMAILBOX) {
        LOG_W("tx mailbox full");
        return RET_ERR_BUSY;
    }

    ret = can_wait_tx_done(mailbox);
    if (ret != RET_OK) {
        LOG_E("tx timeout, id=0x%03X tec=%u",
              id, can_transmit_error_number_get(BSP_CAN_PERIPH));

        /* 撤销该邮箱的自动重发: 无总线对端(无 ACK)时若不撤销,
         * 邮箱会永久重发占满 3 个槽位, 后续发送全部 BUSY */
        can_transmission_stop(BSP_CAN_PERIPH, mailbox);
    }
    return ret;
}

/* 接收: 阻塞等待 FIFO0 有帧或超时 */
ret_code_t CAN_Recv(uint32_t *id, uint8_t *data, uint8_t *len, uint32_t timeout_ms)
{
    can_receive_message_struct rx_msg;
    uint32_t timeout_cnt = timeout_ms;
    uint8_t i;

    if ((id == RT_NULL) || (data == RT_NULL) || (len == RT_NULL)) {
        return RET_ERR_PARAM;
    }

    while (can_receive_message_length_get(BSP_CAN_PERIPH, CAN_FIFO0) == 0) {
        if (timeout_cnt == 0) {
            return RET_ERR_TIMEOUT;        /* 无帧直接返回, 由上层决定重试节奏 */
        }
        timeout_cnt--;
        rt_thread_mdelay(1);                /* 没数据就让出 CPU, 不空转 */
    }

    can_struct_para_init(CAN_RX_MESSAGE_STRUCT, &rx_msg);
    can_message_receive(BSP_CAN_PERIPH, CAN_FIFO0, &rx_msg);

    *id  = rx_msg.rx_sfid;                  /* 标准帧 ID */
    *len = rx_msg.rx_dlen;
    for (i = 0; (i < rx_msg.rx_dlen) && (i < 8); i++) {
        data[i] = rx_msg.rx_data[i];
    }

    can_fifo_release(BSP_CAN_PERIPH, CAN_FIFO0);    /* 释放 FIFO 准备收下一帧 */
    return RET_OK;
}

/* 内部回环自检: 切 Loopback -> 自发自收一帧比对 -> 恢复 Normal
 * Loopback 模式下控制器自己应答 ACK, 因此总线上无需第二个节点 */
ret_code_t CAN_LoopbackTest(void)
{
    static const uint8_t tx_data[8] = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88};
    uint32_t rx_id = 0;
    uint8_t rx_data[8] = {0};
    uint8_t rx_len = 0;
    uint8_t i;
    ret_code_t ret;

    if (s_can_baud == 0) {
        return RET_ERR_PARAM;               /* 未先调用 CAN_Init */
    }

    if (can_hw_config(s_can_baud, CAN_LOOPBACK_MODE) != RET_OK) {
        (void)can_hw_config(s_can_baud, CAN_NORMAL_MODE);
        return RET_ERR_HARDWARE;
    }

    ret = CAN_Send(CAN_SELFTEST_ID, tx_data, sizeof(tx_data));
    if (ret == RET_OK) {
        ret = CAN_Recv(&rx_id, rx_data, &rx_len, CAN_SELFTEST_TIMEOUT_MS);
    }

    /* 比对 ID / 长度 / 数据 */
    if ((ret == RET_OK) &&
        ((rx_id != CAN_SELFTEST_ID) || (rx_len != sizeof(tx_data)))) {
        ret = RET_ERR_HARDWARE;
    }
    if (ret == RET_OK) {
        for (i = 0; i < sizeof(tx_data); i++) {
            if (rx_data[i] != tx_data[i]) {
                ret = RET_ERR_HARDWARE;
                break;
            }
        }
    }

    /* 无论自检成败都恢复 Normal, 保证后续业务可用 */
    if (can_hw_config(s_can_baud, CAN_NORMAL_MODE) != RET_OK) {
        LOG_E("restore normal mode failed");
        return RET_ERR_HARDWARE;
    }

    if (ret != RET_OK) {
        LOG_E("loopback fail, id=0x%03X len=%u ret=%d", rx_id, rx_len, ret);
    }
    return ret;
}

/* 收发器通路自检: 把 PA12 临时切成普通 GPIO 手动拉显性/隐性,
 * 读 PA11 是否跟随 —— 验证 "MCU TX -> 收发器 -> 总线 -> R -> MCU RX" 模拟链路。
 * 判据: 拉低(显性)时 PA11 应=0; 拉高(隐性)时 PA11 应=1。
 * 失败含义: 收发器未供电/未焊/standby(Rs 拉高)/TX 或 RX 走线断/接反。
 * 注意: 执行期间总线上会出现显性电平, 务必确认总线上没有其他节点在通信。 */
ret_code_t CAN_TransceiverTest(void)
{
    ret_code_t ret = RET_OK;
    FlagStatus lv_dom;
    FlagStatus lv_rec;

    /* 1. 进初始化态停掉 CAN 控制器, 把两个引脚改为普通 GPIO */
    (void)can_working_mode_set(BSP_CAN_PERIPH, CAN_MODE_INITIALIZE);
    gpio_init(BSP_CAN_TX_GPIO, GPIO_MODE_OUT_PP, GPIO_OSPEED_50MHZ, BSP_CAN_TX_PIN);
    gpio_init(BSP_CAN_RX_GPIO, GPIO_MODE_IPU, GPIO_OSPEED_50MHZ, BSP_CAN_RX_PIN);

    /* 2. TXD=0(显性) -> 收发器应驱动总线显性 -> R 输出低 */
    gpio_bit_reset(BSP_CAN_TX_GPIO, BSP_CAN_TX_PIN);
    rt_thread_mdelay(2);
    lv_dom = gpio_input_bit_get(BSP_CAN_RX_GPIO, BSP_CAN_RX_PIN);

    /* 3. TXD=1(隐性) -> R 输出高 */
    gpio_bit_set(BSP_CAN_TX_GPIO, BSP_CAN_TX_PIN);
    rt_thread_mdelay(2);
    lv_rec = gpio_input_bit_get(BSP_CAN_RX_GPIO, BSP_CAN_RX_PIN);

    LOG_I("transceiver test: dominant->RX=%d(exp0) recessive->RX=%d(exp1)",
          lv_dom, lv_rec);

    if ((lv_dom != RESET) || (lv_rec != SET)) {
        ret = RET_ERR_HARDWARE;
    }

    /* 4. 恢复 CAN 复用功能并回到正常模式 */
    gpio_init(BSP_CAN_TX_GPIO, GPIO_MODE_AF_PP, GPIO_OSPEED_50MHZ, BSP_CAN_TX_PIN);
    if (can_working_mode_set(BSP_CAN_PERIPH, CAN_MODE_NORMAL) == ERROR) {
        ret = RET_ERR_HARDWARE;
    }
    return ret;
}

/* 强制显性/隐性测量模式(硬件排查专用): PA12 切 GPIO, 先拉低(显性)保持 8s,
 * 再拉高(隐性)保持 8s, 每段开始前打印提示, 结束后恢复 CAN 复用。
 * 判读表(黑表笔接 GND, 直流档):
 *   显性段: D(pin1)=0V; CANH 升高/CANL 降低; R(pin4)=0V; PA11=0
 *   隐性段: D(pin1)=3.3V; CANH≈CANL 空闲; R(pin4)=3.3V; PA11=1
 *   D 仍 3.3V        -> PA12->D 走线断
 *   D=0 但 R 仍 3.3V -> 芯片驱动器/接收器损坏(供电已排除)
 *   R=0 但 PA11=1   -> R->PA11 走线断 */
void CAN_TransceiverMeasureHold(void)
{
    /* 停 CAN 控制器, 两引脚切普通 GPIO */
    (void)can_working_mode_set(BSP_CAN_PERIPH, CAN_MODE_INITIALIZE);
    gpio_init(BSP_CAN_TX_GPIO, GPIO_MODE_OUT_PP, GPIO_OSPEED_50MHZ, BSP_CAN_TX_PIN);
    gpio_init(BSP_CAN_RX_GPIO, GPIO_MODE_IPU, GPIO_OSPEED_50MHZ, BSP_CAN_RX_PIN);

    /* 显性段: 分段延时, 不长时间饿死调度器 */
    gpio_bit_reset(BSP_CAN_TX_GPIO, BSP_CAN_TX_PIN);
    LOG_I("[measure] DOMINANT hold 8s: D=0V CANH-up CANL-down R=0V PA11=0");
    rt_thread_mdelay(8000);

    /* 隐性段 */
    gpio_bit_set(BSP_CAN_TX_GPIO, BSP_CAN_TX_PIN);
    LOG_I("[measure] RECESSIVE hold 8s: D=3.3V CANH=CANL-idle R=3.3V PA11=1");
    rt_thread_mdelay(8000);

    /* 恢复复用功能与正常模式 */
    gpio_init(BSP_CAN_TX_GPIO, GPIO_MODE_AF_PP, GPIO_OSPEED_50MHZ, BSP_CAN_TX_PIN);
    (void)can_working_mode_set(BSP_CAN_PERIPH, CAN_MODE_NORMAL);
    LOG_I("[measure] done, can restored");
}

/* 寄存器快照诊断: 一次打全 CTL/STAT/TSTAT/ERR/BT
 * 判读: BT[31:30]=00 正常 / 01 回环 / 10 静默(只收不发); CTL.bit0(IWMOD)=0
 *       STAT bit0=IWS(初始化态) bit1=SLPWS(睡眠态); ERR[7:0] 错误码
 *       ERR[23:16]=TEC 发送错误计数, ERR[31:24]=REC 接收错误计数 */
void CAN_DumpRegs(void)
{
    LOG_I("CTL=0x%08X STAT=0x%08X TSTAT=0x%08X ERR=0x%08X BT=0x%08X RX=%d",
          (unsigned)CAN_CTL(BSP_CAN_PERIPH),
          (unsigned)CAN_STAT(BSP_CAN_PERIPH),
          (unsigned)CAN_TSTAT(BSP_CAN_PERIPH),
          (unsigned)CAN_ERR(BSP_CAN_PERIPH),
          (unsigned)CAN_BT(BSP_CAN_PERIPH),
          gpio_input_bit_get(BSP_CAN_RX_GPIO, BSP_CAN_RX_PIN));
}
