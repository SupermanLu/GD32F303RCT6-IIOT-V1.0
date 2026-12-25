/*
 * Copyright (c) 2006-2019, RT-Thread Development Team
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Change Logs:
 * Date           Author       Notes
 * 2021-05-24                  the first version
 */

#include <rthw.h>
#include <rtthread.h>
#include "gd32f30x.h"                   // Device header
#include "Delay.h"
#include "bsp_uart.h"
#include "board_config.h"
#include "RT_Thread_demo.h"

#if defined(RT_USING_USER_MAIN) && defined(RT_USING_HEAP)
/*
 * Please modify RT_HEAP_SIZE if you enable RT_USING_HEAP
 * the RT_HEAP_SIZE max value = (sram size - ZI size), 1024 means 1024 bytes
 */
#define RT_HEAP_SIZE (15*1024)
static rt_uint8_t rt_heap[RT_HEAP_SIZE];

RT_WEAK void *rt_heap_begin_get(void)
{
    return rt_heap;
}

RT_WEAK void *rt_heap_end_get(void)
{
    return rt_heap + RT_HEAP_SIZE;
}
#endif

void rt_os_tick_callback(void)
{
    rt_interrupt_enter();
    
    rt_tick_increase();

    rt_interrupt_leave();
}
/**************/
void SysTick_Handler(void)
{
	
	rt_interrupt_enter();
	
	rt_tick_increase();  /* RT-Thread 系统时钟计数 */

  rt_interrupt_leave(); /* 退出中断时必须调用 */
	
}
/**************/
/**
 * This function will initial your board.
 */
void rt_hw_board_init(void)
{
	
	System_Init();//系统初始化
    
    SysTick_Config(SystemCoreClock / RT_TICK_PER_SECOND);
//#error "TODO 1: OS Tick Configuration."
//    /* 
//     * TODO 1: OS Tick Configuration
//     * Enable the hardware timer and call the rt_os_tick_callback function
//     * periodically with the frequency RT_TICK_PER_SECOND. 
//     */

//    /* Call components board initial (use INIT_BOARD_EXPORT()) */
#ifdef RT_USING_COMPONENTS_INIT
    rt_components_board_init();
#endif

#if defined(RT_USING_USER_MAIN) && defined(RT_USING_HEAP)	
    rt_system_heap_init(rt_heap_begin_get(), rt_heap_end_get());
#endif
}

#ifdef RT_USING_CONSOLE

static int uart_init(void)
{
	
//#error "TODO 2: Enable the hardware uart and config baudrate."
	BSP_UartInit(BSP_UART_BAUD);	/* BSP 层统一串口初始化, 波特率见 board_config.h */
    return 0;                                          
}
INIT_BOARD_EXPORT(uart_init);

void rt_hw_console_output(const char *str)
{
//#error "TODO 3: Output the string 'str' through the uart."
	rt_enter_critical();
	
	while(*str != '\0')		
	{
		if(*str == '\n')
		{
			  // GD32：发送一个字节数据（替换STM32的USART_SendData）
            usart_data_transmit(BSP_UART_PERIPH, '\r');
            // GD32：等待发送缓冲区空（关键：标志位是USART_FLAG_TBE，而非STM32的TXE）
            while(usart_flag_get(BSP_UART_PERIPH, USART_FLAG_TBE) == RESET);	
		}
		
		  // GD32：发送当前字节，指针自增（替换STM32的USART_SendData）
        usart_data_transmit(BSP_UART_PERIPH, *str++);							
        // GD32：等待上一字节发送完成
        while(usart_flag_get(BSP_UART_PERIPH, USART_FLAG_TBE) == RESET);	
	}
	rt_exit_critical();
}

#endif

