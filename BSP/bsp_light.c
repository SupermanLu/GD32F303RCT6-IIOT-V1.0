#define BSP_LOG_TAG "bsp.light"
#include "bsp_light.h"
#include "board_config.h"

/*************************************************************************/
/* bsp_light.c —— 光敏电阻采集实现 (ADC0 通道8 / PB0)                     */
/*                                                                       */
/* 采样方式: 软件触发 + 轮询 EOC, 轮询次数超过 BSP_LIGHT_ADC_TIMEOUT_CNT   */
/*           即返回 RET_ERR_TIMEOUT(禁止死等硬件标志位)。                 */
/* 采样周期: 55.5 个 ADC 时钟, 精度/速度折中。                            */
/* BSP_MOCK_ENABLE=1 时不碰硬件, 返回 1000~3000 循环变化的仿真值,          */
/* 便于无硬件时调试业务逻辑。                                             */
/*************************************************************************/

#define BSP_LIGHT_ADC_TIMEOUT_CNT   100000u     /* 轮询上限, 一次转换约 3us, 该值远大于实际需要 */
#define BSP_LIGHT_SAMPLE_TIME       ADC_SAMPLETIME_55POINT5

#if BSP_MOCK_ENABLE
/* Mock 仿真值: 每次读取增加 100, 在 1000~3000 之间循环 */
static uint16_t light_mock_value = 1000;
#endif

/* ADC 初始化: GPIO 模拟输入 + ADC0 单通道软件触发 */
ret_code_t Light_Init(void)
{
#if BSP_MOCK_ENABLE
    LOG_W("MOCK 模式: 不配置 ADC 硬件, 采样返回仿真值");
    return RET_OK;
#else
    /* 1. 时钟: GPIO + ADC0 + ADC 时钟分频(APB2/12) */
    rcu_periph_clock_enable(BSP_LIGHT_CLK);
    rcu_periph_clock_enable(RCU_ADC0);
    rcu_adc_clock_config(RCU_CKADC_CKAPB2_DIV12);

    /* 2. GPIO: 模拟输入(断开数字输入通路) */
    gpio_init(BSP_LIGHT_GPIO, GPIO_MODE_AIN, GPIO_OSPEED_50MHZ, BSP_LIGHT_PIN);

    /* 3. ADC0 基本配置: 独立模式、单通道不扫描、右对齐、规则组 1 个通道 */
    adc_mode_config(ADC_MODE_FREE);
    adc_special_function_config(BSP_LIGHT_ADC, ADC_SCAN_MODE, DISABLE);
    adc_data_alignment_config(BSP_LIGHT_ADC, ADC_DATAALIGN_RIGHT);
    adc_channel_length_config(BSP_LIGHT_ADC, ADC_REGULAR_CHANNEL, 1);

    /* 4. 规则组序列槽位 0 + 光敏通道 + 软件触发源
     * 注意: GD32 库 rank 从 0 起(0~15), 且 length=1 时只转换第 0 槽位;
     *       若误传 rank=1, 通道 8 会落到第 2 槽位, 实际转换的是复位默认的
     *       通道 0(PA0 电机A相电流采样, 本版本未焊接=悬空), 读数恒为死值。 */
    adc_regular_channel_config(BSP_LIGHT_ADC, 0, BSP_LIGHT_CHANNEL,
                               BSP_LIGHT_SAMPLE_TIME);
    adc_external_trigger_source_config(BSP_LIGHT_ADC, ADC_REGULAR_CHANNEL,
                                       ADC0_1_2_EXTTRIG_REGULAR_NONE);
    adc_external_trigger_config(BSP_LIGHT_ADC, ADC_REGULAR_CHANNEL, ENABLE);

    /* 5. 使能后再校准(校准必须在 adc_enable 之后执行) */
    adc_enable(BSP_LIGHT_ADC);
    adc_calibration_enable(BSP_LIGHT_ADC);

    LOG_I("Light init ok (ADC0 channel8, PB0/AIN)");
    return RET_OK;
#endif
}

/* 单次采样: 软件触发 -> 带超时轮询 EOC -> 读取 12 位结果 */
ret_code_t Light_Read(uint16_t *value)
{
#if !BSP_MOCK_ENABLE
    uint32_t timeout_cnt;
#endif

    if (value == NULL) {
        LOG_E("Light_Read: value 为空指针");
        return RET_ERR_PARAM;
    }

#if BSP_MOCK_ENABLE
    light_mock_value += 100;
    if (light_mock_value > 3000) {
        light_mock_value = 1000;
    }
    *value = light_mock_value;
    return RET_OK;
#else
    timeout_cnt = BSP_LIGHT_ADC_TIMEOUT_CNT;

    adc_software_trigger_enable(BSP_LIGHT_ADC, ADC_REGULAR_CHANNEL);

    while (RESET == adc_flag_get(BSP_LIGHT_ADC, ADC_FLAG_EOC)) {
        if (timeout_cnt == 0) {
            LOG_E("ADC 转换超时(轮询 %u 次仍无 EOC)", (unsigned int)BSP_LIGHT_ADC_TIMEOUT_CNT);
            return RET_ERR_TIMEOUT;
        }
        timeout_cnt--;
    }

    adc_flag_clear(BSP_LIGHT_ADC, ADC_FLAG_EOC);
    *value = adc_regular_data_read(BSP_LIGHT_ADC);
    return RET_OK;
#endif
}

/* 多次采样取平均: 消除电源纹波与瞬时干扰 */
ret_code_t Light_ReadAvg(uint16_t *value, uint8_t times)
{
    uint32_t sum = 0;
    uint8_t i;
    uint16_t sample;
    ret_code_t ret;

    if ((value == NULL) || (times == 0)) {
        LOG_E("Light_ReadAvg: 参数非法(value=%p, times=%d)", (void *)value, (int)times);
        return RET_ERR_PARAM;
    }

    for (i = 0; i < times; i++) {
        ret = Light_Read(&sample);
        if (ret != RET_OK) {
            LOG_E("Light_ReadAvg: 第 %d 次采样失败, ret=%d", (int)i, (int)ret);
            return ret;
        }
        sum += sample;
    }

    *value = (uint16_t)(sum / times);
    return RET_OK;
}
