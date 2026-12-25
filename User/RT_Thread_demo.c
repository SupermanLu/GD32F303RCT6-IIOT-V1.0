#define BSP_LOG_TAG             "user.demo"
#include "RT_Thread_demo.h"

/*************************************************************************/
/* RT_Thread_demo.c —— 应用入口 + RT-Thread 线程演示                        */
/*                                                                       */
/*   System_Init()     : 调度器启动前的基础初始化(延时基准、LED)          */
/*   RT_Thread_demo()  : 创建演示线程(Task1~4) 与 APP 层业务任务           */
/*                                                                       */
/*   注意: 本文件属于 main 层, 只做"创建任务", 业务逻辑在 APP/ 目录        */
/*************************************************************************/

#include <rtthread.h>
#include "delay.h"
#include "bsp_common.h"
#include "bsp_led.h"
#include "app_key.h"
#include "app_sensor.h"
#include "app_modbus.h"
#include "app_ctrl.h"
#include "app_can.h"
#include "app_wifi.h"
#include "app_data.h"
#include "app_config.h"
#include "app_rule.h"
#include "app_health.h"
#include "app_time.h"
#include "app_ota.h"
#include "app_hmi.h"
#include "oled.h"
#include "bsp_tm1650.h"
#include "board_config.h"       /* 仅取 BSP_UART_DMA_BAUD 宏: User 层传参给 APP, APP 自身禁 include 本文件 */

static rt_sem_t led_sem = RT_NULL;              /* 信号量句柄 */
static rt_timer_t led_timer = RT_NULL;          /* 定时器句柄 */

/* 定时器回调: 到点释放信号量, 通知 Task2 */
static void led_timer_cb(void *parameter)
{
    (void)parameter;
    rt_sem_release(led_sem);
}

#define TASK1_PRIO              1               /* 演示任务优先级 */
#define TASK1_STK_SIZE          512
static rt_thread_t Task1_Handler = RT_NULL;
void Task1(void *pvParameters);

#define TASK2_PRIO              2
#define TASK2_STK_SIZE          128
static rt_thread_t Task2_Handler = RT_NULL;
void Task2(void *pvParameters);

#define TASK3_PRIO              3
#define TASK3_STK_SIZE          128
static rt_thread_t Task3_Handler = RT_NULL;
void Task3(void *pvParameters);

#define TASK4_PRIO              4               /* 显示任务: 最低的实时任务 */
#define TASK4_STK_SIZE          1024            /* 含打印与字符串, 栈给足 */
static rt_thread_t Task4_Handler = RT_NULL;
void Task4(void *pvParameters);

/* 调度器启动前的基础初始化 */
void System_Init(void)
{
    delay_init(120);                            /* 延时函数初始化(仅初始化, RTOS 下不用其延时) */

    if (LED_Init() != RET_OK)                   /* BSP 层 LED 初始化 */
    {
        LOG_E("led init failed");
    }
}

/* 创建演示线程与 APP 业务任务 */
void RT_Thread_demo(void)
{
    /* 数据中心必须先初始化: 后续所有任务的采集/控制都写入 g_sys_data */
    if (App_DataInit() != RET_OK)
    {
        LOG_E("data hub init failed");
    }

    /* 配置持久化: 从 AT24C02 加载(空白/损坏自动写默认值), 供各模块取用 */
    if (App_ConfigInit() != RET_OK)
    {
        LOG_W("config load failed, defaults in ram");
    }

    /* 时间服务: RTC(LXTAL+VBAT), 失败则降级为无时间戳, 不影响业务 */
    (void)App_TimeInit();

    /* 先创建资源、再启动使用者 */
    led_sem = rt_sem_create("led_sem", 0, RT_IPC_FLAG_FIFO);
    if (led_sem == RT_NULL)
    {
        LOG_E("create led_sem failed");
        return;
    }

    led_timer = rt_timer_create("led_tmr", led_timer_cb, RT_NULL,
                                rt_tick_from_millisecond(500),
                                RT_TIMER_FLAG_PERIODIC | RT_TIMER_FLAG_SOFT_TIMER);
    if (led_timer != RT_NULL)
    {
        rt_timer_start(led_timer);
    }

    Task1_Handler = rt_thread_create("Task1_Handler", Task1, RT_NULL,
                                     TASK1_STK_SIZE, TASK1_PRIO, 200);
    if (Task1_Handler != RT_NULL) rt_thread_startup(Task1_Handler);

    Task2_Handler = rt_thread_create("Task2_Handler", Task2, RT_NULL,
                                     TASK2_STK_SIZE, TASK2_PRIO, 20);
    if (Task2_Handler != RT_NULL) rt_thread_startup(Task2_Handler);

    Task3_Handler = rt_thread_create("Task3_Handler", Task3, RT_NULL,
                                     TASK3_STK_SIZE, TASK3_PRIO, 20);
    if (Task3_Handler != RT_NULL) rt_thread_startup(Task3_Handler);

    Task4_Handler = rt_thread_create("Task4_Handler", Task4, RT_NULL,
                                     TASK4_STK_SIZE, TASK4_PRIO, 200);
    if (Task4_Handler != RT_NULL) rt_thread_startup(Task4_Handler);

    /* APP 层业务任务 */
    (void)App_KeyInit();
    (void)App_SensorInit();

    /* OTA 接收器: 必须先于 Modbus 任务初始化(自定义功能码 0x41~0x44 依赖) */
    App_OtaInit();

    /* Modbus RTU 从机任务(判帧+CRC+0x03/0x06): 波特率来自持久化配置 */
    {
        app_cfg_t cfg;

        App_ConfigSnapshot(&cfg);
        (void)App_ModbusInit(cfg.modbus_baud);
    }

    /* 控制执行任务: 轮询 g_sys_data.ctrl 驱动继电器/蜂鸣器 */
    (void)App_CtrlInit();

    /* 边缘联动规则: 光照阈值->继电器 / 按键->蜂鸣(参数来自持久化配置) */
    (void)App_RuleInit();

    /* HMI 语义层: 告警评估 + LED 角色(RUN/NET/ALM) + 页面/按键调度 */
    App_HmiInit();

    /* CAN 业务任务: 启动回环自检 + 1s 心跳(ID=0x100) + 接收打印 */
    (void)App_CanInit(BSP_CAN_BAUD);

    /* WiFi 协处理器任务(USART2 PC10/PC11): 帧协议上报/心跳/云端控制下发 */
    (void)App_WifiInit(BSP_WIFI_BAUD);

    /* 健康监控: 所有任务就绪后启动看门狗(任务心跳齐全才喂狗) */
    (void)App_HealthInit();
}

global_flag task;                               /* 教学演示用共享变量, 生产代码应加锁或删除 */

/* Task1: 空跑演示(原流水灯逻辑已交给 APP 层) */
void Task1(void *parameter)
{
    (void)parameter;

    while (1)
    {
        rt_thread_mdelay(500);
    }
}

/* Task2: 信号量演示, 每 500ms 由软定时器唤醒一次 */
void Task2(void *parameter)
{
    (void)parameter;

    while (1)
    {
        rt_sem_take(led_sem, RT_WAITING_FOREVER);   /* 阻塞等待, 不耗 CPU */
        task.flag1 = 2;
        rt_thread_mdelay(500);
    }
}

/* Task3: 线程调度演示 */
void Task3(void *parameter)
{
    (void)parameter;

    while (1)
    {
        task.flag1 = 3;
        rt_thread_mdelay(1400);
    }
}

/* 主页面: 过程值 + 输出状态 + 网络/告警 + 运行时长/固件版本
 *   T:26.4C L:3096
 *   R:1 B:0 M:AUTO
 *   W:1 M:1 ALM:0
 *   UP:00123 V:05
 */
static void task4_draw_main_page(const app_sys_data_t *snap, uint32_t now_sec)
{
    int16_t temp = snap->status.temperature;
    int16_t temp_abs = (temp < 0) ? (int16_t)(-temp) : temp;
    uint32_t ver = App_OtaGetVersion();

    /* 第1行: 温度(0.1℃, 负号占 1 位) + 光照 */
    OLED_ShowString(0, 0, (u8 *)"T:", 16, 1);
    if (temp < 0)
    {
        OLED_ShowString(16, 0, (u8 *)"-", 16, 1);
    }
    else
    {
        OLED_ShowString(16, 0, (u8 *)" ", 16, 1);               /* 擦除可能残留的负号 */
    }
    OLED_ShowNum(24, 0, (u32)(temp_abs / 10), 2, 16, 1);
    OLED_ShowString(40, 0, (u8 *)".", 16, 1);
    OLED_ShowNum(48, 0, (u32)(temp_abs % 10), 1, 16, 1);
    OLED_ShowString(56, 0, (u8 *)"C", 16, 1);
    OLED_ShowString(72, 0, (u8 *)"L:", 16, 1);
    OLED_ShowNum(88, 0, snap->status.light, 4, 16, 1);

    /* 第2行: 输出状态 + 运行模式(工业手/自动) */
    OLED_ShowString(0, 16, (u8 *)"R:", 16, 1);
    OLED_ShowNum(16, 16, snap->ctrl.relay_state, 1, 16, 1);
    OLED_ShowString(32, 16, (u8 *)"B:", 16, 1);
    OLED_ShowNum(48, 16, snap->ctrl.beep_state, 1, 16, 1);
    OLED_ShowString(64, 16, (u8 *)"M:", 16, 1);
    if (snap->ctrl.mode == APP_MODE_MANUAL)
    {
        OLED_ShowString(80, 16, (u8 *)"MAN", 16, 1);
    }
    else
    {
        OLED_ShowString(80, 16, (u8 *)"AUTO", 16, 1);
    }

    /* 第3行: WiFi/MQTT 在线位图 + 告警码(0=正常) */
    OLED_ShowString(0, 32, (u8 *)"W:", 16, 1);
    OLED_ShowNum(16, 32, snap->info.net_connected & 0x01U, 1, 16, 1);
    OLED_ShowString(32, 32, (u8 *)"M:", 16, 1);
    OLED_ShowNum(48, 32, (snap->info.net_connected >> 1) & 0x01U, 1, 16, 1);
    OLED_ShowString(64, 32, (u8 *)"ALM:", 16, 1);
    OLED_ShowNum(96, 32, snap->info.alarm_code, 1, 16, 1);

    /* 第4行: 运行秒数 + OTA 已安装版本 */
    OLED_ShowString(0, 48, (u8 *)"UP:", 16, 1);
    OLED_ShowNum(24, 48, now_sec % 100000U, 5, 16, 1);
    OLED_ShowString(72, 48, (u8 *)"V:", 16, 1);
    OLED_ShowNum(88, 48, ver % 100U, 2, 16, 1);
}

/* 调试页: 现场投运关心的地址/波特率/启动次数/复位原因/固件版本 */
static void task4_draw_debug_page(void)
{
    app_cfg_t cfg;
    uint32_t  ver = App_OtaGetVersion();

    App_ConfigSnapshot(&cfg);

    OLED_ShowString(0, 0, (u8 *)"ADDR:", 16, 1);
    OLED_ShowNum(40, 0, cfg.modbus_addr, 3, 16, 1);

    OLED_ShowString(0, 16, (u8 *)"BAUD:", 16, 1);
    OLED_ShowNum(40, 16, cfg.modbus_baud, 6, 16, 1);            /* 115200 需 6 位 */

    OLED_ShowString(0, 32, (u8 *)"BOOT:", 16, 1);
    OLED_ShowNum(40, 32, Health_GetBootCount() % 1000U, 3, 16, 1);
    OLED_ShowString(64, 32, (u8 *)"RST:", 16, 1);
    OLED_ShowNum(96, 32, Health_GetLastReset(), 1, 16, 1);

    OLED_ShowString(0, 48, (u8 *)"FW:V", 16, 1);
    OLED_ShowNum(32, 48, ver % 1000U, 3, 16, 1);
    OLED_ShowString(64, 48, (u8 *)"OTA:", 16, 1);
    OLED_ShowNum(96, 48, App_OtaGetState(), 1, 16, 1);
}

/* 诊断页绘制: ESP 0x22 自诊断帧(10s 一帧) + 帧年龄 */
static void task4_draw_diag_page(const app_sys_data_t *snap, uint32_t now_sec)
{
    uint32_t age_sec;

    if (snap->diag.diag_tick == 0)
    {
        age_sec = 0;                            /* 尚未收到诊断帧: 全 0 提示 */
    }
    else
    {
        age_sec = now_sec - (uint32_t)(snap->diag.diag_tick / 1000U);
    }

    /* 第1行: ESP 复位原因(R: 0=正常/软重启 1=看门狗 2=异常 3=其他) + 启动次数 B */
    OLED_ShowString(0, 0, (u8 *)"R:", 16, 1);
    OLED_ShowNum(16, 0, snap->diag.reset_reason, 1, 16, 1);
    OLED_ShowString(40, 0, (u8 *)"B:", 16, 1);
    OLED_ShowNum(56, 0, snap->diag.boot_count, 3, 16, 1);

    /* 第2行: 当前离线缓存包数 O + ESP 侧串口 CRC 错误数 C */
    OLED_ShowString(0, 16, (u8 *)"O:", 16, 1);
    OLED_ShowNum(16, 16, snap->diag.offline_cached, 3, 16, 1);
    OLED_ShowString(48, 16, (u8 *)"C:", 16, 1);
    OLED_ShowNum(64, 16, snap->diag.crc_err, 5, 16, 1);

    /* 第3行: MQTT 成功重连次数 */
    OLED_ShowString(0, 32, (u8 *)"REC:", 16, 1);
    OLED_ShowNum(32, 32, snap->diag.mqtt_reconn, 5, 16, 1);

    /* 第4行: WiFi/MQTT 状态 + 诊断帧年龄(秒, 4 位回绕, 与 UP 显示策略一致) */
    OLED_ShowString(0, 48, (u8 *)"W:", 16, 1);
    OLED_ShowNum(16, 48, snap->info.net_connected & 0x01U, 1, 16, 1);
    OLED_ShowString(32, 48, (u8 *)"M:", 16, 1);
    OLED_ShowNum(48, 48, (snap->info.net_connected >> 1) & 0x01U, 1, 16, 1);
    OLED_ShowString(64, 48, (u8 *)"AGE:", 16, 1);
    OLED_ShowNum(96, 48, age_sec % 10000U, 4, 16, 1);
}

/* Task4: OLED 三页显示(调度器启动后才能调用, 128x64/8x16 字体, 4 行)
 *   页面调度由 app_hmi 决定: 按键翻页后保持 60s, 否则 5s 自动轮播
 *   [主页面]  T:26.4C L:3096 / R:1 B:0 M:AUTO / W:1 M:1 ALM:0 / UP:00123 V:05
 *   [调试页]  ADDR/BAUD/BOOT+RST/FW+OTA 状态
 *   [诊断页]  ESP 0x22: 复位原因/启动次数/离线缓存/CRC/重连/帧年龄
 *   数码管: 正常显示温度(1 位小数), 告警时显示 E0x
 *   数据统一取自 g_sys_data 快照, 不直接访问传感器驱动 */
void Task4(void *parameter)
{
    app_sys_data_t snap;
    uint32_t last_sec;
    uint32_t now_sec;
    uint32_t last_frames = 0xFFFFFFFF;
    uint32_t last_bytes  = 0xFFFFFFFF;
    int16_t  last_temp   = 0x7FFF;
    uint16_t last_light  = 0xFFFF;
    uint8_t  last_key    = 0xFF;
    uint8_t  last_touch  = 0xFF;
    uint8_t  last_net    = 0xFF;
    uint8_t  last_alarm  = 0xFF;
    uint8_t  last_relay  = 0xFF;
    uint8_t  last_mode   = 0xFF;
    uint8_t  last_page   = 0xFF;
    uint8_t  page;
    uint32_t frames;
    uint32_t bytes;
    uint32_t overflow;

    (void)parameter;

    OLED_I2C_Scan();                            /* 诊断: 预期只应答 0x78 */
    OLED_Init();
    OLED_ShowString(0, 0, (u8 *)"GD32F303", 16, 1);
    OLED_Refresh();                             /* 软件I2C全屏刷新约200ms */

    if (TM1650_Init() == RET_OK)
    {
        TM1650_SetDisplay(1, 5);                /* 开屏, 亮度 5/8 */
    }
    else
    {
        LOG_E("tm1650 init failed");
    }

    last_sec = 0xFFFFFFFF;

    while (1)
    {
        Health_Heartbeat(HEALTH_BIT_DISPLAY);
        now_sec = rt_tick_get() / 1000;
        App_ModbusGetStats(&frames, &bytes, &overflow);
        (void)App_DataGetSnapshot(&snap);
        page = App_HmiGetPage();

        if ((now_sec != last_sec) || (frames != last_frames) || (bytes != last_bytes) ||
            (snap.status.temperature != last_temp) || (snap.status.light != last_light) ||
            (snap.status.key_state != last_key) || (snap.status.touch_state != last_touch) ||
            (snap.info.net_connected != last_net) || (snap.info.alarm_code != last_alarm) ||
            (snap.ctrl.relay_state != last_relay) || (snap.ctrl.mode != last_mode) ||
            (page != last_page))
        {
            last_sec    = now_sec;
            last_frames = frames;
            last_bytes  = bytes;
            last_temp   = snap.status.temperature;
            last_light  = snap.status.light;
            last_key    = snap.status.key_state;
            last_touch  = snap.status.touch_state;
            last_net    = snap.info.net_connected;
            last_alarm  = snap.info.alarm_code;
            last_relay  = snap.ctrl.relay_state;
            last_mode   = snap.ctrl.mode;

            if (page != last_page)
            {
                last_page = page;
                OLED_Clear();
            }

            if (page == APP_HMI_PAGE_MAIN)
            {
                task4_draw_main_page(&snap, now_sec);
            }
            else if (page == APP_HMI_PAGE_DEBUG)
            {
                task4_draw_debug_page();
            }
            else
            {
                task4_draw_diag_page(&snap, now_sec);
            }

            /* 数码管: 告警优先(E0x), 否则显示温度 1 位小数 */
            if (snap.info.alarm_code != APP_ALARM_NONE)
            {
                char code[4];

                code[0] = 'E';
                code[1] = '0';
                code[2] = (char)('0' + (snap.info.alarm_code % 10U));
                code[3] = '\0';
                (void)TM1650_ShowCode(code);
            }
            else if (TM1650_ShowTemp(snap.status.temperature) != RET_OK)
            {
                (void)TM1650_ShowCode("E01");   /* 温度超出数码管范围: 显示故障码 */
            }

            OLED_Refresh();
        }

        rt_thread_mdelay(50);
    }
}
