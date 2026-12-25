# 开发日志 (DEV_LOG)

> 记录规则见 `.trae/rules/开发日志与复盘规则.md`，**最新记录在最上方**。

---

## [2026-12-25] CAN 双机互通打通 - F103 模块 CANL 通路虚焊（冷焊）定案与修复

### 🔍 问题现象
更换新 VP230 模块后 CAN 双机仍不通：GD32 心跳全超时（`LEC=3` ACK 错、`TEC=128` error-passive、`rx=0`、`RX=1` 恒定）；F103 收到 GD32 的帧解成 **stuff 错误**（`REC=255 / LEC=1`）、自身发送卡死但 **`TEC=0`**。万用表测出诸多"矛盾"现象：显性窗口两端 **H=L=2.9V 无差分**、静态通断全部正常、60Ω 端接正常、两端位时序完全一致（GD32 `BTR=0x00180009` / F103 `BTR=0x00180005`，均精确 500kbps/12tq/83.3%）。

### 🧠 根本原因分析 (Root Cause)
**F103 外接 CAN 模块的 CANL 通路虚焊（冷焊）**——焊点静态零电流时导通（通断档测出"通"），显性驱动持续灌入 ~20mA 数秒后断开。断开后 L 线悬空，经 GD32 板上 120Ω 端接被拉到 H 电位，由此衍生全部"矛盾"读数：
- **两端 H=L=2.9V**：L 悬空被 120Ω 上拉到 H（2.9V），差分归零；
- **GD32 全盲**（RX=1 恒定、REC=0、rx=0）：接收器看 H 有摆动、L 被钉在 H 上 → 差分≈0，连 SOF 都看不见；
- **F103 半盲**（REC=255 stuff 错）：其接收器 L 输入悬空在芯片内部偏置(≈1.65V)，GD32 显性位差分 1.25V 可识别、隐性位仅 0.55V 落在判决死区 → 位判决随机错 → 每帧必 stuff 错、永不应答 → GD32 ACK 错；
- **双方 TEC=0 发送卡死**：各自发的隐性位读回"疑似显性"，在**仲裁场**内被判定为输仲裁——仲裁失败不涨 TEC，帧永远发不完，只能靠软件超时中止；
- **不对称性定侧**：GD32 全盲 vs F103 半盲 → 断点在 F103 模块侧；
- **动态 vs 静态矛盾**：上电自检 2ms 内 PASS（芯片内部差分自驱回路成立）vs 几秒后 DMM 读 2.9V（带载后接点断开）→ 冷焊典型特征。
排除项（排查中逐一销案）：GD32 系统时钟 108MHz 疑云（APB1 经 RS485/WiFi 串口长跑零误差证实=60MHz，CAN 恒 500k）、波特率/位时序、端接电阻、共地、模块供电、Rs 模式。

### 🛠️ 解决方案 (Solution)
1. 用户定位并补焊虚焊点（表笔按压模块端 L 时链路立即恢复是定位的关键线索）；
2. **GD32 侧固件 v8**（OTA 部署）：`APP_CAN_HB_ENABLE=1` 恢复心跳（[app_can.c](file:///f:/MCU_learn/GD32F303/Project/RT-Thread/GD32F303RCT6_IOT/GD32F303RCT6_RT-Thread/APP/app_can.c)）；
3. **F103 测试固件新增诊断**（[main.c](file:///F:/MCU_learn/Stm32F103/stm32f103c8t6_base/STM32F103-CAN/User/main.c)）：`CAN_TransceiverDiag()` 上电自检 + 显性/隐性各保持 12s 测量窗口（`CAN_MEASURE_BOOT`，**修复后已置 0**）；[CAN.c](file:///F:/MCU_learn/Stm32F103/stm32f103c8t6_base/STM32F103-CAN/System/CAN.c) 发送超时后 `CAN_CancelTransmit()` 撤销邮箱防占满。

### ✅ 验证结果（2026-12-25 回归 PASS）
75 秒抓取：GD32 **接收 107 帧**（0x101 序号 `0x38→0x75` 连续零丢帧，0x102 回执数据结构正确）、`tx_ok 43→88` 稳定增长、`tx_err` **冻结 36 零增长**、发送超时 **0 次**。F103 LED 闪 + OLED TX/RX 增长。CAN 双机通信正式打通，待办：F103 刷入测量窗口关闭版固件（18:05 已编译）、GD32 Rs 飞线永久化（补焊 R9→AGND 后撤线）。

### 📌 踩坑预警
- **静态通断测不出冷焊**：虚焊点零电流导通、带载（~20mA 持续）断开。判定必须用"动态带载测量"（显性窗口内量芯片 pin6 vs 端子电压是否一致）或直接看链路行为；
- **两端 H=L 同电位的指纹**：某侧 L 断路时，悬空 L 被对端 120Ω 端接拉到 H 电位——"显性窗口 H=L=2.9V"是单侧 L 断路的教科书症状；
- **"GD32 全盲 + F103 stuff 错"组合定侧**：一端完全看不见、另一端半看得见 → 断点在完全盲的那一端的对侧（信号来源侧）；
- **TEC=0 但发送卡死 ≠ 无对端**：无对端时 ACK 错会让 TEC 涨到 128；TEC=0 卡死是**仲裁永远输掉**（隐性位被读成显性），查 L 通路悬空；
- **杜邦线插接是排查利器也是坑**：表笔按压/插拔 = 机械恢复接触，可做临时验证（本次靠"表笔一搭 TX/RX 就动"锁定虚焊位置），但正式连接建议螺丝端子或焊接；
- 万用表读数有矛盾时，先怀疑测量时刻与总线活动不同步，用**日志窗口标记（DOMINANT/RECESSIVE 打印）与测量同步**再下结论。

---

## [2026-12-16] OTA v7 部署 - 云端配置通道固件上线（OneNET 属性 + ESP 烧录 + GD32 OTA）

### 🔍 背景
OneNET 已新建 7 个 int32 属性、ESP 新固件已烧录，通过 Modbus OTA 将 GD32 从 v6 升级到 v7 验证云端配置通道。

### 🛠️ 部署过程
- `ota_upload.py --status-only`：`IDLE version=6`；镜像 72584B（70.9KB），crc32=0x04254475
- `ota_upload.py --version 7`：BEGIN OK → 擦除 1.4s → 9600 传输 100s → END OK → 2.2s 重启安装 → **PASS installed version=7**
- 部署后寄存器回读：采集区温度 221(22.1℃)/光照 4095/时间 lo=326；控制区 relay=0/beep=0/**mode=0(AUTO)**；状态区 **net=3（WiFi+MQTT 在线）**、ESP rst=3/boot=1/reconn=1、诊断帧 age=8s、crc_err=0、MCU boot=34/rst=3(软件复位)/alarm=0；配置区 addr=1/period=1/relay_boot=0/rule=0/**threshold=1000**

### 🐞 排障记录
- 首次 `--status-only` 及原始 Modbus 读帧均无响应；重新确认 USB-TTL+MAX3485 接线并重启后，9600 下读回 `01 03 02 00 dc b9 dd` 正常，随后 OTA 全程通过。**排查时先发原始读帧验证链路，再动 OTA 脚本。**

### ✅ 0x23 云端下发验证 PASS（2026-12-16）
- OneNET 设置 `light_threshold=1500`、`rule_enable=1` → Modbus 回读配置区 `0x0034=1500`、`0x0033=1`（`0x0030~0x0034 = [1,1,0,1,1500]`），说明 0x23 CONFIG_CMD → `wf_handle_config_cmd` → `App_ConfigSave` 整条链路生效；
- 同时状态区 `net=3`、诊断帧 age=7s、MCU boot=34/rst=3（未重启），确认设备持续在线稳定；
- 注：`mode` 当前仍为 0(AUTO)，如云端未改 mode 属正常；`fw_version`=7 可在 OneNET 侧确认 0x12 上报。
- 按用户决定：剩余的 `mode` 复读 / EEPROM 重启持久化 / OneNET 回显不再单独测试；云端配置通道视为验收通过。
- 新增交付物 `docs/Web管理平台交接规格.md`（阶段一·基于 OneNET OpenAPI 的轻量 Web 管理平台，含架构、OneNET 接入要求、REST API、数据表、权限矩阵、14 条验收用例），供另一 Agent 实现。

---

## [2026-12-15] 云端配置通道 - 0x12/0x23 帧 + ESP 物模型扩展（阈值/规则/模式/告警/版本上云）

### 🔍 背景
Web 上位机需要远程设光照阈值、切 AUTO/MANUAL、看告警与固件版本；原物模型只有 temperature/light/key_bitmap + relay/buzzer，配置只能现场 FinSH 或 Modbus。

### 🧠 方案
1. **GD32 app_wifi**：新增 `0x12 CONFIG_REPORT`（9B：模式/规则/阈值/周期/继电器/蜂鸣器/告警码/FW 版本，每 2s）与 `0x23 CONFIG_CMD`（item + u16 LE）。阈值/规则走 `App_ConfigSave` 落盘 EEPROM，模式写 `g_sys_data.ctrl.mode`，处理完回 `0x30 ACK`。
2. **ESP 端**：`frame_protocol.h` 增加 0x12/0x23；`net_mqtt` 新增配置回调与 `updateDeviceConfig()`，属性上报按变化立即补报；新增 7 个 int32 属性：`light_threshold`/`rule_enable`/`mode` 可写，`relay_state`/`beep_state`/`alarm_code`/`fw_version` 只读。
3. **平台**：OneNET 控制台需先建属性。部署顺序必须"**建属性 → 烧 ESP → OTA GD32**"，否则含未知属性的上报可能被平台拒绝，原有遥测会中断。
4. **交接文档**：`docs/上位机对接规格.md`（物模型/主题/OneJSON/寄存器/OTA/Web 验收用例/部署清单）。

### ✅ 编译
- GD32：0 Error 0 Warning（Code=58332 / RO=14156，镜像待 OTA v7）
- ESP：PlatformIO SUCCESS（RAM 36.1%，Flash 38.9%）

### ⏳ 待部署验证
OneNET 建 7 个属性 → 烧 ESP 固件 → OTA GD32 v7 → 平台设 `light_threshold` 验证设备侧生效、`mode`/`alarm_code`/`fw_version` 回显。

### 💡 经验
- 物模型属性扩展必须"平台先行"：设备端先上报未定义属性有被整包拒绝的风险；
- 配置类属性要"读回为准"：云端 set 成功只代表下发成功，最终以 `relay_state`/`light_threshold` 回读和 GD32 ACK 为准；
- 复用既有 0xAA55 帧 + 0x30 ACK 通道扩展配置，比新开一条云通道改动小、可复用离线/重连逻辑。

---

## [2026-12-15] HMI 工业语义重构 - LED 角色/数码管/按键/告警/手自动模式

### 🔍 背景
原 HMI 是教学演示语义：数码管滚动运行秒数、按键一对一 toggle LED、按键触发蜂鸣、OLED 双页轮播。对工业网关来说，现场看不到"故障/模式/输出状态"，灯和按键也容易被误读为执行机构动作。

### 🧠 方案
1. **数据中心扩展**：`ctrl.mode`(AUTO/MANUAL) + `info.alarm_code`(0~3)，所有 HMI 显示与 Modbus 共用同一来源。
2. **新增 `app_hmi`**：250ms 评估告警（传感器 > 网络 > OTA），驱动 **LED1=RUN(1Hz)、LED2=NET、LED3=ALM**；页面按键后保持 60s，否则 5s 轮播。
3. **按键语义**：K1=翻页；K2 短按 AUTO↔MANUAL、长按强制 AUTO（失效安全）；K3 仅 MANUAL 下切换继电器，AUTO 下拒绝（防误动）。
4. **数码管**：正常显示温度（1 位小数，`TM1650_ShowTemp`），告警显示 `E0x`（`TM1650_ShowCode`），不再显示秒数。
5. **规则**：MANUAL 或规则关闭时停用光照规则；删除按键蜂鸣（蜂鸣器只作为云端/Modbus 可控输出）。
6. **Modbus**：新增 `0x0012` 运行模式（0x03/0x06/0x10 可写）、`0x002F` 告警码（只读）。
7. **OLED 三页**：主页面（过程值/输出/模式/网络/告警/版本）、调试页（地址/波特率/启动次数/复位原因/固件版本/OTA 状态）、ESP 诊断页。

### ✅ 实测（2026-12-15）
- OTA v6 部署 PASS（70.5KB，98s + 2.2s 安装）；
- 寄存器回归：默认 mode=AUTO、0x06 写 MANUAL/继电器、0x10 多写三寄存器、0x002F alarm=0、net=3、boot=27/rst=3/fault=0；
- 视觉/按键项（数码管温度、OLED 三页、LED RUN/NET/ALM、K1/K2/K3 动作）待现场确认。

### 💡 经验
- 工业 HMI 的灯/键/蜂鸣器必须绑定"系统状态/模式/告警"，不能做"按键点灯"式演示逻辑；
- 本地手动输出必须有模式门控（AUTO 下拒绝），否则容易和云端/规则互相覆盖；
- 告警码要单一来源（`app_hmi` 评估），OLED/数码管/Modbus 只读同一字段，避免多处判断不一致。

---

## [2026-12-13] OTA 第 2 步 - APP 接收器上线 + 长帧判据/BEGIN 长度两处踩坑

### 🔍 背景
Bootloader 与 app 重链接已就绪，本步实现"在线收固件"：RS485/Modbus 自定义功能码把镜像写进 Slot B，校验后置元数据 PENDING，软复位交给 Bootloader 搬运。

### 🧠 方案
- 自定义功能码（用户自定义区 65~72）：`0x41 BEGIN(size/crc32/version)` / `0x42 DATA(offset+96B)` / `0x43 END` / `0x44 STATUS`，多字节小端；不支持广播。
- BEGIN 只做参数校验并挂起擦除请求，由独立 OTA 线程擦 Slot B（约 1s），上位机轮询 STATUS 直到 READY，响应不会被擦除拖慢。
- DATA 在 Modbus 任务内直接写 Flash（96B≈0.7ms），END 整镜像 CRC32 复核后写元数据，300ms 后 `NVIC_SystemReset()`。
- 分片 96B：整帧 105B，低于 USART1 DMA 单次缓冲 128B，避免 DMA 满停丢字节。

### 🐞 踩坑
1. **BEGIN 长度判断错误**：把 PDU 长度 13 当整帧长度，实际传入含地址 1B + CRC 2B = 16B，导致永远回 PARAM。自定义功能码长度一律按"整帧"核对。
2. **长帧被 T35 截断**：原 `modbus_poll` 先做帧完成结算再取包，105B 帧跨 2~3 轮取包时，第二轮就会因"距上次读包 ≥ T35"被当成完整帧送解析，CRC 必挂。改为**先取包（取到就刷新时间戳并 return），无新数据时才做 T35 结算**；帧缓冲 64→192、任务栈 1024→1536。
3. **状态语义**：`status.version` 必须是"已安装版本"，失败尝试的版本号只放 `ota_new_version`，校验通过后才提升；END 长度不符置 FAILED（不再卡 READY），READY/FAILED 均允许重新 BEGIN。

### ✅ 实测 PASS（2026-12-13）
- 完整升级 v2、v3 两次：9600 下 70KB 传输 96s + 擦除 1.2s + 重启安装 2.2s；`0x44` 回读 IDLE/version=3；
- 坏 CRC：END 回 6(CRC)、状态 FAILED、旧固件继续跑（传感器读取正常）；
- 状态机：BEGIN(ver99) 失败后 version 仍为 2；未发数据 END 回 PARAM 且置 FAILED；FAILED 后 re-BEGIN OK；
- 升级后回归：温度 26.8℃/光照 3096/配置 addr=1 period=1s/网络 net=3 全正常，`last_rst=3`（软件复位）、fault=0。
- **传输中途断电模拟（2026-12-15）**：v4 环境上传到 13KB（约 18%）时用 SWD（openocd `reset run`）复位 MCU 模拟掉电——上传进程下一帧收到 BUSY 后中止；重启后 `0x44` 回读 **IDLE/version=4**、传感器 24.2℃/2478 正常（旧固件完好）；随后重新 OTA **v5 完整 PASS**（传输 96s + 安装 2.2s，回读 version=5）。原理：传输阶段只写 Slot B，元数据仍是 IDLE，重启后 Bootloader 直接跳旧 A；残余半包由下次 BEGIN 重新擦除。

### 💡 经验
- Modbus 自定义功能码的 `len` 是整帧长度（含地址与 CRC），别混用 PDU 长度；
- 带 DMA 环形缓冲的判帧，**"静默"应以"环形缓冲取空"为前提**，否则长帧必被截断；
- OTA 状态里的"版本"要区分"当前已安装"与"本次待安装"，否则一次失败上传会让云端误判设备版本；
- 上位机工具要支持断点续传（READY + received 对齐）与重试，9600 下 70KB 约 1.5 分钟，重传整包代价高。

---

## [2026-12-13] OTA 双分区第 1 步 - Bootloader 落地 + app 重链接 0x08008000

### 🔍 背景
网关需要远程升级能力。原工程 app 链接在 0x08000000，整片 256KB 无 Bootloader，升级必须拆机 SWD。方案定为"Bootloader 32KB + Slot A 运行区 96KB + Slot B 暂存区 96KB + 元数据 2 页"，升级在 app 内收固件写 B，复位后 Bootloader 搬运到 A。

### 🧠 关键设计
1. **搬运式而非双镜像独立链接**：app 永远链接 0x08008000，OTA 只写 Slot B，Bootloader 校验后擦 A、B→A 搬运。避免为两个槽各出一份固件，也让 VTOR 固定。
2. **元数据放 Flash 而非 EEPROM**：0x08038000/0x08038800 两页轮换写（seq 递增 + CRC16），写新页掉电旧页仍有效；Bootloader 读元数据不需要 I2C 驱动。
3. **向量表偏移**：原工程从未设置 VTOR（依赖 0x08000000 别名）。重链接后必须在 SystemInit 里 `SCB->VTOR = FLASH_BASE | VECT_TAB_OFFSET`，工程宏定义 `VECT_TAB_OFFSET=0x8000`；Bootloader 工程不定义该宏，默认 0。
4. **失败不砖机**：B 校验失败→元数据置 FAILED，仍跳旧 A；搬运中途掉电→状态 INSTALLING，下次上电重搬（B 未动）。

### 🛠️ 实施
- `Bootloader/ota_layout.h`：分区地址/元数据结构/状态机（双端唯一来源）
- `Bootloader/ota_flash.c/h`：CRC32（半字节查表，兼容 zlib）、Flash 擦写+回读、元数据 A/B 轮换、向量表合法性/整镜像 CRC 校验
- `Bootloader/boot_main.c`：UART0 日志（115200 PB6/PB7）、PENDING/INSTALLING 时校验+搬运、`boot_jump()` 清 NVIC/SysTick、设 VTOR/MSP 跳转；无合法 app 时 LED 闪
- app：uvprojx IROM 改 `0x08008000/0x18000`、`TextAddressRange` 同步、宏 `VECT_TAB_OFFSET=0x8000`；`system_gd32f30x.c` 设 VTOR

### ✅ 实测 PASS（2026-12-13）
两侧编译 0 Error 0 Warning（Bootloader Code≈11.4KB；app Code=51980/RO=13944 ≈ 66KB，96KB 槽余 30KB）。map 确认 `LR_IROM1 Base: 0x08008000`。烧录后串口日志：
```
[boot] OTA Bootloader v1.0 (Dec 13 2026 19:35:44)
[boot] sysclk=120000000Hz
[boot] meta: none
[boot] jump app @08008000
...（app 全功能正常：OLED/Modbus/WiFi/配置/传感器）
```

### 💡 经验
- **改 Flash 布局后 app 必须显式设 VTOR**，否则中断向量仍从 0x08000000 取，表现为 HardFault/静默死机；
- Keil 烧 app 必须保持 "Erase Sectors"，"Erase Full Chip" 会连 Bootloader 一起擦；
- Bootloader 工程从 app 工程复制后要**删除 `<RTE>` 段并替换 `<Groups>`**，否则 RT-Thread 组件按 Target 名绑定会静默带入；还需补 `..\..\User` 包含路径（`gd32f30x_libopt.h` 在 User 目录）。

---

## [2026-12-13] RTC 时间戳 - 晶振失效降级 + 库函数死等卡启动 + 复位后 IRC40K 停走

### 🔍 问题现象
1. 首次接入 RTC：启动日志 `lxtal not stable, rtc disabled`，`date` 不可用、Modbus 0x0004=0；
2. 加 IRC40K 降级后板子"假死"：只打印一行 RTC 日志后全系统静默（无 Modbus/无心跳）；
3. 修复卡死后 `date` 正常，但**每次复位后 RTC 再次失效**（`rtc disabled`）。

### 🧠 根本原因分析 (Root Cause)
1. **LXTAL 32.768k 晶振硬件不可用**（未焊/虚焊/负载电容问题），起振判定"通过"但频率不稳。
2. **GD32 库 RTC 函数无超时**：`rtc_register_sync_wait()`/`rtc_configuration_mode_enter()` 内部是 `while(标志)` 死等；LXTAL 不稳时程序永久卡在 main 线程——而看门狗此时还没启动，表现就是整机静默"假死"。
3. **IRC40K 使能位在普通电源域（RCU_CTL）**，每次复位清零；RTC 时钟源选择在备份域（BDCTL.RTCSRC）保留，复位后 RTC 仍在"等一个已关闭的振荡器"→ 停走。

### 🛠️ 解决方案 (Solution)
1. `bsp_rtc.c` 全部改为**直接寄存器操作 + 迭代超时**（RTC_CTL/RTC_PSCH/RTC_PSCL/RTC_CNTH/L），任一步超时立即降级或禁用，绝不阻塞启动；
2. 初始化：优先 LXTAL，失败/超时→复位备份域→IRC40K(39999 预分频)；
3. 复位恢复：按备份域记录的源**重新打开振荡器**（IRC40K 必须重开）+ 重写 RTCEN + 清 RSYNF 再等；RSYNF 异常时用 `RTC_DIVL` 是否变化兜底；仍失败→备份域复位重建 IRC40K 并告警（时间从 0 起）；
4. 时钟源记录在 BKP_DATA_5，初始化魔数在 BKP_DATA_4。

### ✅ 实测
- `date` 校时 12:00:00 → 5 分钟后读 12:04:59；WDT 复位后 `rtc resumed src=irc40k unix=1797249905`，随后 12:05:17 连续；
- Modbus 0x0004/0x0005 时间与 `date` 一致。

### 💡 经验
- 裸机/RTOS 启动阶段调外设，**任何"等标志位"都要有超时**，否则一个坏晶振能把整机变砖；
- GD32/STM32 的 RTC 时钟源在备份域、振荡器使能在普通域，**复位恢复必须重开振荡器**；
- 晶振不良时 IRC40K 可作降级时间源，但精度只够相对时标，工业场景需校准或换晶振。

---

## [2026-12-13] 系统可靠性 - FWDGT 看门狗/黑匣子/配置 A-B 双备份/Modbus 规范化

### 🔍 问题背景
工业场景要求"任务僵死能自恢复、复位可追溯、掉电不丢配置、主站协议规范"。原固件 HardFault 只 `while(1)` 挂死、无看门狗、配置单份记录（写中途掉电会丢）、Modbus 仅 0x03/0x06 且 T35 固定 4ms（只对 9600 合规）、不支持广播/0x10。

### 🧠 实施与关键坑
1. `BSP/bsp_wdt.c`：FWDGT(IRC40K/64, 4s) + RCU 复位标志读原因 + **BKP 备份域故障记录（故障码+PC）**；`APP/app_health.c` 任务心跳位图 + 监控线程"心跳齐全才喂狗"，HardFault 经 `rt_hw_exception_install` 钩子先落盘再交默认处理（打印后 while(1)，最终由看门狗复位）。
2. **坑（心跳窗口与任务周期不匹配）**：监控每 500ms 检查，而 sensor 任务周期 ~1.7s（DS18B20 750ms），每个周期都误报 `heartbeat missing`，靠"偶尔齐全喂一口"侥幸不复位；一旦采集周期配置到 60s 必然被打死。修法：sensor 长延时拆 200ms 分片补心跳 + 监控加 **2s 宽限期**（持续缺失才停喂，日志只打一次）。
3. 配置 v4：EEPROM 0x00/0x20 **双槽 A/B + seq 轮换**，每次写非当前槽、上电取 seq 较新的有效槽——写新槽掉电可回退旧槽；启动次数/复位原因/故障码诊断记录放 0x40 区（魔数+CRC）。
4. Modbus 规范化：T35 = ceil(35000/baud) ms 自适应；新增 **0x10 多寄存器写**（控制区/配置区，先整体校验地址、不部分写）；**广播地址 0**（写执行不回应）；非法功能码回 **0x01**；状态区 0x002A~0x002E 暴露网关启动次数/复位原因/故障码/故障 PC。
5. 自测手段：FinSH `health` 打印健康信息，`health hang` 停喂狗 8s 验证复位链路。

### 🛠️ 实板验证 PASS（2026-12-13）
- `health hang` → 约 4s 复位，启动日志 `reset=watchdog(1) boot=5`，再次复位 `boot=6`；
- 状态区读 16 个：`gw_boot=5 gw_last_rst=1`；0x10 写 period=2 回读一致；广播写继电器 0 字节响应且实际动作；非法功能码 `84 01`；T35=4ms；
- 配置 A/B：seq 2→slot0、3→slot1、4→slot0、5→slot1，重启 `loaded: slot=1 seq=5`；修复心跳分片后 `heartbeat missing` 不再出现。

### 💡 经验
- 心跳监控窗口必须大于"最慢任务的最大阻塞时间"（DS18B20 750ms、OLED 刷屏 200ms 都要算），推荐"宽限期 + 持续缺失判定"，别用单拍判断；
- FWDGT 一旦使能不可关闭，初始化必须放在所有关键任务创建之后；
- BKP 备份域 + RCU 复位标志是最低成本的黑匣子（有 VBAT 电池时掉电仍保留故障码）。

---

## [2026-12-13] 系统 - 上电即死 + FinSH 丢字符：主线程栈过小 & 串口轮询取字符

### 🔍 问题现象
1. 加入配置持久化模块后，烧录上电即死：无串口输出、OLED 不显示，形似"板子坏了"（实为 HardFault 后 while(1) 挂起）。
2. 修复后系统能跑，但 FinSH 输入不可靠：`cfg` 被解析成 `ccfg`、`cfg set period 3` 变成 `cfeeriod 3`，命令经常 `command not found`。

### 🧠 根本原因分析 (Root Cause)
1. RT-Thread Nano 的 `RT_MAIN_THREAD_STACK_SIZE` 只有 **256B**（main 线程栈从 15KB 堆分配）。main 原本只做"创建线程"，栈够用；新增 `App_ConfigInit()`（EEPROM 读 + 首次写默认值 + 日志）后调用链变深，**栈溢出踩坏堆数据 → HardFault**。HardFault 处理是 `while(1)`，所以表现为死机而不是复位。
2. `finsh_port.c` 的 `rt_hw_console_getchar()` 采用"轮询 RBNE → 读 DATA → `usart_flag_clear(RBNE)`"。RBNE 是**写 0 清除**型标志，读 DATA 本身已自动清除；多写这一下会把"读数据与清标志之间"新到的字节标志吞掉但数据仍留在 DR，下次读到旧字节 → 字符重复/丢失。另外轮询式取字符会被高优先级任务（CAN 发送超时忙等）长时间饿死，USART 只有单字节数据寄存器，一次溢出就丢字符。

### 🛠️ 解决方案 (Solution)
1. `RTE/RTOS/rtconfig.h`：`RT_MAIN_THREAD_STACK_SIZE` 256 → **1024**（栈来自堆，不占静态 RAM）。
2. 调试串口改为 **RXNE 中断 + 128B 环形缓冲**（`BSP/bsp_uart.c` 新增 `USART0_IRQHandler()` 与 `BSP_UartRxGet()`，`finsh_port.c` 只从缓冲取字节），彻底消除丢/重字符。
3. 配置掉电保存全链路实板验证 PASS：`cfg set period 3` → `cfg save`（打印 `saved: ... period=3s`）→ 按复位 → 启动日志 `loaded: addr=1 baud=9600 relay_boot=0 period=3s`；采样日志间隔 ≈3.7s（配置 3s + DS18B20 转换 ~0.75s）；最后 `cfg default` 恢复出厂。

### 💡 经验
- Nano 工程只要在 main 线程里做"带调用链的初始化"（EEPROM/Flash/网络），先把主线程栈加到 1KB 以上；故障现象"上电即死"极具误导性。
- GD32/STM32 的 RBNE 是 rc_w0 标志：**只读 DATA，不要额外写标志位**；控制台接收一律中断 + 环形缓冲。
- 用 PowerShell 抓串口日志时注意：`Out-File` 默认写 UTF-16、`AppendAllText` 默认 UTF-8，混写会导致整份日志乱码（本次踩过一次，按字节重新解码才读出内容）。

---

## [2026-12-11] 传感器 - 光敏读数恒 880~899：ADC 序列 rank 从 0 起，实际采到了 PA0

### 🔍 问题现象
无论白天/黑夜/手电筒直照，OLED `L:`、Modbus 0x0001、OneNET light 恒在 880~899（±19 LSB 抖动，≈0.71V）。万用表实测 PB0 电压随光照大幅变化：熄灯 0.4V / 室内开灯 2.4V / 手电筒 2.8V —— 说明模拟前端完好，ADC 采的不是 PB0。

### 🧠 根本原因分析 (Root Cause)
`bsp_light.c` 原代码：
```c
adc_regular_channel_config(ADC0, 1, ADC_CHANNEL_8, ...);   /* rank 传了 1 */
adc_channel_length_config(ADC0, ADC_REGULAR_CHANNEL, 1);  /* RL = length-1 = 0 */
```
GD32F30x 标准库 `adc_regular_channel_config()` 的 rank 是 **0~15（0 起）**，而 `length=1` 时规则组只转换**第 0 个序列槽位**。传 rank=1 把通道 8 写进了第 2 槽位，第 0 槽位保持复位默认值 0 → 实际一直转换 **通道 0 = PA0**。PA0 是电机 A 相电流采样，本版本电机未焊接，属于**悬空 AIN**：SAR 采样保持电容只保留残余电荷，读数表现为"任意中值 + 小幅噪声"（≈0.71V / 880 counts），与光照完全无关。

### 🛠️ 解决方案 (Solution)
rank 参数 1 → 0，并加注释防回归：
```c
/* GD32 库 rank 从 0 起(0~15), length=1 只转换第 0 槽位;
 * 误传 rank=1 会让通道 8 落到第 2 槽位, 实际采到复位默认的通道 0(PA0 悬空) */
adc_regular_channel_config(BSP_LIGHT_ADC, 0, BSP_LIGHT_CHANNEL,
                           BSP_LIGHT_SAMPLE_TIME);
```
修复后预期读数：熄灯 ≈500（0.4V，运放输出已饱和到下限）/ 室内 ≈3000（2.4V）/ 手电 ≈3500（2.8V）。

### 💡 经验
- GD32F30x 标准库的 rank / 序列索引一律 **0 起**；STM32 SPL 是 1 起，跨平台移植极易踩雷
- 判据：ADC 读数长期停在中值附近 ±几十 LSB 抖动 = 典型**输入悬空**特征。先量引脚直流电压，电压正常 → 查通道号/序列槽位配置，别急着判硬件
- 该板光敏前端（GL5506 4-7k + R14 4.7k 分压 → TLC2272 同相放大，R15/R16 各 1k 接 3V3）传递函数约 `Vout = 2·Vin − 3.3`：暗端会被钳在 0 附近（饱和底 ≈0.4V），只有亮端有线性度——夜间分辨率差属硬件设计局限，可接受

---

## [2026-12-11] 通信 - 云端下发控制"平台显示成功但设备无动作"：回调被 begin() 清零

### 🔍 问题现象
OneNET 平台属性设置下发 `{"params":{"buzzer":true,"relay":true}}`，平台返回 `{"code":0,"data":{"code":200},"msg":"succ"}`（显示成功），ESP 也确实收到了 MQTT 消息并回复了 set_reply，但 GD32 完全没有 `cloud ctrl` 日志、继电器不动作。上行数据（温度/光照）一切正常。

### 🧠 根本原因分析 (Root Cause)
`main.cpp` 的初始化顺序错误：
```cpp
cloud.setCtrlCallback(onCloudCtrl);   // 先注册回调
cloud.begin();                        // begin() 内部 ctrl_cb_ = NULL 把它清掉了
```
`NetMqtt::begin()` 作为初始化函数重置了所有成员（包括 `ctrl_cb_`），导致回调永远为 NULL。
`handlePropertySet()` 里有 `if (ctrl_cb_ != NULL)` 保护，于是**静默跳过转发**，但仍照常发送 set_reply —— 形成"平台显示成功、设备毫无反应"的欺骗性现象。

### 🛠️ 解决方案 (Solution)
1. `begin()` 内不再重置 `ctrl_cb_`（成员初始化交给构造函数/显式清零时机）。
2. `main.cpp` 调整为防御性顺序：**先 `cloud.begin()` 完成全部初始化，再 `cloud.setCtrlCallback()` 注册回调**，并加注释说明原因。

### ✅ 验证结果
修复后云端下发 `relay=true` → GD32 打印 `cloud ctrl: target=1 value=1 -> g_sys_data` → 继电器吸合 → 平台收到 set_reply。**云端控制下行闭环**。

### 📌 踩坑预警
- **"回调注册"必须放在"对象初始化"之后**：任何 `begin()/init()` 都可能重置成员，先注册后初始化是经典失效点。
- **set_reply 成功 ≠ 业务执行成功**：应答只是协议层礼貌，业务是否执行要看 `ctrl_cb_` 是否有效。排查下行问题时，先确认回调指针非空。
- 带 `if (cb != NULL)` 保护的回调最危险——它把"配置遗漏"变成了"静默不执行"，日志上毫无痕迹。关键路径建议对 NULL 回调打一条 `LOG_E`。

---

## [2026-12-10] 通信 - GD32↔ESP 双向全断：库函数 gpio_pin_remap_config 把 USART2 重映射写错 + USART2 DMA 请求不可用

### 🔍 问题现象
GD32 与 ESP-01S（U13 座，USART2 PC10/PC11）双向完全不通：
- OneNET 平台无传感器数据（GD32→ESP 方向断）
- 云端下发 relay 控制，GD32 无 `cloud ctrl` 日志（ESP→GD32 方向断）
- 但 GD32 侧：`stat: tx` 持续增长（发送计数在走）、`idle=8` 恒定（只有自检那 8 字节）、USART2 内部环回自检 **PASS**
- PC10/PC11 静态电压实测均 3.3V、PCB 走线通断实测正常

### 🧠 根本原因分析 (Root Cause) —— 两层叠加
1. **`gpio_pin_remap_config(GPIO_USART2_PARTIAL_REMAP, ENABLE)` 没有把 USART2 正确映射到 PC10/PC11**（主因）：
   GD32F30x 库该函数内部执行 `temp_reg |= ~PCF_SWJCFG_MASK`（`PCF_SWJCFG_MASK=0xF8FFFFFF`，故 `~` 后 = `0x07000000`），会**把 SWJ_CFG 写成 111（禁用 SWD/JTAG）**；且对 `USART2_REMAP[1:0]` 这类多 bit 字段的置位依赖库内部 `PCF_LOCATION` 分支实现，实测最终寄存器未得到期望的 `01`（部分重映射）。
   症状特征：**内部 HDEN 环回 PASS（不经过外部引脚）但 PC10/PC11 上无任何波形**。
2. **USART2 的 DMA 接收请求在 DMA0 CH0~CH7 全部无响应**：
   RBNE 正常置位、IDLE 正常触发、`USART_CTL2` 的 DENR(bit6) 已使能，但 `dma_transfer_number_get()` 恒为初值 → DMA 控制器从未收到 USART2 的请求信号。USART1(RS485, CH5) 的 DMA 同框架工作正常，说明是 USART2 特有的映射问题。

### 🛠️ 解决方案 (Solution)
1. **绕过库函数，直接读-改-写 AFIO_PCF0**：
```c
/* bsp_uart2.c: USART2_REMAP[1:0] = 01 = 部分重映射 PC10/PC11
 * 不用 gpio_pin_remap_config: 会污染 SWJ_CFG(置111禁用SWD) */
AFIO_PCF0 = (AFIO_PCF0 & ~AFIO_PCF0_USART2_REMAP) | (0x01U << 4);
```
   并加验证日志：`remap check: AFIO_PCF0=... GPIOC_CTL1=...`
   修复后实测 `AFIO_PCF=02000014`（bit4=1）✓
2. **USART2 接收改为 RXNE 中断逐字节模式**（`BSP_WIFI_RX_USE_DMA=0`，board_config.h），不占 DMA 通道；115200 下 CPU 开销约 1~2%。DMA 路径保留为编译期开关供 F470 迁移后再试。
3. **建立 USB-TTL 双向物理层测试法**（本次排障的决定性工具）：拔掉 ESP，USB-TTL 的 TX→PC11 / RX→PC10 / GND 共地，Python 脚本一边向 GD32 发 CTRL_CMD 帧、一边抓 PC10 回读，18 秒内即可判定"发送/接收"哪条路径断。
4. **ESP 固件加心跳回执**：收到 GD32 心跳立即回一帧 NET_STATUS，使 GD32 的 `rx` 计数可独立确认接收方向（也修复 GD32 重启后拿不到网络状态的缺陷）。

### ✅ 验证结果（2026-12-10 USB-TTL 台架 / 2026-12-11 整机上云）
1. **USB-TTL 双向测试**：`cloud ctrl hits=10`（控制帧全收，继电器实际吸合/回位）、`bytes seen on PC10=230`、帧解析全对（0x11 心跳 / 0x10 传感器 / 0x30 ACK），`AFIO_PCF0=02000014`（bit4=1 重映射正确）。
2. **整机上云 PASS（2026-12-11）**：ESP 插回 U13 座后，GD32 `idle` 由 0 涨到 6111、`crc=0`；GD32 日志出现 ESP 心跳回执帧 `AA 55 01 21 03 78 51`（flags=0x03，WiFi+MQTT 均在线）；ESP 的 MQTT 发布日志显示 `{"temperature":{"value":22.5},"light":{"value":902}}`，与 GD32 采集值完全一致；**OneNET 平台属性页确认温度/光照/按键实时更新**。至此「GD32 采集 → 帧协议 → ESP → OneNET 物模型」上行链路闭环。
3. 复盘中无法严格区分"库函数重映射错误"与"接线交叉"各自的贡献（两者同期修复），但可确认：直接写 AFIO_PCF0 的写法可靠、USB-TTL 交叉接线是排障的必要条件。

### 📌 踩坑预警
- **"内部环回 PASS 但外部引脚无波形" = 重映射没生效**，不要怀疑芯片或焊接。GD32 的 `gpio_pin_remap_config()` 不可信，涉及 USART2/多 bit 重映射时直接写 AFIO_PCF0。
- **该库函数把 SWJ_CFG 写成 111（禁用 SWD）**——这极可能就是本项目"SWD 时好时坏、必须靠复位才能连上"的老根因，待单独验证。
- **GD32F303 的 USART2 DMA 请求不可用（实测 CH0~CH7 全无响应）**，接收请用 RXNE 中断；不要照抄 STM32F103 的 DMA 映射表。
- 排查串口链路的标准顺序：①内部环回（验内核）→ ②外部引脚双向测试（验重映射与走线）→ ③对端固件。本次第①步 PASS 误导了很久。
- **USB-TTL 与 MCU 的 TX/RX 必须交叉**：MCU 的 TX(PC10) 接 USB-TTL 的 RX，MCU 的 RX(PC11) 接 USB-TTL 的 TX。接反时两个 TX 互怼，双向全无数据。

---

## [2026-12-10] 通信 - ESP-01S 连 OneNET "连上即断"：buildTopics() 从未调用 + 物模型主题名错误

### 🔍 问题现象
ESP8266(ESP-01S) 固件 MQTT 每次都能 `MQTT connected`（CONNACK 成功，鉴权/token/三要素全部正确），但 **49~78ms 后被服务器 RST 硬断**（无 MQTT DISCONNECT 包），5s 后重连，无限循环。蓝灯呈 ~1s 慢闪（= WiFi OK 但 MQTT 不在线）。平台侧设备显示已激活但最近在线时间不断刷新。曾误判为：物模型未发布、平台设备调试器互踢、路由器拦截 MQTT 长连接。

### 🧠 根本原因分析 (Root Cause) —— 两个 bug 叠加
1. **`buildTopics()` 定义了但从未在 `begin()` 里调用**（主因）：三个主题 String 全为空串。PubSubClient 对空主题发 SUBSCRIBE 时构造出**非法 MQTT 包**，OneNET 服务器直接断 TCP——所以 CONNACK 永远成功、随后的操作永远被 RST。
2. **主题名本身也写错**：用了 `thing/property/up` / `thing/property/down` / `thing/property/set_reply`，而 OneNET 新版物模型（OneJSON）官方主题是：
   - 属性上报：`$sys/{pid}/{dn}/thing/property/post`
   - 属性设置：`$sys/{pid}/{dn}/thing/property/set`
   - 设置应答：`$sys/{pid}/{dn}/thing/property/set/reply`
3. **为什么症状极具误导性**：鉴权完全正确 → CONNACK 成功 → 看起来"连上了"；而 session 恒定 50~80ms（不是随机抖动）说明是**服务端策略性关闭**，不是网络问题。这两个特征组合应第一时间怀疑"连上后发的第一个包非法"。

### 🛠️ 解决方案 (Solution)
1. `begin()` 里补上 `buildTopics()` 调用（主题串必须在任何 publish/subscribe 前生成）。
2. 三个主题名改为 `post` / `set` / `set/reply`。
3. 排障期留下的诊断代码保留入库（都是编译期开关，生产无开销）：
   - `MQTT LOST:` 日志：掉线瞬间打会话时长 + PubSubClient state + TCP 存活标志 + 残留字节 hex（`E0 00` = 服务器主动 DISCONNECT，无残留 = RST 硬断）
   - `MQTT_SUBSCRIBE_ENABLE`（config.h）：订阅开关，切分"订阅触发断链"类问题
   - `MQTT_TEST_BROKER_ENABLE`（config.h）：连 broker.emqx.io 公共 broker 做网络路径对照，**正常联机必须为 0**

### ✅ 验证结果
改正后连接稳定（mqtt=1 持续），平台设备在线状态稳定，不再出现 MQTT LOST。

### 📌 踩坑预警
- **"CONNACK 成功 + 恒定短命（几十 ms）+ 无 DISCONNECT 包"** = 连上后发的第一个包非法（空主题/错主题/非法 QoS），服务器按协议违规直接 RST。别去查网络和互踢。
- **OneNET 新版物模型主题是 post/set/set_reply**，旧版 MQTT 2.0 才是 up/down。网上大量老教程抄的是旧版，照抄必踩。
- **定义了却忘了调用的初始化函数**是 C++ 类封装的经典坑（构建主题串、算 token 这类"一次性准备"），begin() 里必须逐个确认。
- 订阅/发布前先确认主题串非空——PubSubClient 不会帮你校验，空串会静默发出非法包。

---

## [2026-12-10] 通信 - CAN 双机验证：五层故障定位（收发器 standby / 虚焊 / 供电 / 丝印语义 / 模块损坏）

### 🔍 问题现象
CAN 双机互通（GD32F303 网关 + STM32F103C8T6 对端，板载 SN65HVD230 + 外接 VP230 模块）全程失败：GD32 心跳全部 tx timeout，F103 收不到任何帧；`tec` 一路涨到 bus-off；两节点互相拖进 bus-off 死循环（TEC 0→248→清零→REC 0→115 循环，LEC=5 位显性错误恒定）。

### 🧠 根本原因分析 (Root Cause) —— 五层叠加，逐层剥离
1. **GD32 板载收发器 Rs 进 standby**（主因①）：板上 Rs(pin8) 经一颗 0Ω 电阻接"模拟地"单点，实测 Rs=1.37V（既非 GND 也非 VCC）——0Ω 虚焊/AGND 链路断，Rs 悬空被漏电流抬进 **standby 区（驱动器+接收器全关）**。表现：D=0V 显性指令到位但总线恒隐性（H=L=2.25V）、R 恒 3.3V、强注差分 R 也不跟随——与"芯片损坏"表现几乎一模一样，曾一度误判芯片报废。
2. **SWD 烧录链路不稳**（排障干扰源）：`Target DLL has been cancelled / Internal DLL Error` 时好时坏，多次导致"以为烧了新固件实际没烧"、擦除成功编程失败芯片被擦空。靠 hex 时间戳 + 启动日志特征（有无 `[measure]`）才识别出版本不符。
3. **F103 侧观测盲区**：OLED 只能看瞬间快照，定位不了错误风暴的节奏。补 USART1(PA9) 日志后，TEC/REC/LEC/TSR 连续曲线立刻暴露"互相 bus-off"模式。
4. **F103 供电不稳**（主因②）：30 秒内 `[F103] CAN node boot` 打印 5 次 = 欠压复位循环，CAN 状态机不断被重置。换稳定 5V 电源后消失。
5. **F103 外接 VP230 模块收发器 R 输出级损坏**（主因③，最终卡点）：总线隐性时模块 R(pin4) 输出恒 0.4V（应输出高）——R 恒低把 F103 的 PA11 钉死在显性：发隐性位读回显性（LEC=5）→ 首帧即错无限重传 → RX 恒显性永远解不出帧。GD32 静默实验（心跳降到 60s/帧）证实错误循环与对端无关，纯模块问题。购买链接评论区确认该批次芯片有质量问题。

### 🛠️ 解决方案 (Solution)
1. **GD32 Rs 飞线直接接地**（高速模式），显性/隐性实测：H 3.3V/L 0V/R 0V ↔ H=L=2.23V/R=3.3V，收发器全功能恢复。永久修复待办：补焊 0Ω→模拟地断点后撤飞线。
2. **增加"强制显性/隐性测量模式"**（`APP_CAN_MEASURE_BOOT`，上电 PA12 切 GPIO 各保持 8s）：万用表配合一次定位收发器四点（D/R/H/L）状态，本次排障核心工具，已入库 `CAN_TransceiverMeasureHold()`。
3. **F103 增加 USART1 日志**（PA9, 115200）：每秒打印 `hb tx= rx= err= TEC= REC= LEC= TSR=`，收帧打印 ID。**排障利器**，正式版可按需保留。
4. F103 心跳/回发逻辑修复：回环模式下禁止回发（回发帧被自己再收 → 0x102 无限乒乓 → 主循环卡死、OLED 冻结——已加 `CAN_SELFTEST_LOOPBACK` 开关隔离）。
5. 调试寄存器快照上 OLED（BTR 模式位/LEC/TEC/FIFO0 待读数）。
6. **暂停双机验证**，等新 VP230 模块到货替换损坏模块（GD32 板载已验证健康，F103 控制器回环 PASS + 时钟 72MHz 确认，换模块后预期直接互通）。

### ✅ 已验证结论（截至暂停）
- GD32 板载收发器：飞线后显性驱动 3.3V/0V 正常，selftest 链路成立
- GD32 BTR=0x00180009（12tq/PSC=9 → APB1 实为 54MHz，500kbps 精确）→ **待实板确认：系统时钟疑似 108MHz 而非标注的 120MHz**（PSC=9 反推，若属实影响所有时钟相关配置的认知）
- F103：回环 PASS（B1/L0/T000）、SystemCoreClock=72MHz、心跳代码健康
- F103→GD32 物理方向曾通（F103 回环期间 GD32 收到 6 帧）
- GD32 正常模式对静默总线行为健康（断开模块时端子 H=L=2.2V 隐性标准）

### 📌 踝坑预警
- **SN65HVD230 的 Rs 引脚悬空 = 随机电平**：1.37V 就够进 standby，症状与芯片死亡完全同貌。**判别法**：Rs 飞线直连 GND 复测——驱动器立刻复活即 standby，不动才是芯片坏。
- **"芯片损坏"误判教训**：下结论前必须穷尽"供电/GND/模式脚/输入通路"四项，standby 与损坏的区分只差一根飞线。
- **CAN 模块丝印 TXD/RXD 无统一语义**（与 RS485 A/B 同坑）：TXD 可能是收发器 R 输出也可能是 D 输入。**对调实验 30 秒即可验明**。
- **Blue Pill 的 PA11=USB D-**：USB 线插着时主机侧 15k 下拉会干扰 PA11 电平，CAN 排障时注意这个隐含负载。
- **两节点无 ACK 时互相拖 bus-off**：诊断时先让一端彻底静默（心跳降到 60s/帧）再观察另一端，否则双方错误风暴互相淹没，所有测量都是噪声。
- **SWD 时好时坏时必须核对固件版本**：擦除成功+编程失败=芯片已擦空；"烧录了但行为没变"先查 hex 时间戳和启动日志特征。
- **RTOS 任务里读 ESR/TSR 寄存器做连续日志**，比 OLED 快照有效得多——LEC（最后错误码）是 CAN 排障第一入口。

---

## [2026-12-03] 通信 - RS485 换模块复测：A/B 极性反转 + 裸 MAX3485 模块 EN 方向控制 + Modbus 优先级

### 🔍 问题现象
换"USB-TTL + 裸 MAX3485 模块"做主站后，板子完全收不到请求；调换 A/B 后板子能收帧了，但主站收不到板子响应；再后来出现间歇性丢帧（有时只收到半帧、有时整帧无响应）。

### 🧠 根本原因分析 (Root Cause) —— 三层叠加
1. **A/B 极性接反**：板子周期性发 `RS485TX OK` 时主站收到乱码 `AB 75 F6 95 57 4F BF 61 69 E5 EB FF`。用"整帧位流取反 + 标准 UART 解码"模拟，得到 `95 75 8F 95 57 4F BF 61 69 E5 EB`，从第 4 字节起完全吻合 → 确认是**整帧位流反相**，不是波特率问题。RS485 的 A/B 没有统一命名，模块与板子标法相反很常见。
2. **裸 MAX3485 模块只有一个合并 EN 脚（DE//RE）**：EN 常高时模块"只发不收"，板子发响应时模块驱动器仍并挂在总线上（双驱动抢总线），主站自然收不到；USB-TTL 也没有 RTS 可用来控制方向。
3. **Modbus 任务优先级过低**：任务优先级 5 低于 OLED 刷新(4)。9600 下 13 字节响应要 13.5ms，而 OLED 每秒刷新一次约 200ms 会抢占 → 响应帧在中间断流，主站判帧失败。115200 时帧长仅 1.1ms，所以以前没暴露。

### 🛠️ 解决方案 (Solution)
1. 对调 A/B；板子主站联调脚本的预期帧必须带 CRC（异常帧是 5 字节：`01 83 02 C0 F1`）。
2. 用板子空闲 GPIO **PA4 反相驱动模块 EN**：`RS485_SendBuf` 里发送前拉低（主站切接收）、发完拉高（主站可发送）。宏 `BSP_RS485_MASTER_EN_ENABLE`（board_config.h），正式产品接标准主站时置 0。
3. `APP_MODBUS_TASK_PRIO` 5 → **3**（高于 OLED 4）。
4. 固件侧保留的 RS485 诊断：初始化打印 `DE(PB1 OCTL)` 与 `RX(PA3)` 电平；SYSTEM 仍 4 空格/无 Tab。

### ✅ 验证结果（2026-12-03，A/B 总线 @9600）
读采集区（温度 30.2℃/光照 861，与传感器日志一致）、读控制区、写继电器 1/0 回显与读回、越界读 `83 02`、写传感器区 `86 02`、坏 CRC 静默——**全部 PASS**；连续 10 次读 **10/10**。

### 📌 踩坑预警
- **RS485 A/B 接反 ≠ 全乱码**：可能是整帧位流反相，用"位流取反模拟"可快速确认（本次 8 字节吻合）。
- **裸 MAX3485 模块的 EN 是 DE//RE 合并脚**：常高=只发不收且与从站响应抢总线；必须动态控制（MCU GPIO 反相驱动最稳）。
- **低波特率放大调度抖动**：通信任务优先级必须高于显示/慢速外设任务；9600 下 13.5ms 的帧经不起 200ms 刷屏抢占。
- **测试脚本预期值必须含 CRC**：Modbus 异常帧 = 地址 + 功能码|0x80 + 异常码 + CRC16。
- **打开 DAPLink 的 COM10 可能触发板子复位**：自动化脚本开头留 2s 启动等待。

---

## [2026-12-03] 通信 - CAN 验证：两套模式宏差点把 CAN 配成静默模式 + 收发器模拟通路自检 FAIL

### 🔍 问题现象
CAN 心跳（ID=0x100，1s 周期）全部发送超时；`CAN_Send` 等 TME 标志 10 万次不过。寄存器快照：`BT=0x00180009`（正常模式）、`CTL=0x00010068`（非初始化/非睡眠）、`ERR=0x50`（ERRN=5 位显性错误、TEC=0）、`STAT=0xE00`（RX 隐性）。内部回环自检 **PASS**（位时序/邮箱/过滤器全通），但"拉 PA12 显性 → 读 PA11"的收发器通路自检 **FAIL**（PA11 始终为 1）。

### 🧠 根本原因分析 (Root Cause)
1. **库宏双套命名陷阱（代码审查提前修掉）**：GD32F30x 标准库有两套"工作模式"宏，数值完全不同：
   - `can_working_mode_set()` 用 CTL 寄存器语义：`CAN_MODE_NORMAL`=0x02（旧宏）；
   - `can_init()` 的 `working_mode` 字段被直接写进 **BTR[31:30]**，必须用 `CAN_NORMAL_MODE`=0x00 / `CAN_LOOPBACK_MODE`=0x01 / `CAN_SILENT_MODE`=0x02。
   原驱动写的是 `CAN_MODE_NORMAL`(0x02) → BTR 的 SCMOD(bit31)=1 → **静默模式（只收不发）**。纯软件推演即可判定，烧板前已改。
2. **收发器模拟通路断开（实测 FAIL）**：把 PA12 切成普通 GPIO 手动拉显性，PA11（收发器 R 输出）不跟随 → "MCU TX→收发器→总线→R→MCU RX"链路不通。控制器回环 PASS 说明数字侧无问题，故障锁定在模拟前端。待查：SN65HVD230 供电/Rs 脚 standby/D/R 是否接反或虚焊/总线短路。

### 🛠️ 解决方案 (Solution)
1. `bsp_can.c` 的 `working_mode` 改 `CAN_NORMAL_MODE`；模式值统一由 `can_hw_config(baud, mode)` 传入，初始化日志打印 BTR/CTL 作为"模式证据"。
2. `CAN_Send` 超时后 `can_transmission_stop()` 撤销自动重发，避免无对端时 3 个邮箱被永久占满。
3. 新增两级自检（BSP 层，永久保留）：
   - `CAN_LoopbackTest()`：内部回环自发自收比对，验证控制器（无需总线对端）；
   - `CAN_TransceiverTest()`：PA12 切 GPIO 拉显性/隐性，读 PA11 是否跟随，验证模拟通路（无需仪器）；
   - `CAN_DumpRegs()`：一次打印 CTL/STAT/TSTAT/ERR/BT/RX 电平。
4. 新增 `APP/app_can.c/h`：启动自检 + 1s 心跳（ID=0x100，序号/温度/光照/继电器/蜂鸣器 + 0x5A 尾标）+ 20ms 轮询接收打印，数据取自 `g_sys_data` 快照。

### ✅ 验证结果（2026-12-03）
- 回环 selftest **PASS**：BTR=0x00180009（presc=10、BS1=9TQ、BS2=2TQ、500k、位30/31=00）。
- 收发器 selftest **FAIL**：`dominant->RX=1(exp0)`，模拟通路待硬件排查。
- 心跳 tx 超时、总线无显性、TEC=0 —— 与"TX 未真正上总线"吻合。

### 📌 踩坑预警
- **GD32 CAN 模式宏有两套**：`CAN_MODE_NORMAL`(0x02) 是 CTL 旧宏，`CAN_NORMAL_MODE`(0x00) 才是 BTR 值；写错直接变静默模式（能收不能发，且不产生错误计数）。
- **寄存器快照先证软件清白**：`BT/CTL/STAT/ERR` 四件套一打，模式、初始化态、错误码、TEC 全部可判读，比反复改代码快。
- **回环 PASS ≠ 能上总线**：回环只验证控制器内部；模拟前端必须单独测（本项目的"GPIO 手动拉显性读 RX"手法零仪器可测）。
- **TEC=0 + 发送不完成**：优先怀疑 TX 未真正上总线/静默模式，而不是"没有对端"（无对端时 TEC 会持续上涨）。

---

## [2026-12-03] 控制 - 继电器不吸合：五层故障叠加（跨电压域上拉 + 电阻焊错 + 光耦拓扑错误 + 虚焊）

### 🔍 问题现象
Modbus 0x06 写继电器全程日志正常（`write reg=0010 -> ctrl` → `[bsp.relay] RELAY on` → `[app.ctrl] relay ON`），寄存器快照 `PA15: MD=3 CNF=0 OCTL=1` 满分，但继电器完全无声；首次测量发现**静止时线圈就有 4.2V**（常吸合），后续修复后变成永不吸合。

### 🧠 根本原因分析 (Root Cause) —— 五层叠加
1. **跨电压域驱动 PNP**：Q2(S9012) 发射极接 `USB_IN_+5V`，但基极上拉 R36/R22 接在 3V3 轨 → 基极最高 3.3V < 4.3V 关断门槛 → **PNP 常通、线圈常吸合**（上电即吸，永远听不到动作声）。
2. **R21 电阻焊错**：设计 200Ω（LED 限流），实际焊成 **10K** → LED 电流仅 0.21mA，光耦副边推不动基极。后换 330Ω。
3. **光耦副边拓扑错误**：R24(1K) 接在 **pin3（发射极）** 与基极之间，而 pin4（集电极）只挂 R22 上拉 → 副边导通时**没有到 GND 的电流回路**，pin3 永远不会变低。正确应为：**pin3 接 GND，信号从 pin4 取**（共发射极接法）。
4. **R24 通路虚焊/开路**：基极实测 4.7V 纹丝不动，说明 pin3→R24→基极 这条路径实际没有电流。
5. **顺带修复**：SWD 虚焊（换 J-Link 也失败的真因），修复后可 Keil 一键 SWD 烧录，告别 BOOT0 串口 ISP 三步舞。

### 🛠️ 解决方案 (Solution)
1. R36/R22 上拉端从 3V3 轨飞线到 `USB_IN_+5V`（与发射极同轨）；
2. R21 换 330Ω；
3. **R24 靠光耦那端撬起，飞线到 pin4**；pin3 飞线到 GND —— 恢复标准高侧 PNP 光耦驱动；
4. 补焊虚焊点；
5. 驱动内新增 `RELAY_DumpRegs()` 寄存器快照诊断（MD/CNF/OCTL/AFIO_PCF0）。

最终电路（教科书拓扑）：
```
       5V            5V
        │             │
      R22 10K       R36 10K
        │             │
      pin4 ──R24 1K── 基极 ── Q2(S9012) ── 线圈 ── GND
        │
     副边(pin4→pin3)
        │
      pin3 ── GND
```
静止: pin4=5V → 基极=5V → PNP 截止；写1: 副边拉低 pin4=0.2V → 基极≈0.45V → PNP 饱和 → 吸合。

### ✅ 验证结果
Modbus 0x06 写1/写0 循环 5 次全部回显正确，**继电器吸合/回位声清晰可闻**。上行读 + 下行控制双向业务闭环。

### 📌 踩坑预警
- **跨电压域驱动 PNP 高侧开关，基极上拉必须接发射极同轨**（常用 3.3V 逻辑控 5V 负载时的头号坑）。
- **光耦副边取信号必须从集电极(pin4)，发射极(pin3)必须接地**——"发射极输出低电平"只在有到地回路的共发射极拓扑成立；发射极悬空/接高阻时副边根本流不动电流。
- **判断"某节点能否变低"的方法：问电流从哪来、回哪去**，回路不通就是死节点。
- **万用表蜂鸣档测通会骗人**：通过半导体结（E-B 结、ESD 二极管）也能"响"，静态通断 ≠ 动态可用（SWD 虚焊、TM1650 虚焊、R24 开路三次都是这个坑）。
- **"寄存器正确 + 引脚无电平" = 物理层断点**：加寄存器快照（GPIO_CTL/OCTL、AFIO_PCF0）先证软件清白，再查硬件，至少省一半时间。
- **焊错电阻看丝印**：`201`=200Ω、`103`=10K、`331`=330Ω，焊接前对一遍 BOM。

---

## [2026-12-01] 显示 - TM1650 数码管全灭：三重根因（无上拉开漏 + ACK 推挽对抗 + 虚焊）

### 🔍 问题现象
数码管全灭（OLED 正常）。GRID 全扫描诊断（4 组 GRID 全写 0xFF）后：改推挽输出后**亮了但字形错**——写 0xFF 显示出 0xFD 的字形（`6.6.6.6.`，缺 b 段），且 OLED NACK 计数 00000（假象，对抗导致读数失真）。用户重焊后全亮 `8.8.8.8.`。

### 🧠 根本原因分析 (Root Cause) —— 三层叠加
1. **SCL/SDA 无上拉电阻 + 开漏输出**：开漏写 1 = 释放总线，无上拉时该位浮空 → 数据里所有"1"位失效 → TM1650 收到的字节全错 → 全灭。**对照证据**：OLED 软件同是开漏 I2C 却正常——OLED 模块自带 4.7K 上拉，自画 PCB 的 TM1650 总线没画上拉。
2. **ACK 期间推挽对抗**：改推挽后，第 9 时钟主机 SDA 强推高 vs TM1650 拉低应答 = 总线短路对抗 → 恢复时序被污染 → **紧随 ACK 的数据字节采样错位**（0xFF 被收成 0xFD，bit1 丢失）。TM1650 的命令+数据是同一 START 内双字节连续传输，数据字节正好紧挨 ACK，必中。
3. **虚焊**：用户重焊相关焊点后全亮——焊接缺陷是第三层。

### 🛠️ 解决方案 (Solution)
1. SCL/SDA 改 **GPIO_MODE_OUT_PP 推挽**（TM1650 单主机总线合法，代价是 ACK 读数失真，可忽略）；
2. **ACK 读取期间 SDA 临时切浮空输入**（消除对抗），读完切回推挽；`read_byte` 同样处理；
3. 用户重焊虚焊点；
4. **实测确认数码管是 4 位**（GRID1~4 全接），`BSP_TM1650_DIGIT_NUM` 2→4，`ShowNum` 范围扩到 ±9999；
5. 诊断资产保留：`TM1650_DiagAllGrids()`（GRID 全扫描）+ `TM1650_GetNackCnt()`（NACK 计数）。

### 📌 踩坑预警
- **自画 PCB 的总线必须画上拉**——I2C/类 I2C 开漏输出没有上拉就是灾难；临时救急可用推挽（限单主机）。
- **软件 I2C 推挽模式的 ACK 读取必须切输入**，否则对抗污染下一字节——症状特征：**"第 2 字节起数据错位、第 1 字节正常"**。
- **GRID 全扫描诊断法**：4 组显示寄存器全写全亮段码，哪位亮即物理位置——不用猜丝印，让硬件自己开口。
- **NACK 计数器是软件 I2C 的必备诊断资产**：100% NACK = 接线/时序层问题；部分 NACK = 数据位问题。
- **"静态通断合格 + 显示错位"组合 = 虚焊嫌疑大**——万用表静态测试抓不住虚焊，要怀疑焊点本身。
- 排障利器：把诊断计数**显示到 OLED**——调试口被占用/不在手边时零交互可见。

---

## [2026-12-01] 架构 - 0x06 写单寄存器上线：下行控制链路端到端验证通过

### 🔍 问题背景
0x03 上行读数打通后，按路线图实现下行控制：主站远程写继电器/蜂鸣器。约束：协议层不直接碰硬件，所有指令经 `g_sys_data.ctrl` 中转。

### 🧠 方案要点 (Design)
1. **执行链路分层**：`app_modbus(0x06 校验+写入) → g_sys_data.ctrl(加锁) → app_ctrl(100ms 轮询, 变化才执行) → RELAY/BEEP BSP`——协议与执行彻底解耦，换协议（CAN/MQTT）时控制端零改动。
2. **寄存器映射分区**：0x0000~0x0003 采集区（只读语义，写入回例外 0x02）、0x0010/0x0011 控制区（读写）、0x0004~0x000F 空洞固定读 0。读写分区防止主站误写传感器区。
3. **0x06 响应规范**：正常响应 = 请求原样回显（Modbus 标准）；取锁失败不回显（让主站超时重发）。
4. **控制状态可回读**：0x03 支持 0x0010/0x0011 读回，主站写入后可验证生效。

### ✅ 端到端验证（TTL 直连 @115200，蜂鸣器因室内调试跳过）
| 用例 | 结果 |
|---|---|
| 写继电器=1 → 原样回显 | ✅ |
| 读回 0x0010 = 0x0001 | ✅ |
| 写继电器=0 → 回显 + 读回 0x0000 | ✅ |
| 写传感器区 0x0000 → 例外 `01 86 02` | ✅ |

日志逐层印证：`write reg=0010 -> ctrl` → `[bsp.relay] RELAY on` → `[app.ctrl] relay ON`——**上行+下行双向业务闭环完成**。

### 📌 踩坑预警
- **OLED 突然黑屏先查接线**：本次挪线碰松 OLED 连接导致黑屏，程序实际正常运行（按键/LED 有反应即为系统活着的判据）——别急着怀疑代码。
- **继电器极性待实测**：日志只证明指令到达 BSP，实际吸合状态需继电器接 5V 后人工确认；写 1 反而断开则改 `bsp_relay.c` 电平宏。
- **多串口设备时端口会漂**：CH340 换 USB 口后 COM13→COM14，测试脚本别写死端口号。
- **串口助手占用端口会挡自动化测试**（PermissionError 13）——跑脚本前关掉所有串口工具。

---

## [2026-11-29] 架构 - Modbus RTU 从机上线：判帧+CRC+0x03 读端到端验证通过

### 🔍 问题背景
TTL 直连链路验证通过后，按既定路线进入 Modbus RTU。约束：判帧不用硬件定时器（用户要求）、数据一律经 `g_sys_data` 中转、APP 层禁依赖底层库。

### 🧠 方案要点 (Root Cause / Design)
1. **时间戳判帧**：轮询 `UART_ReadPacket()`（5ms）+ `rt_tick_get()` 静默判定（T35 取 3ms）。**结算必须放在取包之前**——若先取包后结算，帧间隔小于轮询周期时新帧会混入旧帧缓冲（时序推演后修正的关键点）。可分辨帧间隔下限 = 轮询周期 + T35 ≈ 8ms（Modbus 工具典型帧间隔 20ms+，满足）。
2. **回显任务升级为 Modbus 任务**：`app_comm.c/h` 删除，`app_modbus.c/h` 接管 UART_ReadPacket 消费者身份（单消费者结构禁止两个任务并存）。
3. **统计口径**：OLED 帧计数只统计 CRC+地址双通过的**有效帧**，坏帧不打进显示口径。

### 🛠️ 实现 (Solution)
- `APP/app_modbus.c/h`：判帧状态机 + CRC16(0xA001) + 功能码分发。
- **0x03 读保持寄存器**：数据取自 `App_DataGetSnapshot()`（互斥锁快照），寄存器映射 0x0000=温度(0.1℃)/0x0001=光照/0x0002=按键/0x0003=触摸；非法地址/数量回例外帧 `addr|0x80 + 0x02`。
- 响应经 `RS485_SendBuf()` 自动追加 CRC（低字节在前）。
- 0x06 写单寄存器骨架已留（下一步：电机/继电器指令写入 `g_sys_data.ctrl`）。

### ✅ 端到端验证（TTL 直连 @115200）
| 用例 | 请求 | 响应 | 判定 |
|---|---|---|---|
| 合法读 4 寄存器 | `01 03 00 00 00 04 44 09` | `01 03 08 01 04 03 69 00 00 00 00 4D E1` | ✅ 温度 260=26.0℃、光照 873，与传感器实测吻合 |
| 越界读 qty=8 | `01 03 00 00 00 08` | `01 83 02 C0 F1` | ✅ 例外帧正确 |
| 坏 CRC | ...`00` | 无响应 | ✅ 正确丢弃 |

响应 CRC 与标准实现逐位一致（低字节在前约定正确）。**"底层采集 → g_sys_data → 协议响应"数据链路正式打通**。

### 📌 踩坑预警
- **判帧结算顺序**：先结算后取包。颠倒则主机帧间隔 < 轮询周期时帧 1 被当"中断帧"丢弃。
- **轮询判帧的帧间隔下限**：≈ 轮询周期 + T35。Modbus 主机帧间隔典型 20ms+ 安全；自研主站时保证 ≥10ms。
- **单消费者铁律**：UART_ReadPacket 只允许一个任务读，回显任务与 Modbus 任务不能并存。
- **无调试口时的自动判定**：TTL 直连占用 DAPLink UART 后日志不可见，靠"响应帧内容正确性"做端到端判定——测试用例设计要让每条都有可观察的响应（含例外帧）。

---

## [2026-11-28] 通信 - RS485 乱码根因确认：USB-RS485 模块自动方向缺陷，TTL 直连方案闭环

### 🔍 问题现象
数字链路 selftest PASS 后，PC 经 USB-RS485 发数据：`0x55` 每次正确，`0x01/02/03/04/AA` 全部乱码（如 `01→7F`），回显二次变形；波特率 9600↔115200 乱码模式一字不差；同一字节在不同上下文映射不同（03 两次结果不同）。

### 🧠 根本原因分析 (Root Cause)
1. **USB-RS485 模块的"自动方向"按位跳变间隔超时**：约 2 位无电平跳变即提前释放总线驱动器。`0x55` 每 1 位翻转（永不触发）永远正确；含长 0 段的字节（Modbus 必有：地址 0x00、CRC 低位）必然变形。
2. **总线无失效保护偏置电阻**：模块释放后总线浮空，板子 RO 读漂移电平。`PA3 idle=0` 与上电 `0x00` 毛刺同源（浮空漂移，非故障）。
3. **与波特率无关**（按位计数而非按微秒）：9600/115200 乱码模式完全一致，排除了软件与采样时序的全部嫌疑。
4. 对照实验铁证：`55→55 ✅ / AA→乱 / 01→乱`，连续同电平位数越多越乱。

### 🛠️ 解决方案 (Solution)
1. **治本**：更换带失效保护偏置（A/B 上拉/下拉电阻可见）或手动 DE 控制的模块。
2. **治标先行（已落地）**：TTL 直连旁路——
   - `board_config.h` 新增 `BSP_RS485_TTL_BYPASS` 开关（1=旁路）；
   - `bsp_rs485.c`：DE 常高（板载芯片发送态 → RO 高阻让出 PA3）、`SendBuf/RecvBuf` 跳过 DE 切换；
   - DAPLink 的 UART（本身即 USB-TTL）直连 PA3/PA2；
   - 四组测试（55/AA/01 02 03 04/递增长 0 段序列）**全部原样回显，链路闭环**。
3. 旁路模式回退：宏置 0 即恢复真实 RS485 半双工，零代码改动。

*代码/配置片段：*
```c
/* board_config.h —— TTL 旁路开关 */
#define BSP_RS485_TTL_BYPASS    1

/* bsp_rs485.c —— DE 常高让 RO 高阻，发送不切回接收 */
#define RS485_DE_LEAVE()    RS485_DE_TX()   /* BYPASS: 保持发送态 */
```

### 📌 踩坑预警
- **三联征快速定位法**："字节计数正确但内容乱" + "55 正确其他乱" + "改波特率无效" = 自动方向模块缺陷，10 分钟定位，不要在板子/软件上浪费时间。
- **自动方向模块发不了 Modbus**：地址 0x00、CRC 必含长 0 段。买模块避开"超小体积、无外围元件"款。
- **偏置电阻救不了字节中间的释放**：偏置只能稳定 stop 位后的空闲电平，驱动器在字节中间释放仍会把剩余数据位漂成伪 1——别试图用偏置电阻修这种模块。
- **TTL 旁路的 RO 释放手法**：DE 常高（发送态 → RO 高阻）比断开芯片供电优雅，且随时可宏回退。
- **SWD Communication Failure 待查**：DAPLink USB 层正常但握手失败，怀疑 CAN 收发器 R 脚 PCB 走线在 PA13（=SWDIO）干扰，实板确认后飞线。
- **串口 ISP 存档**：`python -m stm32loader -p COM10 -b 115200 -a 0x08000000 -E -w -v Output\GD32F303.bin`；Keil hex 需先 `intelhex.tobinfile` 转 bin；UV4 `-r` 命令行编译返回码 1=有警告属正常。

---

## [2026-11-27] 通信 - RS485 接收链路 DMA 通道映射错误（USART1_RX 实为 DMA0 CH5）

### 🔍 问题现象
上板验证回显任务：PC 经 USB-RS485 发字节，板子 `UART_ReadPacket()` 永远取不到数据，OLED 计数 `485:0000B000000` 纹丝不动；PA2-PA3 杜邦线短接、A/B 对调、共地全部无效。寄存器快照显示 DMA CNT=128 从未递减，但 USART `CTL0/CTL2/DENR` 配置全部正确。

### 🧠 根本原因分析 (Root Cause)
1. **主因：DMA 通道映射错误**。配置时照搬 STM32F103 参考手册（USART2_RX→DMA1 CH6），把 GD32 USART1_RX 配到 DMA0 CH6。但 GD32F303 的 USART1_RX DMA 请求**实测在 DMA0 CH5**——三级自检中 C 级临时把 DMA 配到 CH5，CNT 立刻从 128 递减到 120（恰好 8 字节），而 CH6 纹丝不动。数据实际到达了 USART 接收器（IDLE 中断触发证明线路有活动），只是 DMA 请求发给了错误通道，无人响应。
2. **次因 1：`uart_dma_restart()` 未复位内存地址**。普通模式 DMA 搬运时 CHxMADDR 自增且计数到 0 后不回卷，只重设 CNT 不复位 MADDR，第二帧会从缓冲中间写入并最终越界踩内存。
3. **次因 2：HDEN 半双工首次环回首字节接收时钟未同步**，实测 0x55 收成 0xD5（MSB 偏差），影响自检判定。

### 🛠️ 解决方案 (Solution)
1. `board_config.h`：`BSP_UART_DMA_CHANNEL` 由 `DMA_CH6` 改为 `DMA_CH5`，注释记录实测依据。
2. 新增三级自检 `UARTDma_SelfTest()`：A 级禁 DMA 用 CPU 边发边收（RDATA 是单字节缓冲，必须边发边收，事后读只剩最后 1 字节+ORE）；B 级 DMA 宏通道环回；C 级临时换对照通道鉴别映射，结束后自动恢复宏通道。
3. 各级发送 pattern 前先发 1 字节 0x00 预热并丢弃，消除首字节时钟同步偏差。
4. `uart_dma_restart()` 增加 `dma_memory_address_config()` 复位 MADDR。
5. 新增 `UARTDma_DumpRegs()` 寄存器快照，一次打印区分"引脚无数据"（CNT 不减）与"DMA 搬了但 IDLE 没触发"。

*代码/配置片段：*
```c
/* board_config.h —— 以实测为准 */
#define BSP_UART_DMA_CHANNEL        DMA_CH5     /* 实测: CH5 计数递减, CH6 无响应 */

/* bsp_uart_dma.c —— 重启必须同时复位地址 */
dma_channel_disable(BSP_UART_DMA_PERIPH, channel);
dma_memory_address_config(BSP_UART_DMA_PERIPH, channel, (uint32_t)uart_dma_buf);
dma_transfer_number_config(BSP_UART_DMA_PERIPH, channel, BSP_UART_DMA_BUF_SIZE);
dma_channel_enable(BSP_UART_DMA_PERIPH, channel);
```

### 📌 踩坑预警
- **GD32 与 STM32 的 DMA 请求映射存在差异，不能照搬 STM32 手册**。GD32F303 的 USART1_RX 在 DMA0 CH5 而非 CH6。遇到"寄存器全对但 DMA 不搬数据"，用"换通道试"法 10 分钟即可鉴别。
- **DMA 普通模式重启必须同时复位 CHxMADDR 和 CNT**，且两者都必须在通道 disable 状态下写，通道开着时写会被硬件忽略。
- **HDEN 半双工环回首字节时钟未同步**（MSB 偏差），环回测试前先发预热字节；正常全双工通信每字节独立 start 同步，无此问题。
- **RDATA 是单字节缓冲**：CPU 轮询接收必须边发边收；发完再读只能拿到最后 1 字节，且 ORE 已置位。
- 诊断中间还发现 `PA3 idle=0`（RS485 芯片 RO 空闲应输出高电平）——独立的硬件疑点，数字链路打通后若外部仍收不到，优先查芯片 VCC 实测电压与丝印型号。

---

## [2026-11-06] 编译验证 - 新增数据中心与 DMA 串口框架后首次 Rebuild 通过

### 🔍 问题现象
新增 `BSP/bsp_uart_dma.c`、`APP/app_data.c`，并在 `rtconfig.h` 打开 `RT_USING_MUTEX` 后执行 Rebuild。结果 `0 Error(s), 1 Warning(s)`：Code=24068 / RO-data=9048 / RW-data=84 / ZI-data=21372。

### 🧠 根本原因分析 (Root Cause)
唯一警告来自 `RT_Thread_demo.c(157)`：`OLED_ShowString(0, 0, "GD32F303+RTT", 16, 1)` 把 `char*` 传给形参 `u8*`（即 `unsigned char*`），触发 `-Wpointer-sign`。这是类型符号差异，**不影响运行**：OLED 字模查表按字节读取，不做符号扩展。
真正需要盯的是 RAM：RW-data + ZI-data ≈ 21KB，芯片 48KB(0x0C000)，余量约 27KB（含堆与后续新增线程栈）。

### 🛠️ 解决方案 (Solution)
1. 警告保留不改：`u8*` 是历史驱动签名（用户明确要求不动 OLED 驱动），改调用处反而破坏约定；若要消除，在调用处加一次强制转换即可。
2. 建立 RAM 基线：后续引入 cJSON + paho-mqtt + EasyFlash 前先核对余量；新增线程栈一律用静态数组，不依赖堆。

*代码/配置片段：*
```c
/* 可选: 消除 -Wpointer-sign 警告(不改 OLED 驱动) */
OLED_ShowString(0, 0, (u8 *)"GD32F303+RTT", 16, 1);
```

### 📌 踩坑预警
- **必须 Rebuild 而不是 Build**：新增 `.c` 到 uvprojx、改 `rtconfig.h` 后，增量编译可能沿用旧对象文件，出现“改了却没生效”。
- `RT_USING_MUTEX` 若被关掉，`app_data.c` 的 `rt_mutex_*` 会变成未定义符号，**错误只在链接期暴露**，容易误判成 BSP 代码问题。
- **编译通过 ≠ 功能验证**：本框架尚未上板，DMA 通道映射、IDLE 清标志、环形缓冲满丢包策略均需实板确认。

---

## [2026-11-05] 架构 - 物联网网关数据中心 + 串口 DMA/IDLE 接收框架

### 🔍 问题现象
项目方向正式确定为「工业物联网网关」。原代码是单文件示例：各驱动自己 `rt_kprintf` 打印数据，业务层直接操作 GPIO，没有统一的数据出口；串口接收只有轮询 RBNE，长报文/多帧场景丢字节、CPU 空转。

### 🧠 根本原因分析 (Root Cause)
1. **缺数据中心抽象**：Modbus/CAN/MQTT 解析后无处存放，显示与上报各自采集，协议层与业务层耦合。
2. **轮询接收的固有缺陷**：CPU 持续查询 RBNE；帧边界靠软件超时判断，波特率一高就来不及取数，溢出丢字节。
3. 若把搬数据放进普通中断会拉长中断时间，影响 DS18B20 等严格时序驱动。

### 🛠️ 解决方案 (Solution)
1. 新增 `APP/app_data.h` / `app_data.c`：定义全局 `g_sys_data`（设备状态 / 控制指令 / 系统信息 + version），互斥锁保护，提供 `App_DataLock/Unlock/GetSnapshot/MarkChanged`。采集任务写入、显示与上报读取 —— 协议与业务彻底解耦。
2. 新增 `BSP/bsp_uart_dma.h` / `bsp_uart_dma.c`：DMA 自动搬运 → IDLE 空闲中断 → 512 字节静态环形缓冲 → `UART_ReadPacket()` 非阻塞取包。ISR 只做「搬运 + 重启 DMA」，不含任何阻塞 API。
3. `rtconfig.h` 打开 `RT_USING_MUTEX`（Nano 默认关闭，数据中心加锁必需）。
4. 采集/按键任务已接入数据中心，形成「采集 → 数据中心 → 上层」闭环。

*代码/配置片段：*
```c
/* 数据中心: 采集任务加锁写入 */
if (App_DataLock() == RET_OK) {
    g_sys_data.status.temperature = temp;
    g_sys_data.status.status_tick = rt_tick_get();
    App_DataMarkChanged();
    App_DataUnlock();
}

/* IDLE 中断: 搬数据 + 重启 DMA(普通模式) */
received = BSP_UART_DMA_BUF_SIZE - dma_transfer_number_get(...);
uart_ring_push(uart_dma_buf, received);
uart_dma_restart();
```

### 📌 踩坑预警
- DMA 通道是**硬件固定映射**：USART1_RX → DMA0 CH6（换 USART0 用 CH5、USART2 用 CH3）。
- 本驱动**接管 USART1 接收**，不可与 `bsp_rs485.c` 的 `RS485_RecvBuf()` 同时使用；如需保留 RS485 轮询，把 `BSP_UART_DMA_USART` 改为 USART2。
- DMA 普通模式跑满 128 字节即停止且**不会再产生 IDLE**；连续大流量场景需再加 DMA 传输完成中断或加大 `BSP_UART_DMA_BUF_SIZE`。
- 环形缓冲为单生产者(ISR)/单消费者(线程)无锁结构，**不要新增第二个写者**，否则会破坏读写索引一致性。

---

## [2026-11-05] OLED - 显示数字刷新周期不是 1s（实测约 0.8s）

### 🔍 问题现象
OLED 显示运行秒数，肉眼观察刷新周期约 0.8s，不是预期的 1s。

### 🧠 根本原因分析 (Root Cause)
两处叠加：
1. `Task4` 里写的是 `rt_thread_mdelay(500)` —— 周期本来就是 0.5s。
2. `OLED_Refresh()` 走软件 I2C 全屏刷 1152 字节，实测约 **200ms**。实际循环周期 ≈ 500 + 200 = 700ms。
3. 显示值是 `rt_tick_get()/1000`（整秒截断），秒数在这个 700ms 周期里跳变不规律，视觉上就成了「约 0.8s」。

### 🛠️ 解决方案 (Solution)
改为「按系统秒对齐、只在秒变化时刷新」：50ms 轮询 `rt_tick_get()/1000`，变化才刷屏。刷新耗时不再累积进周期。同时补一次 `OLED_Refresh()` 让首屏标题立即显示。

*代码/配置片段：*
```c
now_sec = rt_tick_get() / 1000;
if (now_sec != last_sec) {
    last_sec = now_sec;
    OLED_ShowNum(0, 24, now_sec, 5, 16, 1);
    OLED_Refresh();
}
rt_thread_mdelay(50);
```

### 📌 备注
软件 I2C 全屏刷新 200ms 是固有开销。若要更流畅：只刷发生变化的页（数字区仅占 2~3 页，可降到 ~20ms），或把 `IIC_delay` 从 5µs 降到 1µs（SSD1306 上限 400kHz，提速前需确认波形）。

---

## [2026-11-05] 编译 - bsp_touch.c 报 `use of undeclared identifier 'NULL'`

### 🔍 问题现象
Keil AC6 编译报错：
```
../../BSP/bsp_touch.c(24): error: use of undeclared identifier 'NULL'
```

### 🧠 根本原因分析 (Root Cause)
`bsp_common.h` 只包含了 `<stdint.h>`，而 `NULL` 定义在 `<stddef.h>`。`bsp_key.c` / `bsp_light.c` 因间接包含了其他定义 `NULL` 的头文件而侥幸通过，`bsp_touch.c` 没有。

### 🛠️ 解决方案 (Solution)
在 BSP 公共头统一补齐标准库依赖，一次解决所有 `.c` 的同类问题：
```c
#include <stdint.h>
#include <stddef.h>     /* NULL */
#include <rtthread.h>
```

---

## [2026-11-05] 架构 - 按《项目设计规范》重构 BSP / APP 分层

### 🔍 问题现象
原工程驱动堆在 `Drivers/Hardware`、业务堆在 `Drivers/APP`，引脚宏无统一前缀，驱动无统一返回值，日志全是裸 `rt_kprintf`，与《Trae 项目开发规范》不符，无法支撑业务方向切换与 F470 迁移。

### 🧠 根本原因分析 (Root Cause)
历史代码按「能跑通」组织：引脚字面量散落在各驱动、返回值 0/1/字节数混杂、无分层约束，导致换板/换芯片成本高。

### 🛠️ 解决方案 (Solution)
1. 新建 `BSP/` 与 `APP/` 目录，驱动全部改名 `bsp_xxx.c` 并迁入；`Drivers/Hardware`、`Drivers/APP`、`User/led.c`、`Drivers/SYSTEM/usart` 全部删除。
2. `BSP/board_config.h` 成为唯一引脚入口，所有宏改 `BSP_` 前缀。
3. 新增 `BSP/bsp_common.h`：统一 `ret_code_t` + 轻量 `LOG_D/I/W/E`（Nano 无 ulog，自实现并支持编译期等级裁剪）。
4. 所有 BSP API 返回 `ret_code_t`，输出改指针参数；内部 `static` 函数统一小写下划线；全工程 4 空格、禁 Tab。
5. BSP 头文件不再包含 `gd32f30x.h` / `board_config.h`，APP 层因此不间接引入底层库（符合分层铁律）。
6. `board.c` / `finsh_port.c` 改调用 `BSP_UartInit(BSP_UART_PERIPH)`。

### 📌 备注
- OLED 驱动为历史代码，保留 `void` 风格 API，仅完成 `BSP_OLED_*` 宏适配。
- 调试口确认使用 SWD，故 PA15/PB3/PB4 释放 JTAG 的操作安全。
