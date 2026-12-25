#ifndef __RT_THREAD_DEMO_H
#define __RT_THREAD_DEMO_H

/*************************************************************************/
/* RT_Thread_demo.h —— 应用入口声明 (main 层)                             */
/*************************************************************************/

#include "gd32f30x.h"                   // Device header

typedef struct
{
    uint16_t flag1;
    uint16_t flag2;
    uint16_t flag3;
} global_flag;

void System_Init(void);                 /* 调度器启动前的基础初始化 */
void RT_Thread_demo(void);              /* 创建演示线程与 APP 业务任务 */

#endif /* __RT_THREAD_DEMO_H */
