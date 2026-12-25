#define BSP_LOG_TAG             "bsp.beep"

/*************************************************************************/
/* bsp_beep.c —— 蜂鸣器驱动 (PC8, PNP 高侧, 低电平触发)                   */
/*                                                                       */
/* 电路: MCU PC8 -> 基极电阻 -> PNP(Q?) -> 蜂鸣器 -> GND                  */
/*       PC8 输出 0 -> PNP 导通 -> 蜂鸣器发声                             */
/* 极性由 board_config.h 的 BSP_BEEP_ACTIVE_LEVEL 决定, 换板只改配置不改码 */
/*************************************************************************/

#include "bsp_beep.h"
#include "board_config.h"

/* 引脚写入封装: 按有效电平极性输出, 避免 On/Off 里散落 #if 分支 */
static void beep_write(uint8_t active)
{
#if (BSP_BEEP_ACTIVE_LEVEL == 0)
    gpio_bit_write(BSP_BEEP_GPIO, BSP_BEEP_PIN, active ? RESET : SET);
#else
    gpio_bit_write(BSP_BEEP_GPIO, BSP_BEEP_PIN, active ? SET : RESET);
#endif
}

/* 初始化: 时钟 + 推挽输出 + 上电静音 */
ret_code_t BEEP_Init(void)
{
    rcu_periph_clock_enable(BSP_BEEP_CLK);
    gpio_init(BSP_BEEP_GPIO, GPIO_MODE_OUT_PP, GPIO_OSPEED_50MHZ, BSP_BEEP_PIN);

    BEEP_Off();                     /* 上电默认静音, 防止上电误响 */

    LOG_I("BEEP init ok: PC8 (PNP high-side, active %d)",
          (int)BSP_BEEP_ACTIVE_LEVEL);
    return RET_OK;
}

/* 发声: 按极性输出有效电平 */
ret_code_t BEEP_On(void)
{
    beep_write(1);
    LOG_D("BEEP on");
    return RET_OK;
}

/* 静音: 按极性输出无效电平 */
ret_code_t BEEP_Off(void)
{
    beep_write(0);
    LOG_D("BEEP off");
    return RET_OK;
}

/* 翻转: 读输出数据寄存器取反, 比维护软件状态变量可靠(不怕外部改写) */
ret_code_t BEEP_Toggle(void)
{
    if (gpio_output_bit_get(BSP_BEEP_GPIO, BSP_BEEP_PIN) != RESET) {
        gpio_bit_write(BSP_BEEP_GPIO, BSP_BEEP_PIN, RESET);
    } else {
        gpio_bit_write(BSP_BEEP_GPIO, BSP_BEEP_PIN, SET);
    }
    LOG_D("BEEP toggle");
    return RET_OK;
}
