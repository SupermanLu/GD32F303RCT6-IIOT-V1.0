# GD32F303RCT6 工业物联网网关（IIoT Gateway）

基于 **GD32F303RCT6 + RT-Thread Nano 3.1.5** 的工业物联网网关，面向工业现场多协议采集与云端接入：
本地 RS485/Modbus RTU 从机 + CAN 总线，云端经 ESP-01S 协处理器接入 OneNET（MQTT 物模型），支持双分区 OTA 升级、掉电配置保存、边缘联动规则、看门狗与故障黑匣子。

> 项目定位：F303 验证平台，后续计划无缝迁移至 GD32F470 并引入边缘计算能力。

---

## 功能特性

- **本地总线**
  - **Modbus RTU 从机**（RS485，9600bps）：`0x03` 读寄存器 / `0x06` 写单寄存器 / `0x10` 多寄存器写 / 广播地址 / 异常码；T35 帧间隔自适应
  - **CAN 0x100 周期心跳**（500kbps）：携带温度/光照/继电器/蜂鸣器快照，已验证与 STM32F103C8T6 双机互通
- **云平台接入**
  - GD32 ↔ ESP-01S 二进制帧协议（`0xAA55` 帧头 + CRC16，USART2）
  - OneNET 物模型 MQTT 上报/下发：传感器上报、继电器/蜂鸣器控制、云端配置下发（光照阈值/规则使能/运行模式）、自诊断帧
- **OTA 远程升级**
  - 独立 Bootloader（`0x08000000`，32KB）+ App Slot A（`0x08008000`，96KB）+ 暂存 Slot B（`0x08020000`，96KB）+ 元数据双页轮换
  - Modbus 自定义功能码 `0x41 BEGIN / 0x42 DATA / 0x43 END / 0x44 STATUS`，配套上传脚本 `Tools/ota_upload.py`
  - 传输阶段掉电/坏 CRC 均不破坏运行区，失败保留旧固件
- **工业控制语义**
  - `AUTO / MANUAL` 运行模式（重启默认回 AUTO 失效安全；AUTO 下本地 K3 拒绝切换继电器）
  - 告警评估（传感器故障 > 网络离线 > OTA 状态），LED 角色化：RUN / NET / ALM；数码管显示温度或 `E0x` 告警码
  - 边缘联动规则：光照阈值带 5% 滞回控制继电器，完全断网可用
- **可靠性加固**
  - FWDGT 独立看门狗（4s），6 个必需任务心跳齐全才喂狗（2s 宽限期）
  - HardFault 故障黑匣子写入 BKP 备份域（故障码 + PC），复位原因可追溯
  - 配置 A/B 双槽 + 序列号轮换存储于 AT24C02 EEPROM，掉电不丢
  - RTC（LXTAL 失败自动降级 IRC40K），Modbus 提供 Unix 时间戳
- **人机界面**
  - 0.96 寸 OLED 三页轮显（主页 / 调试 / ESP 诊断页），4 位 TM1650 数码管，3 键 3 灯
  - FinSH 命令：`date`（RTC 校时）、`health`（健康状态/看门狗自测）、`cfg`（配置查看/修改/保存）

---

## 硬件平台

| 项目 | 规格 |
|---|---|
| MCU | GD32F303RCT6（Cortex-M4，120MHz，256KB Flash / 48KB SRAM） |
| RTOS | RT-Thread Nano 3.1.5（Keil RTE 管理，`Projects/MDK-ARM/RTE/RTOS/`） |
| 调试串口 | USART0：PB6(TX)/PB7(RX)，115200，CH340 |
| RS485 / Modbus | USART1：PA2(TX)/PA3(RX)，DE：PB1，9600bps |
| CAN | CAN0：PA11(RX)/PA12(TX)，SN65HVD230，500kbps |
| WiFi 协处理器 | ESP-01S（U13）：USART2 PC10(TX)/PC11(RX)，115200，0xAA55 帧协议 |
| 存储 | AT24C02 EEPROM（PB8/PB9，软件 I2C）；W25Q128 SPI Flash（本版本 `/CS` 未接 MCU，驱动保留不用） |
| 显示 | OLED 软件 I2C（PC12/PD2）；TM1650 四位数码管（PC13/PB3） |
| 采集 | 光敏 ADC：PB0（ADC0_CH8）；DS18B20：PC9 |
| 执行/交互 | 继电器 PA15、蜂鸣器 PC8；LED×3（PB11/PB10/PB2，低电平点亮）；按键×3（PC6/PC4/PC5） |
| 版本边界 | 触摸（TTP223）与电机（TB6612/三相 TIMER0）本版本不焊接不实现，驱动保留备用 |

> 引脚完整定义见 `BSP/board_config.h` 与 `GD32F303RCT6工控板引脚功能表.xlsx`。

---

## 系统架构

```
                    ┌─────────────────────── GD32F303RCT6 (RT-Thread Nano) ───────────────────────┐
  光敏 ADC / DS18B20 ──► app_sensor ──┐                                                       │
  KEY ×3 ─────────────► app_key ──────┤                                                       │
                                      ▼                                                       │
                          ┌───────────────────────┐   互斥锁保护                              │
                          │  数据中心 g_sys_data   │◄──────────────────────────────────────┐  │
                          └───────────┬───────────┘                                       │  │
              ┌───────────────────────┼───────────────────────┬───────────────────────┐   │  │
              ▼                       ▼                       ▼                       ▼   │  │
        app_rule(规则)          app_ctrl(执行)          app_hmi(告警/HMI)        app_modbus(RS485) 
              │                       │                       │                       │  │  │
              └───────────────► 继电器/蜂鸣器 ◄─────────────┴───────────────────────┘   │  │
                                      ▲                                                   │  │
      esp-01s (0xAA55 帧) ◄── app_wifi ──► OneNET MQTT ◄── Web/APP 监控端                 │  │
      app_can ◄──► CAN 总线 (0x100 心跳)                                                  │  │
      app_ota ◄─── Modbus 0x41~0x44 ──► Bootloader 搬运 Slot B → Slot A                    │  │
      app_health(看门狗/心跳/黑匣子) / app_config(EEPROM A/B 双槽) / app_time(RTC)          │  │
                    └──────────────────────────────────────────────────────────────────────┘  │
```

**分层约束**：`BSP/`（寄存器与底层驱动，禁 RTOS/APP 依赖）→ `APP/`（业务与 RTOS 任务，禁 `gd32f30x.h`）；引脚/时钟统一在 `BSP/board_config.h`；通信数据一律经 `g_sys_data` 中转（写加锁 / 读快照）。

---

## 目录结构

```
├── APP/                     业务层（app_data / app_modbus / app_ctrl / app_rule / app_hmi /
│                            app_key / app_sensor / app_wifi / app_can / app_ota / app_config /
│                            app_health / app_time）
├── BSP/                     板级驱动（uart / uart2 / uart_dma / rs485 / can / at24c / spi_flash /
│                            rtc / wdt / ds18b20 / light / tm1650 / led / key / relay / beep / touch）
│   └── board_config.h       全工程唯一引脚/时钟/设备名配置入口
├── Bootloader/              独立 Bootloader 工程（CRC32 + 元数据 A/B 双页 + B→A 搬运 + VTOR 跳转）
├── Drivers/                 GD32F30x 标准外设库 / CMSIS / 历史 SYSTEM 与 OLED 驱动
├── Projects/MDK-ARM/        App Keil 工程（iiot-gateway-f303.uvprojx）+ RTE 配置
├── User/                    入口 main.c、RT_Thread_demo.c（任务创建）
├── Tools/ota_upload.py      OTA 上传工具（Modbus 0x41~0x44）
├── docs/                    上位机/Web/APP 对接规格与面试讲解手册
├── DEV_LOG.md               工程排障与复盘日志（最新在最上方，强烈推荐阅读）
├── keilkill.bat             Keil 中间文件清理脚本
└── GD32F303RCT6工控板引脚功能表.xlsx
```

---

## Modbus 寄存器映射（从机地址 1，9600 8N1）

| 地址 | 读写 | 说明 |
|---|---|---|
| `0x0000` | R | 温度（0.1℃，如 260 = 26.0℃） |
| `0x0001` | R | 光照 ADC 原始值（0~4095） |
| `0x0002` | R | 按键位图（bit0=K1, bit1=K2, bit2=K3） |
| `0x0003` | R | 触摸状态（本版本恒 0） |
| `0x0004` / `0x0005` | R | Unix 时间戳低/高 16 位 |
| `0x0010` | R/W | 继电器（0/1） |
| `0x0011` | R/W | 蜂鸣器（0/1） |
| `0x0012` | R/W | 运行模式（0=AUTO, 1=MANUAL） |
| `0x0020~0x0029` | R | 状态区：网络位图 / ESP 复位原因 / 启动次数 / 离线缓存 / 丢弃 / CRC 错 / MQTT 重连 / 诊断帧年龄 / 运行秒数高低 16 位 |
| `0x002A~0x002E` | R | MCU 启动次数 / 复位原因 / 故障码 / 故障 PC |
| `0x002F` | R | 告警码（0~3） |
| `0x0030~0x0034` | R/W | 配置区：从机地址 / 采样周期 / 继电器上电态 / 规则使能 / 光照阈值（写入即落盘 EEPROM） |

- 异常码：越界 `0x02`、非法值 `0x03`、EEPROM 写失败 `0x04`；写只读区 `0x02`；非法功能码 `0x01`
- OTA 自定义功能码：`0x41` BEGIN / `0x42` DATA / `0x43` END / `0x44` STATUS（多字节小端）

---

## 快速开始

### 1. 编译环境

- Keil MDK 5.39 + ARM Compiler V6.21（ArmClang）
- Device Pack：`GigaDevice.GD32F30x_DFP.2.6.0`
- RTOS Pack：`RealThread.RT-Thread.3.1.5`（RT-Thread Nano）

### 2. 编译

```powershell
# App
UV4.exe -r Projects\MDK-ARM\iiot-gateway-f303.uvprojx -j0 -o build.log

# Bootloader
UV4.exe -r Bootloader\MDK-ARM\bootloader.uvprojx -j0 -o boot.log
```

输出：`Output/iiot-gateway-f303.axf / .hex`、`Bootloader/MDK-ARM/Output/bootloader.axf / .hex`。

### 3. 烧录（SWD 首选）

| 分区 | 地址 | 大小 | 说明 |
|---|---|---|---|
| Bootloader | `0x08000000` | 32KB | 先烧 |
| App Slot A | `0x08008000` | 96KB | 运行区 |
| App Slot B | `0x08020000` | 96KB | OTA 暂存区 |
| Metadata | `0x08038000` / `0x08038800` | 2×2KB | 元数据 A/B 轮换页 |

- **先烧 Bootloader，再烧 App**；Keil 擦除方式必须保持 **Erase Sectors**（禁止 Erase Full Chip）
- App 单独烧到 `0x08008000` 不会运行（必须由 Bootloader 跳转）

### 4. OTA 升级

```powershell
python Tools\ota_upload.py --port COM11 --status-only          # 查询状态/版本
python Tools\ota_upload.py --port COM11 --version 9            # 上传新固件（读取 Output\iiot-gateway-f303.hex）
```

9600bps 下约 72KB 镜像耗时约 100s 传输 + 2.2s 重启安装；支持断点续传、坏 CRC 保护与传输中断保护（详见 `DEV_LOG.md`）。

### 5. FinSH 命令（调试串口 115200）

```
date                 # 查看 RTC 时间
date 2026-12-25 12:00:00   # 校时（UTC）
health               # 查看启动次数/复位原因/故障码/心跳位图
cfg show             # 查看持久化配置
cfg set period 2     # 修改采样周期（秒）
cfg save             # 保存到 EEPROM
```

---

## 云端与配套工程

- **OneNET 物模型**：基础属性 `temperature / light / key_bitmap / relay / buzzer` + 扩展 `light_threshold / rule_enable / mode / relay_state / beep_state / alarm_code / fw_version`
- **GD32 ↔ ESP-01S 帧类型**：`0x10` 传感器上报 / `0x11` 心跳 / `0x12` 配置上报 / `0x20` 控制指令 / `0x21` 网络状态 / `0x22` 自诊断 / `0x23` 配置下发 / `0x30` 回执
- **ESP-01S 协处理器固件**为独立 PlatformIO 工程（GD32 端只负责 USART2 二进制帧收发，不移植 MQTT/JSON 协议栈），不包含在本仓库中
- **CAN 对端测试固件**（STM32F103C8T6 + VP230 模块）为独立 Keil 工程，用于验证双机 500kbps 互通

---

## 文档

| 文档 | 说明 |
|---|---|
| [DEV_LOG.md](DEV_LOG.md) | 工程排障与复盘日志（硬件虚焊、DMA/中断、OTA、CAN 等踩坑记录） |
| [docs/上位机对接规格.md](docs/上位机对接规格.md) | Web/上位机与 OneNET、Modbus 寄存器、OTA 接口契约 |
| [docs/Web管理平台交接规格.md](docs/Web管理平台交接规格.md) | 基于 OneNET OpenAPI 的 Web 管理平台交接规格 |
| [docs/手机APP开发Agent提示词.md](docs/手机APP开发Agent提示词.md) | 手机 APP 开发任务书 |
| [docs/面试讲解与问答手册.md](docs/面试讲解与问答手册.md) | 项目架构讲解与面试问答手册 |

---

## 已知限制（后续迭代项）

- 电机控制（TB6612 / 三相 TIMER0 FOC）与触摸模块本版本不焊接不实现，驱动保留备用
- SPI Flash `/CS` 硬件未接 MCU，`bsp_spi_flash.c` 默认不参与编译（配置持久化使用 AT24C02）
- 32.768kHz LXTAL 晶振不可用，RTC 运行在 IRC40K 降级模式（精度有限，需定期校时）
- 板载 CAN 收发器 `Rs(pin8)` 经 0Ω 电阻接模拟地存在虚焊，当前使用飞线直连 GND；后续需补焊 0Ω 焊点后撤飞线
- Modbus 波特率 115200 提速功能暂缓（现场默认 9600）

---

## 版本

- **V1.0.0**（2026-12-25）：RS485/Modbus、WiFi/MQTT 上云、CAN 双机、OTA、可靠性加固、HMI 语义重构全部实板验收通过；电机控制与触摸模块后续完善。
