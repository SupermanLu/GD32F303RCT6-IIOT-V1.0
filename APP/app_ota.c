#define BSP_LOG_TAG             "app.ota"
#include "app_ota.h"

/*************************************************************************/
/* app_ota.c —— OTA 接收器: 擦 Slot B / 写数据 / 校验 / 写元数据 / 复位     */
/*                                                                       */
/*  线程模型:                                                             */
/*    Modbus 任务: 调 App_OtaBegin/Write/Finish, 只做"标记/写 Flash";      */
/*    OTA 线程  : 处理耗时的 Slot B 擦除, 以及校验通过后的延时软复位。      */
/*    两者以 ota_state 串行: ERASING 期间 DATA 拒收, READY 才允许写入,     */
/*    因此不会出现"一边擦一边写"的竞争。                                   */
/*                                                                       */
/*  失败策略: 擦除/写失败 -> FAILED, 允许上位机重新 BEGIN 重来;            */
/*            整镜像 CRC 不符 -> FAILED, 旧 app 不受影响(Slot A 未动)。    */
/*************************************************************************/

#include <rtthread.h>
#include <string.h>
#include "ota_layout.h"
#include "ota_flash.h"
#include "bsp_wdt.h"

#define APP_OTA_TASK_PRIO           6       /* 低于 wifi(5), 擦除不抢通信任务 */
#define APP_OTA_TASK_STACK          768
#define APP_OTA_POLL_MS             20
#define APP_OTA_REBOOT_DELAY_MS     300     /* 先让响应帧发完再复位 */

static rt_thread_t ota_thread = RT_NULL;

static volatile uint8_t  ota_state = APP_OTA_STATE_IDLE;
static volatile uint8_t  ota_erase_req = 0;
static volatile uint8_t  ota_reboot_req = 0;

static uint32_t ota_total = 0;              /* 本次镜像总字节数 */
static uint32_t ota_expect_crc = 0;         /* 上位机声明的 CRC32 */
static uint32_t ota_new_version = 0;        /* 本次待安装镜像版本(未落盘前不算数) */
static uint32_t ota_version = 0;            /* 当前已安装固件版本(来自元数据) */
static uint32_t ota_received = 0;           /* 已写入 Slot B 字节数 */

/*-----------------------------------------------------------------------*/
/* OTA 工作线程: 擦除 Slot B / 延时复位                                    */
/*-----------------------------------------------------------------------*/
static void app_ota_thread_entry(void *parameter)
{
    (void)parameter;

    for (;;)
    {
        if (ota_erase_req != 0U)
        {
            ota_erase_req = 0U;
            LOG_I("erase slot B (%u bytes) ...", (unsigned)ota_total);

            if (OTA_FlashErase(OTA_SLOT_B_ADDR, ota_total) != 0)
            {
                ota_state = APP_OTA_STATE_READY;
                LOG_I("slot B ready");
            }
            else
            {
                ota_state = APP_OTA_STATE_FAILED;
                LOG_E("erase slot B failed");
            }
        }

        if (ota_reboot_req != 0U)
        {
            rt_thread_mdelay(APP_OTA_REBOOT_DELAY_MS);
            LOG_I("reboot to install ...");
            BSP_ResetMcu();
        }

        rt_thread_mdelay(APP_OTA_POLL_MS);
    }
}

void App_OtaInit(void)
{
    ota_meta_t meta;

    if (OTA_MetaRead(&meta) != 0)
    {
        ota_version = meta.image_version;
        LOG_I("meta: state=%u size=%u ver=%u seq=%u",
              (unsigned)meta.state, (unsigned)meta.image_size,
              (unsigned)meta.image_version, (unsigned)meta.seq);
    }
    else
    {
        LOG_I("meta: none");
    }

    ota_thread = rt_thread_create("app_ota", app_ota_thread_entry, RT_NULL,
                                  APP_OTA_TASK_STACK, APP_OTA_TASK_PRIO, 20);
    if (ota_thread != RT_NULL)
    {
        rt_thread_startup(ota_thread);
    }
    else
    {
        LOG_E("create ota thread failed");
    }
}

/*-----------------------------------------------------------------------*/
/* BEGIN: 只做参数校验并挂起擦除请求, 立刻返回(响应不会被 1s 擦除拖慢)     */
/*-----------------------------------------------------------------------*/
uint8_t App_OtaBegin(uint32_t size, uint32_t crc32, uint32_t version)
{
    /* ERASING/DONE 不允许重入; READY(上次传输中断)允许重新 BEGIN 覆盖 */
    if ((ota_state == APP_OTA_STATE_ERASING) || (ota_state == APP_OTA_STATE_DONE))
    {
        return APP_OTA_ERR_BUSY;
    }
    if ((size == 0U) || (size > OTA_SLOT_SIZE))
    {
        return APP_OTA_ERR_PARAM;
    }

    ota_total       = size;
    ota_expect_crc  = crc32;
    ota_new_version = version;
    ota_received    = 0U;
    ota_state       = APP_OTA_STATE_ERASING;
    ota_erase_req   = 1U;

    LOG_I("begin: size=%u crc=%08X ver=%u",
          (unsigned)size, (unsigned)crc32, (unsigned)version);
    return APP_OTA_OK;
}

/*-----------------------------------------------------------------------*/
/* DATA: 顺序偏移校验 + 直接写 Slot B (128B 约 1.6ms, 不阻塞通信)          */
/*-----------------------------------------------------------------------*/
uint8_t App_OtaWrite(uint32_t offset, const uint8_t *data, uint16_t len)
{
    if (ota_state != APP_OTA_STATE_READY)
    {
        return APP_OTA_ERR_BUSY;
    }
    if ((data == NULL) || (len == 0U) || (len > APP_OTA_CHUNK_MAX))
    {
        return APP_OTA_ERR_PARAM;
    }
    if ((offset != ota_received) || ((offset + len) > ota_total))
    {
        return APP_OTA_ERR_OFFSET;
    }

    if (OTA_FlashWrite(OTA_SLOT_B_ADDR + offset, data, len) == 0)
    {
        LOG_E("write flash fail @%u", (unsigned)offset);
        ota_state = APP_OTA_STATE_FAILED;
        return APP_OTA_ERR_FLASH;
    }

    ota_received += len;
    return APP_OTA_OK;
}

/*-----------------------------------------------------------------------*/
/* END: 整镜像 CRC 复核 -> 元数据置 PENDING -> 300ms 后软复位              */
/*-----------------------------------------------------------------------*/
uint8_t App_OtaFinish(void)
{
    ota_meta_t meta;
    uint32_t crc_now;

    if (ota_state != APP_OTA_STATE_READY)
    {
        return APP_OTA_ERR_BUSY;
    }
    if (ota_received != ota_total)
    {
        LOG_W("finish: size mismatch recv=%u total=%u",
              (unsigned)ota_received, (unsigned)ota_total);
        ota_state = APP_OTA_STATE_FAILED;   /* 不允许卡在 READY, 可重新 BEGIN */
        return APP_OTA_ERR_PARAM;
    }

    crc_now = OTA_Crc32Flash(OTA_SLOT_B_ADDR, ota_total);
    if (crc_now != ota_expect_crc)
    {
        LOG_E("finish: crc mismatch calc=%08X expect=%08X",
              (unsigned)crc_now, (unsigned)ota_expect_crc);
        ota_state = APP_OTA_STATE_FAILED;
        return APP_OTA_ERR_CRC;
    }

    memset(&meta, 0, sizeof(meta));
    (void)OTA_MetaRead(&meta);              /* 保留 seq, 其余字段本次覆盖 */
    meta.state         = OTA_STATE_PENDING;
    meta.image_size    = ota_total;
    meta.image_crc32   = ota_expect_crc;
    meta.image_version = ota_new_version;
    meta.image_addr    = OTA_SLOT_B_ADDR;
    meta.try_count     = 0U;

    if (OTA_MetaWrite(&meta) == 0)
    {
        LOG_E("finish: meta write fail");
        ota_state = APP_OTA_STATE_FAILED;
        return APP_OTA_ERR_META;
    }

    ota_version = ota_new_version;          /* 安装成功后状态查询才显示新版本 */
    ota_state = APP_OTA_STATE_DONE;
    ota_reboot_req = 1U;
    LOG_I("finish OK, installing after reboot");
    return APP_OTA_OK;
}

void App_OtaStatus(uint8_t *state, uint32_t *received, uint32_t *total,
                   uint32_t *version, uint32_t *crc32)
{
    if (state != NULL)
    {
        *state = ota_state;
    }
    if (received != NULL)
    {
        *received = ota_received;
    }
    if (total != NULL)
    {
        *total = ota_total;
    }
    if (version != NULL)
    {
        *version = ota_version;
    }
    if (crc32 != NULL)
    {
        *crc32 = ota_expect_crc;
    }
}

uint32_t App_OtaGetVersion(void)
{
    return ota_version;
}

uint8_t App_OtaGetState(void)
{
    return ota_state;
}
