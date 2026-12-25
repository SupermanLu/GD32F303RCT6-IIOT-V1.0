/*
 * Copyright (c) 2006-2021, RT-Thread Development Team
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Change Logs:
 * Date           Author       Notes
 * 2026-11-05                  BSP 层宏化: USART0 -> BSP_UART_PERIPH
 */

#include <rthw.h>
#include <rtconfig.h>
#include "gd32f30x.h"                   // Device header
#include "board_config.h"
#include "bsp_uart.h"

#ifndef RT_USING_FINSH
#error Please uncomment the line <#include "finsh_config.h"> in the rtconfig.h 
#endif

#ifdef RT_USING_FINSH

/* 控制台接收: 从 BSP 接收环形缓冲取字节(USART0 RXNE 中断填充)
 *
 * 历史踩坑: 曾用"轮询 RBNE + 读 DATA + 清 RBNE"方式, 两个问题:
 *   1) RBNE 是"写 0 清除"型标志, 读完 DATA 再清标志会吞掉恰好在
 *      间隙新到的字节 -> 命令变 ccfg / cfeeriod;
 *   2) 轮询会被高优先级任务饿死, 单字节 DR 溢出丢字符。
 * 现改为中断 + 128B 环形缓冲, 读空时短暂让出 CPU。
 */
RT_WEAK char rt_hw_console_getchar(void)
{
    char ch = BSP_UartRxGet();

    if (ch < 0)
    {
        rt_thread_mdelay(5);        /* 缓冲空: 让出 CPU, 降低轮询占用 */
    }
    return ch;
}

#endif /* RT_USING_FINSH */
