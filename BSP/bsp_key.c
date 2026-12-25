#define BSP_LOG_TAG "bsp.key"
#include "bsp_key.h"
#include "board_config.h"

/*************************************************************************/
/* bsp_key.c —— 按键驱动实现 (消抖 + 短按/长按识别)                       */
/*                                                                       */
/* 逻辑:                                                                 */
/*   1. 上拉输入, 低电平表示按下(BSP_KEY_ACTIVE_LEVEL)。                  */
/*   2. 消抖: 连续 KEY_DEBOUNCE_CNT 次采样电平一致才确认变化(10ms*2=20ms)。*/
/*   3. 长按: 按住时长 >= KEY_LONG_MS 上报一次 KEY_EVENT_LONG。          */
/*   4. 短按: 松开时若未报过长按且按住时长 > 0, 上报 KEY_EVENT_SHORT。    */
/*   KEY_Scan() 由 APP 线程每 KEY_SCAN_PERIOD_MS 毫秒调用一次。           */
/*************************************************************************/

#define KEY_SCAN_PERIOD_MS  10u     /* 调用周期(毫秒), 决定计时步长 */
#define KEY_DEBOUNCE_CNT    2u      /* 消抖次数: 连续 N 次相同才确认(20ms) */
#define KEY_LONG_MS         1000u   /* 长按阈值(毫秒) */

/* 每个按键的运行状态 */
typedef struct {
    uint8_t  raw_level;         /* 上次采样的原始电平(1=按下) */
    uint8_t  stable_level;      /* 消抖后的稳定电平(0=松开) */
    uint8_t  same_cnt;          /* 连续相同采样计数 */
    uint16_t press_ms;          /* 当前按住时长(毫秒) */
    uint8_t  long_reported;     /* 长按是否已上报(防止重复上报) */
} key_state_t;

static key_state_t key_state[KEY_ID_MAX];

/* 引脚描述表: 与 board_config.h 的 BSP_KEYx 宏对应 */
static const struct {
    uint32_t gpio_port;
    uint32_t pin;
    uint32_t clk;
} key_pin[KEY_ID_MAX] = {
    { BSP_KEY1_GPIO, BSP_KEY1_PIN, BSP_KEY1_CLK },  /* KEY1 = PC6 */
    { BSP_KEY2_GPIO, BSP_KEY2_PIN, BSP_KEY2_CLK },  /* KEY2 = PC4 */
    { BSP_KEY3_GPIO, BSP_KEY3_PIN, BSP_KEY3_CLK },  /* KEY3 = PC5 */
};

/* 读取按键原始状态: 1=按下 0=松开(已按有效电平换算) */
static uint8_t key_read_pressed(uint8_t index)
{
    uint8_t level;

    level = (gpio_input_bit_get(key_pin[index].gpio_port,
                                key_pin[index].pin) != RESET) ? 1 : 0;

#if (BSP_KEY_ACTIVE_LEVEL == 0)
    /* 低电平有效: 引脚=0 表示按下 */
    return (level == 0) ? 1 : 0;
#else
    return level;
#endif
}

/* 按键 GPIO 初始化: 上拉输入(外部已有 10K 上拉, 片内上拉为双保险) */
ret_code_t KEY_Init(void)
{
    uint8_t i;

    for (i = 0; i < (uint8_t)KEY_ID_MAX; i++) {
        rcu_periph_clock_enable(key_pin[i].clk);
        gpio_init(key_pin[i].gpio_port, GPIO_MODE_IPU,
                  GPIO_OSPEED_50MHZ, key_pin[i].pin);

        /* 状态复位: 松开态 */
        key_state[i].raw_level     = 0;
        key_state[i].stable_level  = 0;
        key_state[i].same_cnt      = 0;
        key_state[i].press_ms      = 0;
        key_state[i].long_reported = 0;
    }

    LOG_I("KEY init ok (num=%d, active_level=%d)",
          (int)KEY_ID_MAX, (int)BSP_KEY_ACTIVE_LEVEL);
    return RET_OK;
}

/* 按键扫描: 每 KEY_SCAN_PERIOD_MS 调用一次, 一次最多输出一个事件 */
ret_code_t KEY_Scan(key_msg_t *msg)
{
    uint8_t i;
    uint8_t pressed;

    if (msg == NULL) {
        LOG_E("KEY_Scan: msg 为空指针");
        return RET_ERR_PARAM;
    }

    /* 默认无事件 */
    msg->id    = KEY_ID_1;
    msg->event = KEY_EVENT_NONE;

    for (i = 0; i < (uint8_t)KEY_ID_MAX; i++) {
        pressed = key_read_pressed(i);

        /* ---- 1. 消抖: 电平变化时重新计数 ---- */
        if (pressed != key_state[i].raw_level) {
            key_state[i].raw_level = pressed;
            key_state[i].same_cnt  = 0;
        } else if (key_state[i].same_cnt < KEY_DEBOUNCE_CNT) {
            key_state[i].same_cnt++;
        }

        /* ---- 2. 确认电平变化, 产生按下/松开事件 ---- */
        if ((key_state[i].same_cnt >= KEY_DEBOUNCE_CNT) &&
            (pressed != key_state[i].stable_level)) {
            key_state[i].stable_level = pressed;

            if (pressed) {          /* 按下 */
                key_state[i].press_ms      = 0;
                key_state[i].long_reported = 0;
                msg->id    = (key_id_t)i;
                msg->event = KEY_EVENT_DOWN;
                return RET_OK;
            } else {                /* 松开 */
                msg->id = (key_id_t)i;
                /* 没报过长按且按住时长 > 0, 判为短按 */
                if (!key_state[i].long_reported && key_state[i].press_ms > 0) {
                    msg->event = KEY_EVENT_SHORT;
                } else {
                    msg->event = KEY_EVENT_UP;
                }
                key_state[i].press_ms = 0;
                return RET_OK;
            }
        }

        /* ---- 3. 按住期间计时, 到阈值上报一次长按 ---- */
        if (key_state[i].stable_level && !key_state[i].long_reported) {
            key_state[i].press_ms += KEY_SCAN_PERIOD_MS;
            if (key_state[i].press_ms >= KEY_LONG_MS) {
                key_state[i].long_reported = 1;
                msg->id    = (key_id_t)i;
                msg->event = KEY_EVENT_LONG;
                return RET_OK;
            }
        }
    }

    return RET_OK;      /* 无事件, msg->event 保持 KEY_EVENT_NONE */
}
