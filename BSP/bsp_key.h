#ifndef __BSP_KEY_H
#define __BSP_KEY_H

/*************************************************************************/
/* bsp_key.h —— 按键驱动 (BSP 板级支持层)                                 */
/*                                                                       */
/* 硬件: TS-1101-C-W 轻触开关, 按下接地, 10K 外部上拉 + 100nF 消抖电容    */
/*       KEY1=PC6  KEY2=PC4  KEY3=PC5, 低电平有效                         */
/*       引脚定义见 board_config.h 的 BSP_KEYx_* 宏                       */
/*                                                                       */
/* API :                                                                 */
/*   KEY_Init()            初始化按键 GPIO(上拉输入)并复位状态           */
/*   KEY_Scan(msg)         扫描一次, 输出按键事件(无事件时 event=NONE)   */
/*                                                                       */
/* 用法:                                                                 */
/*   #include "bsp_key.h"                                                */
/*   KEY_Init();                                                         */
/*   每 10ms 调用一次:                                                    */
/*     key_msg_t msg;                                                    */
/*     if (KEY_Scan(&msg) == RET_OK && msg.event != KEY_EVENT_NONE) {    */
/*         ...                                                           */
/*     }                                                                 */
/*                                                                       */
/* 注意: 本头文件只依赖 bsp_common.h, 不含 gd32f30x.h / board_config.h。  */
/*************************************************************************/

#include "bsp_common.h"
#include <stddef.h>

/* 按键编号 */
typedef enum {
    KEY_ID_1 = 0,       /* KEY1 = PC6 */
    KEY_ID_2,           /* KEY2 = PC4 */
    KEY_ID_3,           /* KEY3 = PC5 */
    KEY_ID_MAX          /* 按键个数 */
} key_id_t;

/* 按键事件 */
typedef enum {
    KEY_EVENT_NONE = 0, /* 无事件 */
    KEY_EVENT_DOWN,     /* 按下(消抖后确认) */
    KEY_EVENT_UP,       /* 松开(长按松开后也上报此事件) */
    KEY_EVENT_SHORT,    /* 短按: 按下后在长按阈值内松开 */
    KEY_EVENT_LONG      /* 长按: 按住超过阈值(只报一次) */
} key_event_t;

/* 事件结构: 哪个键 + 什么事件 */
typedef struct {
    key_id_t    id;
    key_event_t event;
} key_msg_t;

ret_code_t KEY_Init(void);                  /* 按键 GPIO 初始化(上拉输入) */
ret_code_t KEY_Scan(key_msg_t *msg);        /* 扫描一次, 每 10ms 调用一次 */

#endif /* __BSP_KEY_H */
