#ifndef __OLED_H
#define __OLED_H 

#include "sys.h"
#include "stdlib.h"
#include "board_config.h"   /* 引脚映射统一在 board_config.h 管理, 迁移芯片只改那个文件 */

/* STM32 sys.h 自带的类型别名, GD32 工程没有, 在此补上 */
typedef uint8_t  u8;
typedef uint16_t u16;
typedef uint32_t u32;

//-----------------OLED端口定义(引脚来自board_config.h)----------------

#define OLED_SCL_Clr() gpio_bit_reset(BSP_OLED_SCL_GPIO,BSP_OLED_SCL_PIN)//SCL
#define OLED_SCL_Set() gpio_bit_set(BSP_OLED_SCL_GPIO,BSP_OLED_SCL_PIN)

#define OLED_SDA_Clr() gpio_bit_reset(BSP_OLED_SDA_GPIO,BSP_OLED_SDA_PIN)//SDA
#define OLED_SDA_Set() gpio_bit_set(BSP_OLED_SDA_GPIO,BSP_OLED_SDA_PIN)


#define OLED_CMD  0	//写命令
#define OLED_DATA 1	//写数据

void OLED_ClearPoint(u8 x,u8 y);
void OLED_ColorTurn(u8 i);
void OLED_DisplayTurn(u8 i);
void I2C_Start(void);
void I2C_Stop(void);
void I2C_WaitAck(void);
void Send_Byte(u8 dat);
void OLED_WR_Byte(u8 dat,u8 mode);
void OLED_DisPlay_On(void);
void OLED_DisPlay_Off(void);
void OLED_Refresh(void);
void OLED_Clear(void);
void OLED_DrawPoint(u8 x,u8 y,u8 t);
void OLED_DrawLine(u8 x1,u8 y1,u8 x2,u8 y2,u8 mode);
void OLED_DrawCircle(u8 x,u8 y,u8 r);
void OLED_ShowChar(u8 x,u8 y,u8 chr,u8 size1,u8 mode);
void OLED_ShowChar6x8(u8 x,u8 y,u8 chr,u8 mode);
void OLED_ShowString(u8 x,u8 y,u8 *chr,u8 size1,u8 mode);
void OLED_ShowNum(u8 x,u8 y,u32 num,u8 len,u8 size1,u8 mode);
void OLED_ShowChinese(u8 x,u8 y,u8 num,u8 size1,u8 mode);
void OLED_ScrollDisplay(u8 num,u8 space,u8 mode);
void OLED_ShowPicture(u8 x,u8 y,u8 sizex,u8 sizey,u8 BMP[],u8 mode);
void OLED_Init(void);

void OLED_I2C_Scan(void);

#endif
