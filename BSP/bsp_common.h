#ifndef __BSP_COMMON_H
#define __BSP_COMMON_H

/*************************************************************************/
/* bsp_common.h —— BSP 层公共定义 (统一错误码 + 日志分级 + 公共类型)       */
/*                                                                       */
/* 设计约束:                                                              */
/*   1. 本文件【只依赖 C 标准库与 RT-Thread】, 禁止包含 gd32f30x.h,       */
/*      这样 APP 层包含本文件不会间接引入底层库(符合分层铁律)。           */
/*   2. 所有 BSP 层对外 API 统一返回 ret_code_t, 禁止返回无意义 0/1。      */
/*   3. 日志统一使用 LOG_D/I/W/E, 淘汰裸 rt_kprintf。                      */
/*************************************************************************/

#include <stdint.h>
#include <stddef.h>     /* NULL */
#include <rtthread.h>

/*-----------------------------------------------------------------------*/
/* 1. 统一错误码                                                          */
/*-----------------------------------------------------------------------*/
typedef enum {
    RET_OK = 0,             /* 成功 */
    RET_ERR_PARAM,          /* 参数非法(空指针/越界/不支持) */
    RET_ERR_TIMEOUT,        /* 等待超时(硬件无应答/总线忙) */
    RET_ERR_HARDWARE,       /* 硬件错误(初始化失败/器件不存在) */
    RET_ERR_BUSY            /* 资源忙(邮箱满/正被占用) */
} ret_code_t;

/*-----------------------------------------------------------------------*/
/* 2. 日志分级 (轻量 Ulog 实现)                                          */
/*   RT-Thread Nano 3.1.5 未启用 ulog 组件, 此处用 rt_kprintf 实现同语义   */
/*   的 LOG_D/I/W/E, 输出格式: [等级/模块名] 内容                        */
/*                                                                       */
/*   用法: 每个 .c 文件在包含本头文件【之前】定义 BSP_LOG_TAG, 例如:      */
/*       #define BSP_LOG_TAG "bsp.key"                                   */
/*       #include "bsp_common.h"                                         */
/*                                                                       */
/*   日志等级(编译期裁剪): 0=全关 1=只E 2=+W 3=+I 4=+D, 默认 3            */
/*-----------------------------------------------------------------------*/
#ifndef BSP_LOG_TAG
#define BSP_LOG_TAG             "bsp"
#endif

#ifndef BSP_LOG_LEVEL
#define BSP_LOG_LEVEL           3
#endif

#define BSP_LOG_PRINT(lv, lv_ch, fmt, ...)                                  \
    do {                                                                    \
        if ((lv) <= BSP_LOG_LEVEL) {                                        \
            rt_kprintf("[%c/%s] " fmt "\r\n", lv_ch, BSP_LOG_TAG,           \
                       ##__VA_ARGS__);                                      \
        }                                                                   \
    } while (0)

#define LOG_D(fmt, ...)         BSP_LOG_PRINT(4, 'D', fmt, ##__VA_ARGS__)   /* 调试 */
#define LOG_I(fmt, ...)         BSP_LOG_PRINT(3, 'I', fmt, ##__VA_ARGS__)   /* 正常流转 */
#define LOG_W(fmt, ...)         BSP_LOG_PRINT(2, 'W', fmt, ##__VA_ARGS__)   /* 警告 */
#define LOG_E(fmt, ...)         BSP_LOG_PRINT(1, 'E', fmt, ##__VA_ARGS__)   /* 错误 */

#endif /* __BSP_COMMON_H */
