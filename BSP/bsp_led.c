#define BSP_LOG_TAG "bsp.led"
#include "bsp_led.h"
#include "board_config.h"

/*************************************************************************/
/* bsp_led.c —— LED 驱动实现 (低电平点亮)                                 */
/*                                                                       */
/* 关键点:                                                               */
/*   1. 每个 LED 单独 rcu_periph_clock_enable + 单独 gpio_init,           */
/*      不再把 3 个 PIN 一次性或运算传入 gpio_init。                      */
/*      原因: 旧实现假设三灯同端口, 一旦硬件改版把某只灯挪到别的端口,     */
/*      一次 gpio_init 会把错误端口的引脚也配成输出, 属于隐性缺陷。       */
/*   2. 亮灭电平由 board_config.h 的 BSP_LED_ACTIVE_LEVEL 决定,           */
/*      本文件不出现任何 GPIOx / GPIO_PIN_x 字面量。                      */
/*************************************************************************/

/* 引脚描述: 与 board_config.h 的 BSP_LEDx_GPIO/PIN/CLK 一一对应 */
typedef struct {
    uint32_t gpio_port;
    uint32_t pin;
    uint32_t clk;
} led_pin_desc_t;

static const led_pin_desc_t led_pin[LED_ID_MAX] = {
    { BSP_LED1_GPIO, BSP_LED1_PIN, BSP_LED1_CLK },  /* LED1 = PB2  */
    { BSP_LED2_GPIO, BSP_LED2_PIN, BSP_LED2_CLK },  /* LED2 = PB10 */
    { BSP_LED3_GPIO, BSP_LED3_PIN, BSP_LED3_CLK },  /* LED3 = PB11 */
};

/* 按逻辑状态写引脚: on=1 亮, on=0 灭 */
static ret_code_t led_write(led_id_t id, uint8_t on)
{
    bit_status level;

#if (BSP_LED_ACTIVE_LEVEL == 0)
    /* 低电平点亮: 亮 -> 写 RESET(0), 灭 -> 写 SET(1) */
    level = (on != 0) ? RESET : SET;
#else
    /* 高电平点亮 */
    level = (on != 0) ? SET : RESET;
#endif

    gpio_bit_write(led_pin[id].gpio_port, led_pin[id].pin, level);
    return RET_OK;
}

/* 初始化全部 LED: 逐只使能时钟 + 逐只 gpio_init, 上电默认熄灭 */
ret_code_t LED_Init(void)
{
    uint8_t i;

    for (i = 0; i < (uint8_t)LED_ID_MAX; i++) {
        rcu_periph_clock_enable(led_pin[i].clk);
        gpio_init(led_pin[i].gpio_port,
                  GPIO_MODE_OUT_PP,
                  GPIO_OSPEED_50MHZ,
                  led_pin[i].pin);
        (void)led_write((led_id_t)i, 0);
    }

    LOG_I("LED init ok (num=%d, active_level=%d)",
          (int)LED_ID_MAX, (int)BSP_LED_ACTIVE_LEVEL);
    return RET_OK;
}

/* 点亮指定 LED */
ret_code_t LED_On(led_id_t id)
{
    if ((unsigned int)id >= (unsigned int)LED_ID_MAX) {
        LOG_W("LED_On: id(%d) 非法", (int)id);
        return RET_ERR_PARAM;
    }
    return led_write(id, 1);
}

/* 熄灭指定 LED */
ret_code_t LED_Off(led_id_t id)
{
    if ((unsigned int)id >= (unsigned int)LED_ID_MAX) {
        LOG_W("LED_Off: id(%d) 非法", (int)id);
        return RET_ERR_PARAM;
    }
    return led_write(id, 0);
}

/* 翻转指定 LED: 直接取反引脚输出电平, 与有效电平无关 */
ret_code_t LED_Toggle(led_id_t id)
{
    if ((unsigned int)id >= (unsigned int)LED_ID_MAX) {
        LOG_W("LED_Toggle: id(%d) 非法", (int)id);
        return RET_ERR_PARAM;
    }

    /* 取反引脚当前输出电平, 与有效电平定义无关 */
    if (gpio_output_bit_get(led_pin[id].gpio_port, led_pin[id].pin) == SET) {
        gpio_bit_write(led_pin[id].gpio_port, led_pin[id].pin, RESET);
    } else {
        gpio_bit_write(led_pin[id].gpio_port, led_pin[id].pin, SET);
    }
    return RET_OK;
}
