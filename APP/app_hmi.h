#ifndef __APP_HMI_H
#define __APP_HMI_H

#include "bsp_common.h"

/*************************************************************************/
/* app_hmi.h —— 工业 HMI 语义层: 页面调度 / 按键动作 / 告警评估 / LED 角色 */
/*                                                                       */
/*  页面(OLED): 0=主页面(过程值+输出+网络+告警)                          */
/*              1=调试页(地址/波特率/启动次数/固件版本)                   */
/*              2=ESP 诊断页                                              */
/*  按键: K1=翻页(暂停自动轮播 60s)                                       */
/*        K2=短按切换 AUTO/MANUAL; 长按强制回到 AUTO(失效安全)            */
/*        K3=MANUAL 下手动切换继电器(AUTO 下拒绝, 防误动)                 */
/*  LED : LED1=RUN(1Hz 心跳) LED2=NET(WiFi+MQTT 在线) LED3=ALM(告警)     */
/*                                                                       */
/*  说明: 本模块只写 g_sys_data(模式/告警/继电器指令), 硬件执行仍由         */
/*        app_ctrl 统一完成, 与云端控制共用同一通道。                      */
/*************************************************************************/

#define APP_HMI_PAGE_MAIN       0
#define APP_HMI_PAGE_DEBUG      1
#define APP_HMI_PAGE_DIAG       2
#define APP_HMI_PAGE_NUM        3

/* 初始化: 创建 HMI 任务(告警评估 + LED 驱动) */
void App_HmiInit(void);

/* 按键事件(由 app_key 调用): key_id 0~2, long_press 1=长按 */
void App_HmiKeyEvent(uint8_t key_id, uint8_t long_press);

/* 触摸事件(由 app_sensor 调用, 翻转自锁模式每次电平变化=一次触摸):
 *   有告警 -> 现场消音(关告警蜂鸣 + 记录已确认)
 *   无告警且 MANUAL -> 切换继电器(与 K3 等价, AUTO 下拒绝) */
void App_HmiTouchEvent(void);

/* 当前应显示的页面: 按键操作后保持 60s, 否则按 5s 自动轮播 */
uint8_t App_HmiGetPage(void);

#endif /* __APP_HMI_H */
