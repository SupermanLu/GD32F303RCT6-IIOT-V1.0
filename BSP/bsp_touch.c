#define BSP_LOG_TAG             "bsp.touch"

/*************************************************************************/
/* bsp_touch.c —— 触摸按键 TTP223 驱动 (PC7)                              */
/*                                                                       */
/* TTP223 输出为推挽, MCU 侧本可浮空输入; 但板上无外部上拉, 故用 IPU     */
/* (上拉输入)双保险, 避免模块未贴/断线时引脚悬空读到随机值。                */
/* 模块配置为电平翻转(类自锁)模式: 上电为高, 每次触摸翻转。                */
/* 本驱动只做"读电平", 消抖/边沿检测属于 APP 层业务, 保持 BSP 纯净。       */
/*************************************************************************/

#include "bsp_touch.h"
#include "board_config.h"

/* 读引脚原始电平: 1=高 0=低 (内部使用, 不对外暴露) */
static uint8_t touch_read_level(void)
{
    return (gpio_input_bit_get(BSP_TOUCH_GPIO, BSP_TOUCH_PIN) != RESET) ? 1 : 0;
}

/* 初始化: 时钟 + 上拉输入, 并回读上电初始电平 */
ret_code_t TOUCH_Init(uint8_t *level)
{
    if (level == NULL) {
        LOG_E("TOUCH init: level is NULL");
        return RET_ERR_PARAM;
    }

    rcu_periph_clock_enable(BSP_TOUCH_CLK);
    gpio_init(BSP_TOUCH_GPIO, GPIO_MODE_IPU, GPIO_OSPEED_50MHZ, BSP_TOUCH_PIN);

    *level = touch_read_level();

    LOG_I("TOUCH init ok: PC7 (IPU input), initial level=%d", (int)(*level));
    return RET_OK;
}

/* 读当前电平: 1=高 0=低; 输出走指针参数, 返回值只表示调用结果 */
ret_code_t TOUCH_Read(uint8_t *level)
{
    if (level == NULL) {
        LOG_E("TOUCH read: level is NULL");
        return RET_ERR_PARAM;
    }

    *level = touch_read_level();
    LOG_D("TOUCH read: level=%d", (int)(*level));
    return RET_OK;
}
