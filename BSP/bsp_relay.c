#define BSP_LOG_TAG             "bsp.relay"

/*************************************************************************/
/* bsp_relay.c —— 继电器驱动 (PA15, 光耦 LTV-817 隔离)                    */
/*                                                                       */
/* ★PA15 = JTDI: 复位后默认为 JTAG 数据输入, 不关闭 JTAG 则无法当 GPIO。  */
/*   本文件 Init 时执行 GPIO_SWJ_SWDPENABLE_REMAP, 关闭 JTAG 保留 SWD,     */
/*   该操作同时释放 PA15(JTDI)/PB3(JTDO)/PB4(NJTRST), 因此 TM1650(PB3)    */
/*   与电机 PWMA(PB4) 也依赖它; 重复调用是幂等的, 无害。                  */
/*   SWD 烧录/调试使用 SWDIO(PA13)+SWCLK(PA14), 不受影响, 调试器不掉线。   */
/*************************************************************************/

#include "bsp_relay.h"
#include "board_config.h"

/* 初始化: 关 JTAG 留 SWD -> 时钟 -> 推挽输出 -> 默认断开 */
ret_code_t RELAY_Init(void)
{
    /* ★必须先关闭 JTAG, 否则 PA15 仍被 JTAG 占用, gpio_init 配了也无效 */
    rcu_periph_clock_enable(RCU_AF);
    gpio_pin_remap_config(GPIO_SWJ_SWDPENABLE_REMAP, ENABLE);

    rcu_periph_clock_enable(BSP_RELAY_CLK);
    gpio_init(BSP_RELAY_GPIO, GPIO_MODE_OUT_PP, GPIO_OSPEED_50MHZ, BSP_RELAY_PIN);

    RELAY_Off();                    /* 上电默认断开, 避免误吸合 */

    LOG_I("RELAY init ok: PA15 (JTAG disabled, SWD kept, default OFF)");
    return RET_OK;
}

/* 寄存器快照(诊断): 对照"寄存器认为的状态"与"引脚实测电平"
 *   MD=3(CNF=0) => PA15 已配置为 50MHz 推挽输出
 *   MD!=3       => gpio_init 没生效(被 AFIO/JTAG 复用抢占或配置被覆盖)
 *   OCTL=1      => 输出寄存器已置 1(若 MD=3 且引脚仍低 => 芯片脚到铜线断) */
void RELAY_DumpRegs(void)
{
    uint32_t ctl1 = GPIO_CTL1(BSP_RELAY_GPIO);
    uint32_t octl = GPIO_OCTL(BSP_RELAY_GPIO);
    uint32_t pcf  = AFIO_PCF0;

    LOG_I("GPIOA CTL1=%08X OCTL=%08X AFIO_PCF=%08X",
          (unsigned int)ctl1, (unsigned int)octl, (unsigned int)pcf);
    LOG_I("PA15: MD=%u CNF=%u OCTL=%u (ON 时期望 3/0/1)",
          (unsigned int)((ctl1 >> 28) & 3U),        /* MD15 = CTL1 bits 29:28 */
          (unsigned int)((ctl1 >> 30) & 3U),        /* CNF15 = CTL1 bits 31:30 */
          (unsigned int)((octl >> 15) & 1U));
}

/* 吸合: PA15 高电平 -> 光耦导通 -> 三极管导通 -> 线圈得电
 * 若实板吸合逻辑相反, 只对调 On/Off 的电平即可, 不影响上层业务 */
ret_code_t RELAY_On(void)
{
    gpio_bit_write(BSP_RELAY_GPIO, BSP_RELAY_PIN, SET);
    RELAY_DumpRegs();
    LOG_I("RELAY on");
    return RET_OK;
}

/* 断开: PA15 低电平 -> 光耦截止 -> 线圈失电 */
ret_code_t RELAY_Off(void)
{
    gpio_bit_write(BSP_RELAY_GPIO, BSP_RELAY_PIN, RESET);
    RELAY_DumpRegs();
    LOG_D("RELAY off");
    return RET_OK;
}
