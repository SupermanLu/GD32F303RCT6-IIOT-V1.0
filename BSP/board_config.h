#ifndef __BOARD_CONFIG_H
#define __BOARD_CONFIG_H

/*************************************************************************/
/* board_config.h —— 板级配置中心 (全工程唯一引脚/时钟/设备名入口)         */
/*                                                                       */
/* 铁律:                                                                  */
/*   1. 所有引脚/时钟/外设参数只在本文件定义, 命名统一 BSP_<模块>_<字段>。 */
/*   2. BSP 驱动层严禁出现 GPIOA / GPIO_PIN_x 等字面量。                   */
/*   3. 迁移到 GD32F470 时只改本文件(端口/时钟名按 F4 库调整)。             */
/*************************************************************************/

#include "gd32f30x.h"

/* 硬件未焊好时置 1: 驱动返回仿真数据, 便于无硬件调试业务逻辑(Mock) */
#define BSP_MOCK_ENABLE         0

/*=======================================================================*/
/* 1. LED (低电平点亮: 引脚输出0=灯亮)                                    */
/*    LED1=PB2  LED2=PB10  LED3=PB11                                      */
/*    PB2=BOOT1: BOOT0 接地(Flash启动)时可自由作 IO                       */
/*=======================================================================*/

#define BSP_LED_NUM             3

#define BSP_LED1_GPIO           GPIOB
#define BSP_LED1_PIN            GPIO_PIN_2
#define BSP_LED1_CLK            RCU_GPIOB

#define BSP_LED2_GPIO           GPIOB
#define BSP_LED2_PIN            GPIO_PIN_10
#define BSP_LED2_CLK            RCU_GPIOB

#define BSP_LED3_GPIO           GPIOB
#define BSP_LED3_PIN            GPIO_PIN_11
#define BSP_LED3_CLK            RCU_GPIOB

#define BSP_LED_ACTIVE_LEVEL    0       /* 低电平点亮: ON=写0 */

/*=======================================================================*/
/* 2. 按键 (TS-1101-C-W, 按下接地, 10K上拉+100nF消抖)                     */
/*    KEY1=PC6  KEY2=PC4  KEY3=PC5                                        */
/*=======================================================================*/

#define BSP_KEY_NUM             3

#define BSP_KEY1_GPIO           GPIOC
#define BSP_KEY1_PIN            GPIO_PIN_6
#define BSP_KEY1_CLK            RCU_GPIOC

#define BSP_KEY2_GPIO           GPIOC
#define BSP_KEY2_PIN            GPIO_PIN_4
#define BSP_KEY2_CLK            RCU_GPIOC

#define BSP_KEY3_GPIO           GPIOC
#define BSP_KEY3_PIN            GPIO_PIN_5
#define BSP_KEY3_CLK            RCU_GPIOC

#define BSP_KEY_ACTIVE_LEVEL    0       /* 低电平有效 */

/*=======================================================================*/
/* 3. 光敏电阻 (PB0 -> ADC0 通道8, GL5506+TLC2272 放大)                   */
/*=======================================================================*/

#define BSP_LIGHT_GPIO          GPIOB
#define BSP_LIGHT_PIN           GPIO_PIN_0
#define BSP_LIGHT_CLK           RCU_GPIOB
#define BSP_LIGHT_ADC           ADC0
#define BSP_LIGHT_CHANNEL       ADC_CHANNEL_8

/*=======================================================================*/
/* 4. OLED (SSD1306 0.96寸 4脚 I2C 模块, 软件 I2C)                       */
/*    SCL->PC12  SDA->PD2                                                 */
/*=======================================================================*/

#define BSP_OLED_SCL_GPIO       GPIOC
#define BSP_OLED_SCL_PIN        GPIO_PIN_12
#define BSP_OLED_SCL_CLK        RCU_GPIOC
#define BSP_OLED_SDA_GPIO       GPIOD
#define BSP_OLED_SDA_PIN        GPIO_PIN_2
#define BSP_OLED_SDA_CLK        RCU_GPIOD
#define BSP_OLED_ADDR           0x78    /* 8位含写位, 以I2C扫描结果为准 */

/*=======================================================================*/
/* 5. 调试串口 USART0 (CH340X USB转串口, 日志/finsh 输出)                 */
/*    PB6=TX  PB7=RX  —— 必须用重映射组!                                  */
/*    PA9/PA10 是三相电机 PWM(TIMER0_CH1/CH2), 绝不能配成串口              */
/*=======================================================================*/

#define BSP_UART_PERIPH         USART0
#define BSP_UART_PIN_GROUP      1       /* 1 = PB6/PB7(接CH340X, 正确) */
#define BSP_UART_BAUD           115200
#define BSP_UART_IRQn           USART0_IRQn     /* 控制台接收中断(环形缓冲) */
#define BSP_UART_IRQ_PREEMPT    2               /* 与 USART1/USART2 接收中断同级 */
#define BSP_UART_IRQ_SUB        0
#define BSP_UART_RX_RING_SIZE   128             /* 控制台接收环形缓冲大小 */

#if (BSP_UART_PIN_GROUP == 0)
#define BSP_UART_TX_GPIO        GPIOA
#define BSP_UART_TX_PIN         GPIO_PIN_9
#define BSP_UART_RX_GPIO        GPIOA
#define BSP_UART_RX_PIN         GPIO_PIN_10
#define BSP_UART_GPIO_CLK       RCU_GPIOA
#else
#define BSP_UART_TX_GPIO        GPIOB
#define BSP_UART_TX_PIN         GPIO_PIN_6
#define BSP_UART_RX_GPIO        GPIOB
#define BSP_UART_RX_PIN         GPIO_PIN_7
#define BSP_UART_GPIO_CLK       RCU_GPIOB
#endif

/*=======================================================================*/
/* 6. RS485 (USART1, MAX3485)                                            */
/*    DI(TX)->PA2  RO(RX)->PA3  DE/#RE->PB1 (高=发送, 低=接收)            */
/*=======================================================================*/

#define BSP_RS485_USART         USART1
#define BSP_RS485_CLK           RCU_USART1
#define BSP_RS485_GPIO_CLK      RCU_GPIOA
#define BSP_RS485_TX_GPIO       GPIOA
#define BSP_RS485_TX_PIN        GPIO_PIN_2
#define BSP_RS485_RX_GPIO       GPIOA
#define BSP_RS485_RX_PIN        GPIO_PIN_3
#define BSP_RS485_BAUD          9600    /* 标准 Modbus 波特率; 已换正经 USB-RS485 模块, 恢复正常 A/B 总线链路 */

/* TTL 直连旁路开关 (调试期临时方案):
 * 1 = USART1 裸 TTL 模式: 模块 TTL 端直连 PA2/PA3, 板载 RS485 芯片旁路
 *     (DE/RE 常高 => 芯片发送态 => RO 高阻, 让出 PA3; SendBuf 跳过 DE 切换)
 * 0 = 正常 RS485 半双工模式 (已换正经 USB-RS485 模块, 当前用 0) */
#define BSP_RS485_TTL_BYPASS    0

#define BSP_RS485_DE_GPIO       GPIOB
#define BSP_RS485_DE_PIN        GPIO_PIN_1
#define BSP_RS485_DE_CLK        RCU_GPIOB

/* 联调辅助(试验台架专用): 外部主站用裸 MAX3485 模块时, 其 EN(DE//RE) 脚
 * 由本机 GPIO 反相驱动: 本机发送时拉低(主站切接收, 避免双驱动抢总线),
 * 空闲时拉高(主站可发送)。正式产品接标准 RS485 主站时置 0。
 * 引脚借用 PA4(母线电压采样 ADC0_CH4, 本版本电机未焊接) */
#define BSP_RS485_MASTER_EN_ENABLE  1
#define BSP_RS485_MASTER_EN_GPIO    GPIOA
#define BSP_RS485_MASTER_EN_PIN     GPIO_PIN_4
#define BSP_RS485_MASTER_EN_CLK     RCU_GPIOA

/*=======================================================================*/
/* 7. CAN (CAN0, SN65HVD230)                                             */
/*    PA11=CAN0_RX  PA12=CAN0_TX (CAN0 默认引脚, 无需重映射)              */
/*=======================================================================*/

#define BSP_CAN_PERIPH          CAN0
#define BSP_CAN_CLK             RCU_CAN0
#define BSP_CAN_GPIO_CLK        RCU_GPIOA
#define BSP_CAN_TX_GPIO         GPIOA
#define BSP_CAN_TX_PIN          GPIO_PIN_12
#define BSP_CAN_RX_GPIO         GPIOA
#define BSP_CAN_RX_PIN          GPIO_PIN_11
#define BSP_CAN_BAUD            500000

/*=======================================================================*/
/* 8. SPI Flash (W25Q128, SPI0)                                          */
/*    SCK->PA5  MISO->PA6  MOSI->PA7                                     */
/*    ★硬件缺陷(功能表#1): /CS 未接 MCU, 改版/飞线前不可用                */
/*    PA4 是母线电压采样(ADC0_CH4), 不是 CS!                              */
/*=======================================================================*/

#define BSP_SPI_FLASH_SPI       SPI0
#define BSP_SPI_FLASH_CLK       RCU_SPI0
#define BSP_SPI_FLASH_GPIO_CLK  RCU_GPIOA
#define BSP_SPI_FLASH_SCK_GPIO  GPIOA
#define BSP_SPI_FLASH_SCK_PIN   GPIO_PIN_5
#define BSP_SPI_FLASH_MISO_GPIO GPIOA
#define BSP_SPI_FLASH_MISO_PIN  GPIO_PIN_6
#define BSP_SPI_FLASH_MOSI_GPIO GPIOA
#define BSP_SPI_FLASH_MOSI_PIN  GPIO_PIN_7

/* CS 未定: 飞线后填入并取消注释, 驱动才会参与编译 */
/* #define BSP_SPI_FLASH_CS_GPIO   GPIOA */
/* #define BSP_SPI_FLASH_CS_PIN    GPIO_PIN_x */

/*=======================================================================*/
/* 9. EEPROM AT24C02 (软件 I2C)                                          */
/*    SCL->PB8  SDA->PB9  (A0/A1/A2=GND, WP=GND 允许写)                   */
/*=======================================================================*/

#define BSP_AT24C_SCL_GPIO      GPIOB
#define BSP_AT24C_SCL_PIN       GPIO_PIN_8
#define BSP_AT24C_SCL_CLK       RCU_GPIOB
#define BSP_AT24C_SDA_GPIO      GPIOB
#define BSP_AT24C_SDA_PIN       GPIO_PIN_9
#define BSP_AT24C_SDA_CLK       RCU_GPIOB
#define BSP_AT24C_DEV_ADDR      0xA0    /* 8位含写位(7位地址0x50) */
#define BSP_AT24C_ADDR_BYTES    1       /* AT24C02~16=1; AT24C32以上=2 */
#define BSP_AT24C_PAGE_SIZE     8       /* AT24C02 页大小 */

/*=======================================================================*/
/* 10. TM1650 数码管驱动 (类 I2C 两线)                                    */
/*     SCL->PC13  SDA->PB3                                                */
/*     ★PB3 = JTDO: 初始化时关 JTAG 留 SWD                                */
/*=======================================================================*/

#define BSP_TM1650_SCL_GPIO     GPIOC
#define BSP_TM1650_SCL_PIN      GPIO_PIN_13
#define BSP_TM1650_SCL_CLK      RCU_GPIOC
#define BSP_TM1650_SDA_GPIO     GPIOB
#define BSP_TM1650_SDA_PIN      GPIO_PIN_3
#define BSP_TM1650_SDA_CLK      RCU_GPIOB
#define BSP_TM1650_DIGIT_NUM    4       /* 板上 4 位数码管(2026-12-01 全亮诊断实测确认) */

/*=======================================================================*/
/* 11. DS18B20 (单总线, DQ->PC9)                                          */
/*=======================================================================*/

#define BSP_DS18B20_GPIO        GPIOC
#define BSP_DS18B20_PIN         GPIO_PIN_9
#define BSP_DS18B20_CLK         RCU_GPIOC

/*=======================================================================*/
/* 12. 蜂鸣器 (PC8, PNP 高侧, 低电平触发)                                 */
/*=======================================================================*/

#define BSP_BEEP_GPIO           GPIOC
#define BSP_BEEP_PIN            GPIO_PIN_8
#define BSP_BEEP_CLK            RCU_GPIOC
#define BSP_BEEP_ACTIVE_LEVEL   0       /* 低电平触发 */

/*=======================================================================*/
/* 13. 触摸按键 TTP223 (PC7, 电平翻转/类自锁模式)                         */
/*=======================================================================*/

#define BSP_TOUCH_GPIO          GPIOC
#define BSP_TOUCH_PIN           GPIO_PIN_7
#define BSP_TOUCH_CLK           RCU_GPIOC

/*=======================================================================*/
/* 14. 继电器 (PA15, 光耦 LTV-817 隔离驱动)                               */
/*    ★PA15 = JTDI: 必须先关 JTAG 留 SWD                                  */
/*=======================================================================*/

#define BSP_RELAY_GPIO          GPIOA
#define BSP_RELAY_PIN           GPIO_PIN_15
#define BSP_RELAY_CLK           RCU_GPIOA

/*=======================================================================*/
/* 15. 直流电机 TB6612 (资源预留, 驱动未写)                               */
/*    PWMA=PB4(★NJTRST)  PWMB=PB5                                        */
/*    AIN1=PC1  AIN2=PC0  BIN1=PC3  BIN2=PC2                             */
/*=======================================================================*/

#define BSP_MOTOR_PWMA_GPIO     GPIOB
#define BSP_MOTOR_PWMA_PIN      GPIO_PIN_4
#define BSP_MOTOR_PWMB_GPIO     GPIOB
#define BSP_MOTOR_PWMB_PIN      GPIO_PIN_5
#define BSP_MOTOR_GPIO_CLK      RCU_GPIOB
#define BSP_MOTOR_AIN1_GPIO     GPIOC
#define BSP_MOTOR_AIN1_PIN      GPIO_PIN_1
#define BSP_MOTOR_AIN2_GPIO     GPIOC
#define BSP_MOTOR_AIN2_PIN      GPIO_PIN_0
#define BSP_MOTOR_BIN1_GPIO     GPIOC
#define BSP_MOTOR_BIN1_PIN      GPIO_PIN_3
#define BSP_MOTOR_BIN2_GPIO     GPIOC
#define BSP_MOTOR_BIN2_PIN      GPIO_PIN_2
#define BSP_MOTOR_DIR_CLK       RCU_GPIOC

/*=======================================================================*/
/* 16. 三相电机接口 H5 (TIMER0 互补 PWM + BKIN, FOC 预留, 驱动未写)        */
/*    上管 PA8/PA9/PA10(CH0/1/2)  下管 PB13/PB14/PB15(CH0N/1N/2N)         */
/*    BKIN = PB12                                                        */
/*=======================================================================*/

#define BSP_3PH_U_GPIO          GPIOA
#define BSP_3PH_U_PIN           GPIO_PIN_8
#define BSP_3PH_V_PIN           GPIO_PIN_9
#define BSP_3PH_W_PIN           GPIO_PIN_10
#define BSP_3PH_N_GPIO          GPIOB
#define BSP_3PH_UN_PIN          GPIO_PIN_13
#define BSP_3PH_VN_PIN          GPIO_PIN_14
#define BSP_3PH_WN_PIN          GPIO_PIN_15
#define BSP_3PH_BKIN_GPIO       GPIOB
#define BSP_3PH_BKIN_PIN        GPIO_PIN_12

/*=======================================================================*/
/* 17. WiFi 模块座 U13 (USART2, PC10=TX / PC11=RX, 需 AF 重映射)          */
/*=======================================================================*/

#define BSP_WIFI_USART          USART2
#define BSP_WIFI_CLK            RCU_USART2
#define BSP_WIFI_GPIO_CLK       RCU_GPIOC
#define BSP_WIFI_TX_GPIO        GPIOC
#define BSP_WIFI_TX_PIN         GPIO_PIN_10
#define BSP_WIFI_RX_GPIO        GPIOC
#define BSP_WIFI_RX_PIN         GPIO_PIN_11
#define BSP_WIFI_BAUD           115200

/* 串口 DMA 接收配置 (bsp_uart2.c 使用)
 * 与 bsp_uart_dma.c(USART1) 完全隔离: 两套独立通道与环形缓冲, 互不影响。
 *
 * ★接收模式(2026-12-10 实测定版):
 *   1 = DMA + IDLE  —— 实测 USART2 的 DMA 请求在 CH0~CH7 全部无响应
 *       (RBNE 正常置位、DENR 已使能, 但 DMA 计数不减), F303 上不可用
 *   0 = RXNE 中断逐字节接收(默认, 不占 DMA 通道, 115200 下 CPU 开销约 1~2%)
 *   迁到 F470 后若 DMA 可用, 把此宏改回 1 并把 CHANNEL 填实测值 */
#define BSP_WIFI_RX_USE_DMA         0

#define BSP_WIFI_DMA_PERIPH         DMA0
#define BSP_WIFI_DMA_CHANNEL        DMA_CH6     /* 仅 RX_USE_DMA=1 时有效 */
#define BSP_WIFI_DMA_CLK_RCU        RCU_DMA0
#define BSP_WIFI_IRQn               USART2_IRQn
#define BSP_WIFI_IRQ_PREEMPT        2       /* 与 USART1 接收中断同优先级 */
#define BSP_WIFI_IRQ_SUB            0
#define BSP_WIFI_DMA_BUF_SIZE       128     /* DMA 单次接收缓冲(字节) */
#define BSP_WIFI_RING_SIZE          256     /* 环形缓冲区(静态分配) */

/*=======================================================================*/
/* 18. ADC 扩展采样 (电机用, 备用)                                        */
/*    PA0=CH0(A相电流) PA1=CH1(B相电流) PA4=CH4(母线电压)                 */
/*=======================================================================*/

#define BSP_ADC_IA_GPIO         GPIOA
#define BSP_ADC_IA_PIN          GPIO_PIN_0
#define BSP_ADC_IA_CHANNEL      ADC_CHANNEL_0
#define BSP_ADC_IB_GPIO         GPIOA
#define BSP_ADC_IB_PIN          GPIO_PIN_1
#define BSP_ADC_IB_CHANNEL      ADC_CHANNEL_1
#define BSP_ADC_VBUS_GPIO       GPIOA
#define BSP_ADC_VBUS_PIN        GPIO_PIN_4
#define BSP_ADC_VBUS_CHANNEL    ADC_CHANNEL_4
#define BSP_ADC_EXT_CLK         RCU_GPIOA

/*=======================================================================*/
/* 19. 串口 DMA 接收 (USART1 = RS485 采集口, DMA + IDLE 空闲中断)         */
/*   ★DMA 通道是硬件固定映射: USART1_RX -> DMA0 CH6                       */
/*     (若改用 USART0 则 CH5, USART2 则 CH3, 以 GD32F30x 手册请求映射表为准) */
/*   ★与 bsp_rs485.c 互斥: 本驱动接管 USART1 的接收, 启用后请勿再调用      */
/*     RS485_Init()/RS485_RecvBuf(); 若需保留 RS485 轮询接收, 把             */
/*     BSP_UART_DMA_USART 改为 USART2(PC10/PC11 WiFi口)                    */
/*=======================================================================*/

#define BSP_UART_DMA_USART          USART1
#define BSP_UART_DMA_CLK            RCU_USART1
#define BSP_UART_DMA_GPIO_CLK       RCU_GPIOA
#define BSP_UART_DMA_TX_GPIO        GPIOA
#define BSP_UART_DMA_TX_PIN         GPIO_PIN_2
#define BSP_UART_DMA_RX_GPIO        GPIOA
#define BSP_UART_DMA_RX_PIN         GPIO_PIN_3
#define BSP_UART_DMA_BAUD           9600    /* 与 BSP_RS485_BAUD 必须一致(编译期检查) */

#define BSP_UART_DMA_PERIPH         DMA0
/* 实测修正: GD32F303 的 USART1_RX DMA 请求在 DMA0 CH5(与 STM32F103 映射表不同)。
 * 2026-11-27 自检实测: CH5 计数随收字节数递减, CH6 无响应, 以实测为准 */
#define BSP_UART_DMA_CHANNEL        DMA_CH5
#define BSP_UART_DMA_CLK_RCU        RCU_DMA0
#define BSP_UART_DMA_IRQn           USART1_IRQn
#define BSP_UART_DMA_IRQ_PREEMPT    2       /* 抢占优先级: 高于普通任务, 低于关键时序 */
#define BSP_UART_DMA_IRQ_SUB        0

#define BSP_UART_DMA_BUF_SIZE       128     /* DMA 单次接收缓冲(字节) */
#define BSP_UART_DMA_RING_SIZE      512     /* 环形缓冲区(2 的幂次更佳, 静态分配) */

#endif /* __BOARD_CONFIG_H */
