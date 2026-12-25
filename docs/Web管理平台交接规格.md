# GD32 IIoT 网关 · Web 管理平台交接规格（阶段一 · 基于 OneNET OpenAPI）

版本：v1.0（2026-12-16）
定位：**自建轻量 Web 管理平台**，通过 OneNET OpenAPI 接入设备，不改设备固件、不换 MQTT 通道。
适用对象：负责实现 Web 管理平台的另一位 Agent。
配套文档：`docs/上位机对接规格.md`（设备物模型、主题、Modbus 寄存器、验收用例，接口口径以该文为准）。

---

## 1. 目标与非目标

### 1.1 本阶段目标
- 自己的登录/角色/权限体系（设备管理、操作审计、告警中心、历史曲线）。
- 后端统一对接 OneNET（查最新属性、下单属性设置、回读确认），前端不接触 OneNET。
- 一套可演示、可交付的工业监控 Web 界面。

### 1.2 明确不做（阶段二再评估）
- 不搭建自建 MQTT Broker / 时序数据库（EMQX + TDengine 等）。
- 不改 ESP / GD32 固件，不新增设备帧协议。
- 不支持云端 OTA（`fw_version` 只读展示；OTA 仍走本地 Modbus 0x41~0x44）。
- 不做多租户、短信/邮件/微信告警（页面告警即可）。

---

## 2. 系统架构与数据流

```
浏览器(Web 前端) ──HTTPS── Web 后端(Node/Python) ──HTTPS── OneNET 开放平台 API
                                  │                              ▲
                                  ├── 本地数据库(SQLite/PG)       │ 属性上报
                                  │   users / history / alarms    │ 属性设置
                                  │   commands / audit_logs        │
                                  ▼                              │
                            (轮询 5s 查最新属性，入 history)       │
                                                          OneNET
                                                             ▲
                                                       ESP-01S(MQTT)
                                                             ▲
                                                       GD32 网关(USART2)
```

- **上行**：GD32 每 2s 发 0x12 配置帧、传感器变化即发 0x10 → ESP → OneNET 属性 → 后端轮询/查询 → 入库 → 前端。
- **下行**：Web 下发 → 后端调用 OneNET「设置设备属性」→ ESP 收 `property/set` → GD32 0x23/0x20 → 设备执行 → 属性回读确认 → 命令状态更新。
- **离线判定**：后端最后一次成功读到设备数据的时间超过 **30s** 判定离线（与设备侧 `alarm_code=2` 的 30s 宽限一致）。

---

## 3. 技术选型（建议，不做硬约束）

| 层 | 建议 | 说明 |
|---|---|---|
| 后端 | Node.js (Express/Fastify) 或 Python (FastAPI) | 单服务、单进程即可；轮询用后台定时器 |
| 数据库 | SQLite（演示/单机）或 PostgreSQL | 存 users/commands/alarms/audit_logs/history |
| 前端 | Vue 3 或 React + Vite | 图表用 ECharts；状态刷新用 5s 轮询或 SSE |
| 部署 | Docker Compose 或单机 systemd | 反代 Nginx + HTTPS；内网可 HTTP |

要求：仓库内提供 `README.md`、`.env.example`、启动命令、种子账号说明。**禁止把真实密钥提交进仓库**。

---

## 4. OneNET 接入约定

### 4.1 配置（全部放后端 `.env`）
```
ONENET_API_BASE=https://iot-api.heclouds.com
ONENET_PRODUCT_ID=z0ERVp6CdI
ONENET_DEVICE_NAME=IIOT-Gateway
ONENET_ACCESS_KEY=<OneNET 控制台生成的访问密钥/AccessKey>
ONENET_AUTH_TOKEN=<按 OneNET 文档生成或控制台获取的 token，视接口要求>
DEVICE_POLL_INTERVAL_MS=5000
DEVICE_OFFLINE_TIMEOUT_MS=30000
```

### 4.2 所需 OneNET 能力（开发前先查官方 API 文档核对路径与请求体）
> 路径/鉴权格式以 OneNET 平台当前「API 文档」为准，以下为能力清单：
1. **查询设备最新属性**（核心）：按产品 ID + 设备名读取全部物模型属性（temperature/light/key_bitmap/relay/buzzer/light_threshold/rule_enable/mode/relay_state/beep_state/alarm_code/fw_version）
2. **设置设备属性**（核心）：下发 `relay`/`buzzer`/`light_threshold`/`rule_enable`/`mode`
3. **查询设备在线状态/详情**（可选，用于辅助离线判定）
4. **历史数据查询**（可选）：若平台历史接口不可用或受限，统一用后端本地 `history` 表（推荐，能保证曲线可用）

参考端点（**必须以官方文档为准校验**，示例仅示意形态）：
- 查询属性：`POST {API_BASE}/thingmodel/query-device-property`，body 含 `product_id`、`device_name`、`params`
- 设置属性：`POST {API_BASE}/thingmodel/set-device-property`，body 含 `product_id`、`device_name`、`params`
- 设备详情：`GET {API_BASE}/device/detail?product_id=...&device_name=...`

接入开发顺序：**先用 curl/Postman 跑通「查属性 + 设属性 + 回读」三件事，再写业务代码**。

### 4.3 属性映射（唯一可信口径）

| 属性 | 类型 | Web 可写 | 范围/校验 | 说明 |
|---|---|---|---|---|
| temperature | float | 否 | — | ℃，只读 |
| light | int32 | 否 | 0~4095 | 原始 ADC，不是 lux |
| key_bitmap | int32 | 否 | bit0~2 | 本地按键 |
| light_threshold | int32 | **是** | 0~4095 | 后端强制校验，越界返回 400 |
| rule_enable | int32 | **是** | 0/1 | 规则总开关 |
| mode | int32 | **是** | 0/1 | 0=AUTO 1=MANUAL |
| relay | bool/int | **是** | 0/1 | 写输出 |
| buzzer | bool/int | **是** | 0/1 | 写输出 |
| relay_state | int32 | 否 | 0/1 | 实际状态回读 |
| beep_state | int32 | 否 | 0/1 | 实际状态回读 |
| alarm_code | int32 | 否 | 0~3 | 0 正常 1 传感器 2 网络 3 OTA |
| fw_version | int32 | 否 | 0~255 | 当前 OTA 版本 |

### 4.4 下发与回读确认（强制）

1. 前端 POST 命令 → 后端校验角色、参数范围、同设备同字段 1s 内去重 → 生成 `commands` 记录（`pending`）。
2. 后端调用 OneNET 设置属性接口，记录平台返回结果。
3. **平台返回成功 ≠ 设备已生效**：后端在 5s 内轮询回读对应属性，匹配下发值才置 `ok`，否则置 `timeout`/`failed`。
4. 前端展示"下发中 → 已生效 / 失败（原因）"，禁止仅仅因为 HTTP 200 就提示成功。
5. 审计必写：操作人、设备、动作、目标值、结果、时间、来源 IP。

---

## 5. 数据库设计（最小集合）

```sql
users(id, username UNIQUE, password_hash, role, created_at)
-- role: viewer | operator | admin；密码 argon2/bcrypt，禁止明文

history(id, device_id, ts, temperature, light, key_bitmap,
        relay_state, beep_state, mode, rule_enable,
        light_threshold, alarm_code, fw_version)

commands(id, device_id, user_id, action, payload_json,
         status,            -- pending | ok | failed | timeout
         error_msg, requested_at, confirmed_at)

alarms(id, device_id, code, started_at, ended_at,
       ack_by, ack_at, note)

audit_logs(id, user_id, action, target, detail, result, ip, ts)
```

- `history` 由后端轮询写入，保留策略自定（如 7~30 天，超期清理或聚合）。
- 设备表可先用配置项承载（单设备 IIOT-Gateway），预留 `devices` 多设备扩展结构。

---

## 6. 后端 REST API（给前端）

统一返回 JSON；认证失败 401，权限不足 403，参数错误 400。

| 方法 | 路径 | 权限 | 说明 |
|---|---|---|---|
| POST | `/api/auth/login` | 公开 | `{username,password}` → cookie/token + 用户信息 |
| POST | `/api/auth/logout` | 登录 | 清除会话 |
| GET | `/api/me` | 登录 | 当前用户与角色 |
| GET | `/api/overview` | 登录 | 设备最新属性 + 在线状态 + 最后更新时间 + 未确认告警数 |
| GET | `/api/devices` | 登录 | 设备列表（当前单设备） |
| GET | `/api/devices/:id/telemetry?minutes=60` | 登录 | 历史曲线序列（来自本地 history） |
| POST | `/api/devices/:id/commands` | operator+ | 下发命令：`{relay?, buzzer?, light_threshold?, rule_enable?, mode?}` → `202 {command_id}` |
| GET | `/api/commands/:id` | 登录 | 命令状态（pending/ok/failed/timeout） |
| GET | `/api/alarms?status=all\|active\|acked` | 登录 | 告警列表 |
| POST | `/api/alarms/:id/ack` | operator+ | 确认告警 `{note}` |
| GET | `/api/audit?limit=100` | admin | 审计日志 |
| GET/POST/PATCH | `/api/users` | admin | 用户管理（创建、改角色、重置密码） |
| GET | `/api/health` | 公开 | 后端存活、OneNET 最近一次成功时间 |

权限矩阵：

| 动作 | viewer | operator | admin |
|---|---|---|---|
| 查看总览/曲线/告警/诊断 | ✓ | ✓ | ✓ |
| 下发输出与配置、确认告警 | ✗ | ✓ | ✓ |
| 用户管理、查看审计 | ✗ | ✗ | ✓ |

---

## 7. 前端页面与交互要求

单页应用，左侧导航：**总览 / 设备详情 / 告警中心 / 审计（admin）/ 用户（admin）**；顶部显示设备在线徽标 + 数据最后更新时间 + 当前用户/角色/退出。

1. **总览页**
   - 顶部告警横幅（alarm_code≠0 或设备离线时红色/黄色，带跳转）。
   - 实时卡片：温度、光照、继电器状态、蜂鸣器状态、模式(AUTO/MANUAL)、规则开关、阈值、固件版本。
   - 两路曲线：温度、光照（最近 1h，可切 5m/1h/6h/24h）。
   - 在线/离线以文字+颜色双通道表达（不能只靠颜色）；离线时数据卡片显示"数据已过期"与最后时间。
2. **设备详情/配置页**
   - 阈值：滑动条 + 数字输入（0~4095）+ 当前设备回读值，提交前二次确认。
   - 规则使能、模式切换：开关/分段按钮，提交后显示"下发中"，等待命令回读结果。
   - 输出控制：继电器/蜂鸣器按钮，显示 `relay_state`/`beep_state` 实际回读，二次确认。
   - 诊断信息：alarm_code 含义、fw_version、key_bitmap（可加最近按键状态）。
3. **告警中心**
   - 列表字段：时间、告警码/名称、状态(活跃/已恢复)、确认人、备注。
   - 后端根据属性变化生成/关闭告警（alarm_code 变非 0 开一条，归 0 时关闭；离线超时也可生成 code=2 的本地告警并标注来源）。
   - 需支持确认操作，确认记录进入审计。
4. **审计页（admin）**：时间倒序，筛操作人/时间，导出 CSV 可选。
5. **登录页**：简洁，错误提示不泄露账号是否存在；连续失败限流。
6. **整体风格**：工业监控风，信息密度高、无花哨动效、无"点灯玩具"；关键操作二次确认；所有控制反馈都要有明确结果状态与时间。

---

## 8. 安全要求（硬性）

- OneNET AccessKey/Token、JWT 密钥、数据库口令仅存后端环境变量；`.env` 进 `.gitignore`，日志禁止打印密钥。
- 密码加盐哈希；会话用 httpOnly Cookie（配 CSRF 防护）或 Authorization Bearer，退出即失效。
- 所有下发参数后端二次校验（范围/类型/白名单字段），不信任前端。
- 接口限流：登录防爆破；命令按设备+字段 1s 去重；HTTP 超时与 OneNET 错误码统一映射为用户可读错误。
- 前端不得直连 OneNET；若前后端分域部署，CORS 白名单明确，生产走 HTTPS。
- 审计与命令记录不可被普通用户修改/删除。

---

## 9. 验收用例（逐条验证）

| # | 用例 | 预期 |
|---|---|---|
| 1 | 未登录访问任意页面/API | 跳转登录或 401 |
| 2 | viewer 登录尝试下发/确认告警 | 前端不可操作，直接调 API 返回 403 |
| 3 | 总览打开并等待 15s | 10s 内显示温度/光照/在线状态，数据时间戳更新 |
| 4 | 设置 `light_threshold=1200` | 命令经历"下发中→已生效"，OneNET 与页面回读 1200，审计新增记录 |
| 5 | 设置 `light_threshold=5000` | 前后端均拒绝（400 或钳位并提示），设备值不变 |
| 6 | 设置 `mode=1` 后遮光 | `mode` 回读 1；继电器不因规则动作 |
| 7 | 下发 `relay=1` | 确认后 `relay_state=1`，蜂鸣器可控；恢复 0 同理 |
| 8 | 断开设备网络 60s | 总览显示离线、告警中心出现 code=2（来源标注）；恢复后自动消失/关闭 |
| 9 | `alarm_code` 非 0（如传感器故障） | 顶部告警横幅 + 告警中心记录；operator 可确认并写备注 |
| 10 | 查看最近 1h 曲线 | 曲线连续、离线时段可辨识，数据来自本地 history，刷新不丢 |
| 11 | admin 新增 operator 账号并登录；operator 无法进审计页/用户管理 | 权限隔离正确 |
| 12 | 后端重启后 | 用户、命令、告警、审计、历史仍在（持久化正常），重新开始轮询 |
| 13 | 下发后 OneNET 返回成功但设备不回读变化（可人为让设备停发/模拟） | 命令在 5s 后标记 `timeout`，前端提示失败，不误报成功 |
| 14 | 检查仓库与前端请求 | 无硬编码密钥、无前端直连 OneNET、无 Token 打日志 |

---

## 10. 交付物清单（另一 Agent）

1. 代码仓库（后端 + 前端），含 `README.md`（本地启动、环境变量、种子账号、测试方法）。
2. `.env.example`（不含真实密钥）。
3. 上述 14 条验收用例的执行记录（PASS/FAIL 及证据）。
4. API 文档（可用 OpenAPI/Swagger 或 README 表格）。

---

## 11. 已知约束与提醒

- 光照值为原始 ADC（0~4095），不是 lux；页面标注"光照(ADC)"避免误导。
- 设备时间来自 RTC 降级时钟，曲线时间以**后端接收时间**为准并在页面标明。
- 设备重启后 `mode` 默认回 AUTO（失效安全），`rule_enable`/`light_threshold` 持久化在 EEPROM。
- `alarm_code=2` 有 30s 宽限，上电/重连瞬间可能短暂为 0，属正常。
- 本阶段为单设备（`IIOT-Gateway`）；数据结构预留多设备字段，后续扩展不重构库表。
