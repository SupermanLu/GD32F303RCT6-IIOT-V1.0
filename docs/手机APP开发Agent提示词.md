# GD32 IIoT 网关手机 APP（uni-app / HBuilderX）开发 Agent 提示词

> 使用方法：把下方「提示词正文」整段复制给负责开发的 Agent（或在 `F:\2026Project\app\` 目录下新建会话后发送）。
> 编写依据：已核对本机真实 Web 工程 `F:\doubao-download\doubao-temp\iiot-web-platform` 的后端源码、`docs/API文档.md` 和前端实现，不是凭空假设的接口。

---

## 提示词正文

### 一、你的任务与目标

你是一名熟悉 **HBuilderX + uni-app + Vue 3** 和 **FastAPI** 的全栈工程师。请为现有的「GD32F303 工业物联网网关 Web 管理平台」开发一款手机 APP，实现**查看实时参数/历史曲线、远程下发配置与输出控制、接收并确认告警、按角色控制权限**。

最终交付：
1. 一个可直接用 **HBuilderX 打开、运行到浏览器/安卓手机模拟器/真机、云打包 APK** 的 uni-app 工程。
2. 对现有 FastAPI 后端做**极小且向后兼容的鉴权扩展**（支持 `Authorization: Bearer`），并保证原 Web 平台 Cookie 登录和全部现有测试不受影响。
3. 完整的 README、自动化/联调验证结果和真机运行步骤说明。

**优先目标平台**：Android 手机（同一局域网访问电脑后端）。H5 浏览器预览也要能正常跑通；iOS 不要求。

---

### 二、已存在的事实与权威参考路径（编码前必须先读）

#### 1. 现有 Web 工程路径（后端与接口权威来源）
- 根目录：`F:\doubao-download\doubao-temp\iiot-web-platform`
- API 文档：`docs\API文档.md`（先完整阅读）
- README：`README.md`（含环境变量、种子账号、OneNET 模式说明）
- 后端入口：`backend\app\main.py`
- 配置：`backend\app\config.py`
- 鉴权与 CSRF：`backend\app\routers\auth.py`、`backend\app\deps.py`
- 设备/曲线/命令路由：`backend\app\routers\devices.py`
- 告警路由：`backend\app\routers\alarms.py`
- 审计/用户/健康路由：`backend\app\routers\audit.py`、`users.py`、`health.py`
- 前端参考实现（业务逻辑可直接借鉴，不要照搬 DOM/window 写法）：
  - `frontend\src\api.js`
  - `frontend\src\store.js`
  - `frontend\src\views\OverviewView.vue`
  - `frontend\src\views\DeviceView.vue`
  - `frontend\src\views\AlarmsView.vue`
  - `frontend\src\components\CommandStatus.vue`
  - `frontend\src\components\ConfirmDialog.vue`
- Web 页面截图（用于保持视觉与信息口径一致）：`docs\evidence\screenshots\`

#### 2. 设备侧对接文档（物模型与语义参考）
- `F:\MCU_learn\GD32F303\Project\RT-Thread\GD32F303RCT6_IOT\GD32F303RCT6_RT-Thread\docs\上位机对接规格.md`

#### 3. 你新建的 APP 工程目录
- 默认位置：`F:\2026Project\app\iiot-gateway-app`
- 如果该目录已存在且非空，**不要直接覆盖删除**，先检查内容并说明；若是旧草稿则在用户确认或明确备份后再处理。

#### 4. 绝对红线
- **禁止改 GD32 或 ESP 固件**，禁止让 APP 直连设备 Modbus、USART2 或 MQTT。
- **禁止 APP 直连 OneNET OpenAPI**，禁止在 APP 代码中放 `AccessKey`、`ONENET_AUTH_TOKEN`、JWT 密钥或 `iot-api.heclouds.com` 请求逻辑。链路只能是：
  `手机 APP ──HTTP/HTTPS── 现有 FastAPI 后端 ──OneNET OpenAPI── OneNET ──MQTT── ESP-01S ──USART2── GD32`
- **不要读取后在回复/日志/代码里泄露 `.env` 中的真实密钥**，不要修改或清空 `.env`。
- **不要删除、覆盖或迁移正式数据库 `data\iiot.db`**；自动化测试一律使用独立临时数据库。
- 当前 `.env` 配置了 `ONENET_MODE=http`（真实云端）。**未经用户明确同意，不要对真实设备做继电器/蜂鸣器开关测试**，自动化验收一律在独立的 mock 测试实例上完成。

---

### 三、技术栈与工程形态（严格按 HBuilderX 习惯）

1. 使用 **HBuilderX 的 uni-app「默认模板」结构**（Vue 3 版本），与参考工程 `F:\2026Project\app\Home_control` 的结构一致：
   - 根目录直接放 `App.vue`、`main.js`、`manifest.json`、`pages.json`、`uni.scss`、`uni.promisify.adaptor.js`
   - 页面放 `pages/`，组件放 `components/`，请求封装放 `api/`，状态放 `store/`，工具放 `utils/`
   - **不要**创建成 Vite Web SPA（不要套 `src/` + `vue-router` + 浏览器 `fetch` DOM 模式）；路由使用 uni-app 页面路由与 `pages.json`。
2. 语言与语法：**JavaScript + Vue 3 `<script setup>`**，使用 `uni.request`、`uni.setStorageSync` 等跨端 API；**不要用浏览器专有 API**（`window.location`、`document.cookie`、`localStorage` 直接替代 uni 存储等）。
3. 为减少依赖踩坑：
   - 状态管理用 Vue `reactive` 封装简单模块（如 `store/session.js`、`store/app.js`），**不强制引入 Pinia**。
   - UI 用 uni-app 内置组件 + 自定义 SCSS 组件（确认弹窗、Toast、状态徽标、卡片），**不强制引入 uView 等重型 UI 框架**。
   - 曲线图：优先复用本机已有的 `qiun-data-charts`（可从 `F:\2026Project\app\Home_control\uni_modules\qiun-data-charts` 离线复制到本工程 `uni_modules/`，不要修改原工程文件），或写一个不依赖第三方库的 canvas 折线图组件。必须处理**空数据、单点数据、大时间跨度、离线断档**，不能一进来就报错。
4. `manifest.json`：
   - 应用名称：`IIoT 网关监控`
   - 保留/申请 DCloud `appid`：不伪造 AppID；若本地调试留空可运行，说明云打包时需在用户自己的 HBuilderX 账号下生成 AppID。
   - Android 确保有 `android.permission.INTERNET` 权限；只声明本 APP 真正用到的最小权限（删除相机/通讯录/电话等无关默认权限）。
   - 若内网 HTTP 联调遇到 Android 9+ 明文流量限制，按当前 HBuilderX 支持的配置开启 `usesCleartextTraffic`（或明确指导用户在 HBuilderX manifest 可视化界面开启），并在 README 说明生产环境应使用 HTTPS。
5. 代码风格：4 空格缩进，不用 Tab；文件小写下划线或清晰模块名；关键异步流程和命令状态机写必要中文注释。

---

### 四、必须先做的后端兼容扩展（关键，不做真机很容易卡死）

#### 为什么必须做
现有后端登录成功后只设置 `HttpOnly Cookie: iiot_session=...`，JSON 响应体只有 `user` 和 `csrf_token`（见 `auth.py`），而 `deps.py` 的 `get_current_user` **只从 Cookie 取 token**。

在 uni-app 原生 App 端，`uni.request` 对跨域 Cookie 的自动保存/携带、`Set-Cookie` 读取并不可靠；H5 跨源访问时 `SameSite=Lax` 也会拦截 Cookie。因此必须由你顺手补齐 Bearer Token 支持。

#### 最小改动范围（只允许改这几处，逻辑保持向后兼容）
1. **`backend/app/routers/auth.py`**：登录接口生成 `token` 后，响应 JSON 增加 `"token": token`：
   - 返回结构变为：`{"user": {...}, "csrf_token": "...", "token": "<JWT>"}`。
   - `Set-Cookie` 逻辑原样保留（Web 端完全不受影响）。
2. **`backend/app/deps.py`**：`get_current_user` 优先读取 `Authorization: Bearer <token>`，没有或格式不符时再回退读取 Cookie `iiot_session`。
   - 后续 JWT 解码、`sessions` 表 `jti` 校验、过期时间校验、按数据库实时角色鉴权的代码**完全复用现有逻辑**，不要绕过 session 表校验（否则退出/改密后 token 不失效）。
   - `POST /api/auth/logout` 现有逻辑按 `jti` 删除 session，天然同时支持 Cookie 与 Bearer。
3. **`backend/app/main.py`**：CORS 的 `allow_headers` 加上 `"Authorization"`（保留原有 `"Content-Type"`、`"X-CSRF-Token"`），避免 H5 跨域预检失败。
4. **CSRF 规则不改**：所有非 GET 请求（含 Bearer 模式）仍必须携带请求头 `X-CSRF-Token: <csrf_token>`，值取自登录响应或 `GET /api/me`。
5. **不要改 Web 前端 `frontend/src/api.js` 的逻辑**（它继续走同源 Cookie，天然兼容）。

#### 后端测试要求
- 在 `backend/tests/` 新增测试文件（如 `test_bearer_auth.py`），至少覆盖：
  1. 登录响应包含非空 `token` 与 `csrf_token`；
  2. 仅带 `Authorization: Bearer <token>`（不带 Cookie）可成功访问 `/api/me`、`/api/overview`；
  3. Bearer 模式下发命令或确认告警时，带正确 `X-CSRF-Token` 成功，不带或带错返回 `403 CSRF_INVALID`；
  4. 调用 `/api/auth/logout` 后，该 Bearer token 立即失效（再访问返回 401）；
  5. 原 Cookie 登录方式依然可用。
- 运行后端全部 pytest，要求原有测试 + 新增测试全部通过（当前基线为 46 passed，请实测确认并给出真实结果）。

---

### 五、后端接口契约（以真实源码与 `API文档.md` 为准）

#### 1. 通用规则
- `BASE_URL` 由用户在 APP 登录页/设置页配置，保存在本地存储（`uni.setStorageSync`），例如 `http://192.168.x.x:8000`，**不要带尾部斜杠**；所有接口路径拼 `${BASE_URL}/api/...`。
- 请求头：
  - 通用：`Accept: application/json`；有 JSON 请求体时 `Content-Type: application/json`
  - 已登录请求：`Authorization: Bearer <token>`
  - 非 GET 请求（登录接口除外）：额外带 `X-CSRF-Token: <csrf_token>`
- 请求超时：建议 8~10 秒；命令确认状态查询可单独设 6 秒超时。
- 时间字段：全部为 **Unix 毫秒（int）**，按手机本地时区格式化。
- 统一错误响应：非 2xx 时 body 为 `{"code":"...", "message":"...", ...}`。
  - `400`：参数/业务校验失败（`OUT_OF_RANGE`、`INVALID_FIELD`、`VALIDATION_ERROR` 等），直接展示 `message`
  - `401`：`UNAUTHORIZED`（会话失效）或 `INVALID_CREDENTIALS`（账号密码错）。**注意：登录接口本身的 401 只显示“用户名或密码错误”，绝不能触发“会话过期自动跳登录”的死循环**
  - `403`：`FORBIDDEN`（viewer 越权）或 `CSRF_INVALID`。遇到 `CSRF_INVALID` 可用当前 token 调一次 `GET /api/me` 刷新 `csrf_token` 后重试一次，仍失败则提示重新登录
  - `409`：`ALARM_ALREADY_ACKED` / `USERNAME_TAKEN` 等，提示并刷新数据
  - `429`：`LOGIN_RATE_LIMITED`（显示 `retry_after` 剩余秒数）、`COMMAND_DEDUP`（同字段 1 秒去重，显示友好提示，不要当设备故障）
  - 网络异常/超时：提示“无法连接服务器，请检查后端是否启动、手机与电脑是否同一 WiFi”，不要白屏或闪退。

#### 2. 核心接口清单
设备 ID 固定默认 `IIOT-Gateway`（路由参数 `:device_id` 用它，不要用显示名称）。

| 功能 | 方法与路径 | 说明 / 响应重点 |
|---|---|---|
| 登录 | `POST /api/auth/login` | body `{username, password}` → 200 `{user:{id,username,role}, csrf_token, token}`（需含本次新增的 `token`） |
| 退出 | `POST /api/auth/logout` | 无 body，需 CSRF → `{ok:true}`；无论成功或网络失败，APP 本地都要清除会话回登录页 |
| 恢复会话 | `GET /api/me` | → `{user:{id,username,role}, csrf_token}`；APP 启动时用本地 token 调它恢复登录态 |
| 健康检查 | `GET /api/health` | 公开 → `{status, onenet:{mode, online, last_poll_ok_at, last_error}}`；`onenet.mode` 为 `"http"`（OneNET 云端）或 `"mock"`（内置模拟器） |
| 总览 | `GET /api/overview` | 核心聚合接口，字段见下方 |
| 设备列表 | `GET /api/devices` | → `{items:[{id, name, product_id, device_name, online, status_text, last_report_at}]}` |
| 设备详情 | `GET /api/devices/{device_id}` | → `{device, online, status_text, latest, last_report_at, data_age_ms, onenet_mode, last_error, ...}` |
| 历史曲线 | `GET /api/devices/{device_id}/telemetry?minutes=60` | `minutes` 范围 1~1440；→ `{series:{temperature:[[ts,val]...], light:[...], relay_state:[...]}, offline_segments:[[startTs,endTs]...], gap_threshold_ms, point_count, time_basis:"server_receive_time"}` |
| 下发命令 | `POST /api/devices/{device_id}/commands` | operator/admin + CSRF → **202** command 对象（**注意可能直接返回非 pending 状态，见第六节**） |
| 最近命令 | `GET /api/devices/{device_id}/commands?limit=8` | → `{items:[command...]}` |
| 查命令状态 | `GET /api/commands/{command_id}` | → command 对象 |
| 告警列表 | `GET /api/alarms?status=all\|active\|acked` | → `{items:[alarm...], counts:{all, active, acked, unacked}}` |
| 确认告警 | `POST /api/alarms/{alarm_id}/ack` | operator/admin + CSRF，body `{note}`（`note` 选填，≤500 字）→ 200 更新后的 alarm 对象 |
| 审计列表（admin） | `GET /api/audit?limit=100&username=...&action=...` | 仅 admin；非 admin 调会 403，前端按角色隐藏入口 |
| 用户列表/新建/修改（admin） | `GET/POST /api/users`、`PATCH /api/users/{id}` | 仅 admin；可作为 P1 次要功能实现 |

#### 3. `overview` 响应关键字段（直接读 `overview` 顶层，不要猜错层级）
```json
{
  "device": { "id": "IIOT-Gateway", "name": "GD32 IIoT 网关（IIOT-Gateway）", "product_id": "z0ERVp6CdI", "device_name": "IIOT-Gateway" },
  "online": true,
  "status_text": "在线",
  "latest": {
    "temperature": 24.7,
    "light": 1617,
    "key_bitmap": 0,
    "light_threshold": 1000,
    "rule_enable": 1,
    "mode": 0,
    "relay_state": 0,
    "beep_state": 0,
    "alarm_code": 0,
    "fw_version": 7
  },
  "last_report_at": 1797436467643,
  "last_poll_ok_at": 1797436467643,
  "data_age_ms": 120,
  "offline_since": null,
  "onenet_mode": "http",
  "server_time": 1797436467760,
  "alarm_code": 0,
  "alarm_code_name": "正常",
  "active_alarm_count": 0,
  "unacked_alarm_count": 0,
  "active_alarms": []
}
```
- `online` 和 `status_text` **直接采用后端判定结果**，APP 不要自己另写一套在线阈值。
- 离线时 `latest` 保留的是最后上报值，必须在卡片上方或顶部显著标注 **“数据已过期 / 最后上报 HH:mm:ss”**。

---

### 六、物模型与命令状态机（最容易出错的业务逻辑，务必写对）

#### 1. 属性表
| 属性名 | 类型 | 可写 | 范围/取值 | 说明 |
|---|---|---|---|---|
| `temperature` | float | 否 | ℃ | 温度，保留 1 位小数展示 |
| `light` | int | 否 | 0~4095 | **原始 ADC，不是 lux**，界面统一写「光照 (ADC)」 |
| `key_bitmap` | int | 否 | bit0=K1, bit1=K2, bit2=K3 | 本地按键位图，展示时把按下的键名列出来（如 `K1, K2`） |
| `light_threshold` | int | **是** | 整数 0~4095 | 光照联动阈值；下发字段与回读字段同名 |
| `rule_enable` | int | **是** | 0 / 1 | 边缘联动规则开关，仅 AUTO 下参与联动 |
| `mode` | int | **是** | 0 / 1 | 0=AUTO（自动），1=MANUAL（手动） |
| `relay` | 0/1 | **是** | 0 / 1 | **下发用字段**；建议下发数字 `0`/`1` |
| `buzzer` | 0/1 | **是** | 0 / 1 | **下发用字段**；建议下发数字 `0`/`1` |
| `relay_state` | int | 否 | 0 / 1 | **继电器实际回读状态**，界面开关/状态必须显示它 |
| `beep_state` | int | 否 | 0 / 1 | **蜂鸣器实际回读状态** |
| `alarm_code` | int | 否 | 0~3 | 0 正常 / 1 传感器故障 / 2 网络离线 / 3 OTA 失败 |
| `fw_version` | int | 否 | 0~255 | 已安装固件版本；**云端 OTA 未开放，不要做可点的 OTA 升级按钮** |

补充语义：
- 继电器/蜂鸣器的**显示值用 `relay_state`/`beep_state`**，不要直接拿用户点击的目标值当真值显示。
- 下发 `relay=1` 时，后端会自动用 `relay_state` 回读确认；其余字段同名回读（`buzzer`→`beep_state`）。
- 光照规则带 ±5% 滞回，只在 `mode=0 (AUTO)` 且 `rule_enable=1` 时参与；MANUAL 下规则停用。
- 设备重启后 `mode` 默认回 AUTO；`rule_enable` 和 `light_threshold` 持久化在 EEPROM。
- 命令白名单只有：`light_threshold`、`rule_enable`、`mode`、`relay`、`buzzer`。只读字段（如 `relay_state`）绝对不能放进 POST body。
- `light_threshold` 前端必须校验**整数**且 0~4095，拒绝空字符串、小数、非数字、负数、>4095；布尔项下发 `0` 或 `1`。

#### 2. 下发与回读确认状态机（严格复刻 Web 逻辑）
状态：`idle`（无操作）→ `sending`（提交中）→ `pending`（下发中，等待设备回读确认）→ 终态 `ok` / `failed` / `timeout`。

1. 点击下发前：**所有写操作必须弹二次确认框**（标题、当前回读值 → 目标值、影响说明）。
2. 调 `POST /api/devices/{id}/commands`：
   - HTTP 非 2xx：进入 `failed`（或保留原状态并弹错误 Toast），展示后端 `message`，不要轮询。
   - HTTP 202 后，**立即检查响应里的 `res.status`**：
     - 若 `res.status !== 'pending'`（例如 OneNET 调用立即失败，后端会直接返回 `status: 'failed'` + `error_msg`）：**直接进入对应终态处理，不要再去轮询它**。
     - 若 `res.status === 'pending'`：每 **400~500ms** 调 `GET /api/commands/{command_id}` 轮询，直到 `status !== 'pending'`。
3. 前端轮询最长截止 **9 秒**（后端自身确认窗口是 5 秒，留足网络余量）；超时后提示“等待确认超时，请刷新查看设备回读值”，并重新拉取设备详情/总览。页面隐藏、卸载或登出时必须取消/终止未完成的轮询循环，不能产生孤儿定时器。
4. 终态提示文案：
   - `ok`：**“已生效（设备回读确认）”** + `confirmed_at` 时间，绿色提示；随后刷新设备详情与最近命令。
   - `failed`：**“下发失败”** + `error_msg`，红色提示。
   - `timeout`：**“超时未生效”** + `error_msg`（形如 `5 秒内未回读到目标值...`），橙/红色提示。
   - **绝对禁止收到 HTTP 200/202 就弹“设置成功”**。
5. 防重入与去重：同一时刻最多只允许一个命令处于 `sending`/`pending` 交互状态（其他下发按钮临时禁用并显示“有命令确认中”），避免 1 秒内同字段重复下发触发 `429 COMMAND_DEDUP`。
6. 草稿防覆盖：阈值输入框、规则开关、模式选择维护本地草稿与 `dirty/touched` 标记。用户正在编辑时，5 秒一次的后台轮询**不能把草稿刷回设备旧值**；提交成功或用户点“重置/恢复当前值”后再同步回读值。

---

### 七、页面与功能要求

底部 TabBar 4 个主入口：**监控**、**控制**、**告警**（带未确认角标或文字提示）、**我的**。未登录统一进入独立登录页（`pages.json` 首页或启动判断跳转，注意避免页面闪烁和死循环）。

#### 1. 登录页 `pages/login/login`
- 账号、密码输入，密码显隐切换，登录按钮 loading 防重复点击。
- 「服务器地址设置」折叠面板：可编辑 `BASE_URL`，默认填入用户可改的地址（可预填 `http://10.30.103.199:8000` 作为当前局域网参考默认值，但必须提示用户 IP 可能变化、可在页面修改）；提供「测试连接」按钮调用公开接口 `GET /api/health`，显示后端连通状态、当前模式（`OneNET 云端` / `内置模拟器`）及 OneNET 最近错误。
- 登录失败展示后端 `message`（如 429 显示剩余等待秒数）。
- APP 启动时若本地存有 `token`：先进入启动加载态，调 `GET /api/me` 校验；成功恢复会话进首页，401 清掉本地 token 进登录页，网络错误显示“服务器连接失败，点击重试/重新登录”（网络抖动不要直接删 token）。

#### 2. 监控页（总览）`pages/overview/overview`
- 顶部状态栏：
  - 在线/离线文字 + 颜色双通道徽标（不能只靠红绿颜色）；最后上报时间、`data_age_ms` 换算（如“5 秒前”）。
  - 当前模式徽标（AUTO 蓝 / MANUAL 橙）、数据源标签（`OneNET 云端` 或 `内置模拟器`，来自 `onenet_mode`）。
- 告警横幅：当 `!online` 或 `alarm_code !== 0` 或 `active_alarm_count > 0` 时显示，列出告警原因（离线 / 传感器故障 / 网络离线 / OTA 失败等），点击跳转告警 Tab；有未确认告警时显示未确认数量。
- 实时参数卡片（2 列网格，8 张卡）：
  1. 温度（℃）
  2. 光照（ADC，标注非 lux）
  3. 继电器状态（`relay_state` → 吸合/断开）
  4. 蜂鸣器状态（`beep_state` → 开启/关闭）
  5. 运行模式（AUTO/MANUAL）
  6. 规则开关（启用/停用）
  7. 光照阈值（`light_threshold`）
  8. 固件版本（`V{fw_version}`，标注只读）
- 离线时卡片数据区加“数据已过期”提示，不要伪装成实时数据。
- 温度与光照历史曲线：
  - 时间范围切换：`5 分钟`（minutes=5）、`1 小时`（60）、`6 小时`（360）、`24 小时`（1440）。
  - 显示「时间口径：后端接收时间」。
  - 根据 `offline_segments` 或 `gap_threshold_ms` 对离线时段做视觉区分（如浅灰背景块/底部离线区间条，或曲线断开不硬连）+ 图例说明；数据为空时显示“暂无历史数据”占位而不是坏图。
- 下拉刷新：支持手动刷新总览与当前曲线。

#### 3. 控制页（设备详情与配置）`pages/control/control`
- 顶部显示在线状态、实际输出状态（`relay_state`、`beep_state`）。
- 当用户角色为 `viewer` 时：所有控制按钮禁用/只读，顶部显示明显提示「当前为只读账号（viewer），仅可查看」，但回读数据仍正常显示。
- 当设备离线 `!online` 时：控制按钮禁用并提示“设备离线，暂不可下发”。
- 各控制模块：
  1. **光照阈值**：滑块（0~4095）+ 数字输入框 + 当前设备回读值对照 + “恢复当前值”按钮；标注 ±5% 滞回说明；范围非法时内联红字提示并禁止提交；提交前二次确认。
  2. **边缘规则开关**（`rule_enable`）与 **运行模式**（`mode` AUTO/MANUAL）：分段按钮或开关 + 独立“下发设置”按钮（采用草稿编辑模式，避免误触开关立即改动现场设备）；二次确认文案说明“规则仅在 AUTO 模式生效”。
  3. **继电器 / 蜂鸣器控制**：大号状态按钮（开 / 关），清楚区分「当前实际状态」与「即将下发的目标状态」；继电器和蜂鸣器操作都需二次确认；继电器按钮文案注明“危险输出操作请确认现场安全”（可用醒目但不夸张的样式）。
- 命令状态条组件：实时显示 `提交中…` / `下发中：等待设备回读确认…` / `已生效（设备回读确认 HH:mm:ss）` / `失败：<原因>` / `超时未生效：<原因>`，带不同图标和颜色。
- 最近下发记录列表（`GET /api/devices/{id}/commands?limit=8`）：显示时间、字段与目标值（把英文键名映射成中文，如 `light_threshold`→光照阈值、`relay`→继电器）、操作人、状态徽标（pending 下发中 / ok 已生效 / failed 失败 / timeout 超时）、失败原因；点击可展开或弹窗看详情。
- 诊断折叠区：`alarm_code` 名称、`fw_version`、`key_bitmap` 解析出的 K1/K2/K3 当前按下状态。

#### 4. 告警页 `pages/alarms/alarms`
- 顶部筛选 Tab：`全部` / `活跃` / `已确认`（对应 `status=all|active|acked`），显示 `counts` 计数；顶部展示未确认总数 `counts.unacked`。
- 每条告警卡片展示：`code_name`（告警名）、`source_label`（设备上报 / 后端判定）、`status_label`（活跃 / 已恢复）、开始时间 `started_at`、恢复时间 `ended_at`（未恢复显示“持续中”）、确认人 `ack_by_name`、确认时间 `ack_at`、备注 `note`。
- 状态颜色：未确认活跃告警醒目（红/橙）；已恢复但未确认的告警用提示色区分，**不要误以为恢复就不用确认**（规则：恢复不会自动确认）。
- 确认操作：
  - `viewer` 隐藏或禁用确认按钮并说明无权限；已确认的告警显示确认人/备注，不再显示确认按钮。
  - `operator`/`admin` 点击「确认告警」弹出输入框填写处置备注（最多 500 字，显示字数或限制长度），提交后刷新列表和角标。
  - 若返回 `409 ALARM_ALREADY_ACKED`，Toast 提示“该告警已被确认”并自动刷新列表。

#### 5. 我的页面 `pages/me/me`（+ admin 次要页）
- 当前用户信息：用户名、角色标签（`viewer`→只读、`operator`→操作员、`admin`→管理员）。
- 服务器设置：查看/修改 `BASE_URL`、测试连接（调 `/api/health`）、显示当前 OneNET 模式与最近轮询状态。
- 关于与状态说明：展示告警码含义表、AUTO/MANUAL 与继电器规则说明。
- 退出登录按钮：二次确认，调 `POST /api/auth/logout`（带 CSRF），随后**无条件清空本地 token/csrf/user** 并 `reLaunch` 到登录页。
- **P1（若时间允许或主体完成后顺手实现）admin 专属二级页**：
  - 操作审计查询（`pages/admin/audit`）：按操作人、动作筛选，列表展示时间/操作人/动作/详情/结果/IP。
  - 用户管理（`pages/admin/users`）：新建用户、改角色、重置密码；处理 `SELF_ROLE_CHANGE`（不能改自己的角色）、`LAST_ADMIN`（至少保留一名管理员）、`WEAK_PASSWORD` 等提示。
  - 非 admin 不显示入口；若直接通过路径进入被后端 403 拒绝，显示无权限页/返回按钮，不能闪退。

---

### 八、轮询、生命周期与移动端体验

1. **定时器必须随页面生命周期管理**：
   - 使用 `@dcloudio/uni-app` 的 `onShow` / `onHide` / `onUnload`（配合 `onMounted` 初始化）管理轮询定时器。
   - 页面切到后台（`onHide`）或退出（`onUnload`）时 `clearInterval/clearTimeout`；回到前台（`onShow`）先立即拉取一次再恢复定时器，**禁止重复叠加多个 setInterval**。
   - 轮询间隔：总览/控制/告警 **5 秒**（与后端轮询 OneNET 的节奏一致），命令确认状态轮询 **400~500ms**。给轮询加“上一次请求未完成则跳过本次”保护，弱网下不堆积请求。
   - 401 处理做成全局统一封装（如 `utils/request.js`），触发一次全局登出清理与跳转，多请求同时 401 时只跳一次。
2. **移动端 UI**：
   - 单位用 `rpx` 与 flex/grid 自适应，适配 360px~430px 宽度，不得横向溢出。
   - 适配刘海/状态栏与底部安全区（`env(safe-area-inset-bottom)`、uni-app 导航栏占位）；tabBar 页面与非 tabBar 详情/登录页配置正确。
   - 按钮触控热区不小于 44px；重要状态“文字 + 图标/形状 + 颜色”三选二表达；工业监控风、信息清晰克制，不做花哨动画。
   - 每个异步页面都要有：首次加载 loading、加载失败重试入口、空数据占位；不要只写 `catch {}` 吞掉所有错误导致用户对着空白页干等。

---

### 九、网络联调关键配置（写进 README 并在联调时检查）

1. **后端监听地址**：手机访问电脑后端时，后端必须监听 `0.0.0.0` 而不是默认的 `127.0.0.1`：
   ```powershell
   cd F:\doubao-download\doubao-temp\iiot-web-platform\backend
   .\.venv\Scripts\python.exe -m uvicorn app.main:app --host 0.0.0.0 --port 8000
   ```
   - **只用 1 个 worker**（不要加 `--workers 4`），因为后端的轮询、命令确认任务、去重窗口在单进程内存中维护，多 worker 会导致确认与去重异常。
   - Windows 防火墙首次弹出时允许专用网络访问 8000 端口（或手动放行 TCP 8000）。
2. **IP 说明**：
   - 本机当前 WLAN IPv4 是 `10.30.103.199`（WiFi 重连后可能变，联调前用 `ipconfig` 重新确认）。
   - 手机真机访问**绝不能填 `127.0.0.1` 或 `localhost`**（那是手机自己）。
   - Android 模拟器访问宿主机若走模拟器 NAT，可尝试 `10.0.2.2`（视模拟器类型而定），填进登录页服务器地址即可，不要写死在代码里。
   - 手机与电脑连同一个 WiFi（部分校园网/企业 AP 有客户端隔离，若 ping/端口不通需提醒用户检查 AP 隔离）。
3. **生产/外网部署**：手机不在局域网时，需要用户自行提供公网服务器/内网穿透 HTTPS 地址（如 Nginx 反代后端）；APP 只需改 `BASE_URL`，不要为此改设备端。
4. `JWT_SECRET`：若后端 `.env` 未配置固定 `JWT_SECRET`，重启后所有会话失效属预期，APP 收到 401 自动回登录页即可。

---

### 十、验证与验收（必须真跑，不许只编译不测试、不许编造 PASS）

#### 1. 隔离 mock 后端联调环境（严禁污染正式库与真机）
在独立端口（如 `8010`）启动测试实例，通过**进程级环境变量**覆盖配置（已核对 `config.py` 中 `load_dotenv(..., override=False)`，进程环境变量优先于 `.env`）：
- `ONENET_MODE=mock`
- `DATABASE_PATH=<临时目录>\mobile_test.db`（绝对路径，测试完可清理临时库）
- `JWT_SECRET=<测试专用随机字符串，不用生产密钥>`
- `SERVE_FRONTEND=false`
- 启动：`uvicorn app.main:app --host 0.0.0.0 --port 8010`（单 worker）
- 若首次建库且种子密码未被改，默认种子账号：`admin / Admin@12345`、`operator / Operator@12345`、`viewer / Viewer@12345`。

#### 2. 自动化与接口验证（Agent 必须自行执行）
1. 后端 pytest 全量运行通过（含新增 Bearer 测试），`scripts/check_security.py` 不引入新问题。
2. 写一个针对 8010 mock 后端的 HTTP 联调脚本（Python 或 Node 均可，放 APP 工程 `scripts/` 下，不依赖浏览器 Cookie），覆盖：
   - 三个角色登录、Bearer `/api/me` 恢复会话、CSRF 缺失返回 403
   - `light_threshold=1200` → `pending` → `ok`，回读 `light_threshold=1200`
   - `light_threshold=5000` → 400 `OUT_OF_RANGE`
   - `mode=1`（MANUAL）下发成功，`rule_enable` 在规则逻辑下不误动继电器
   - `relay=1` → 确认 `relay_state=1`，`buzzer` 同理后恢复 0
   - mock 开启 `freeze`（平台成功但设备不回读）→ 命令最终 `timeout`，关闭 `freeze` 恢复
   - mock 断网 `network online=false` → 设备离线、命令下发失败；恢复在线 → 离线告警自动关闭，但历史告警仍需人工确认
   - mock 触发 `alarm_code=1` → 告警生成；operator 确认成功，重复确认 409；viewer 确认返回 403
   - `viewer` 下发命令返回 403；`operator` 访问 `/api/audit` 返回 403
3. **前端编译与运行验证**：
   - 检查 `pages.json`、`manifest.json` 为合法 JSONC（HBuilderX 允许注释，但结构括号必须正确），所有 `pages` 和 `tabBar` 页面路径真实存在。
   - 如果环境里有可用的 HBuilderX CLI，尝试编译 H5 或 App 资源；若只能用 HBuilderX GUI 编译，明确写出你执行了哪些静态/接口测试、哪些需要用户在 HBuilderX 点击运行。
   - 若可启动 H5 预览，用浏览器访问验证：登录、总览卡片渲染、控制页下发状态流转、告警筛选与确认、viewer 只读禁用、无控制台报错。能截图则保存到 APP 工程 `docs/screenshots/`（或类似目录）。

#### 3. 必测用例清单（最终给出逐项 PASS/FAIL 或“待真机手测”表）
| # | 用例 | 预期 |
|---|---|---|
| 1 | 正确/错误账号登录 | 正确进入首页；错误显示“用户名或密码错误”且不反复跳转 |
| 2 | 杀掉 APP 重进（token 未过期） | 自动恢复会话进入首页；后端重启使会话失效则回登录页 |
| 3 | 总览页停留 15s 并切后台 30s 再回来 | 数值正常更新，无重复叠加定时器，后台不持续刷请求 |
| 4 | 修改阈值 1200 | 二次确认 → 下发中 → 已生效，页面显示回读值 1200，最近命令新增记录 |
| 5 | 输入阈值 5000 或 12.5 | 前端直接拦截提示，不发请求；绕过前端发后端也返回 400 |
| 6 | 下发后立即返回 failed（或设备离线） | 直接显示失败原因，不卡死在“下发中” |
| 7 | mock freeze 下下发 | 约 5s 后显示“超时未生效”与回读详情，不误报成功 |
| 8 | `relay=1` / `buzzer=1` 下发 | 状态显示以 `relay_state`/`beep_state` 回读为准，终态 ok 后显示开启 |
| 9 | viewer 登录 | 控制按钮全禁用且有提示；直接请求接口返回 403；看不到审计/用户管理入口 |
| 10 | 告警生成、恢复与确认 | 活跃/已恢复/已确认筛选正确；备注确认后写入确认人；恢复后仍需确认 |
| 11 | 编辑阈值中途等待 5s 轮询 | 输入框草稿不被轮询覆盖 |
| 12 | 退出登录 / 修改服务器地址 | 退出清空本地凭证回登录页；改地址后请求打到新地址 |
| 13 | 真机与电脑同 WiFi 联调 | 手机填电脑局域网 IP 可连上后端；若 Agent 无真机/模拟器环境，明确标为“待用户在 HBuilderX 运行真机验证”，严禁写已 PASS |

---

### 十一、交付物与最终汇报格式

1. APP 完整工程（默认路径 `F:\2026Project\app\iiot-gateway-app`），含：
   - 清晰目录结构（`api/` 请求与接口封装、`store/` 会话与全局状态、`components/` 确认框/状态条/曲线/卡片、`pages/` 各页面、`utils/` 格式化与常量）
   - `README.md`（HBuilderX 打开与运行步骤、如何修改服务器地址、如何打包 APK、后端 `--host 0.0.0.0` 启动命令、常见排错：连不上/明文 HTTP/401/CSRF/CORS/防火墙）
   - 联调测试脚本与测试记录
2. 后端最小补丁（`auth.py`、`deps.py`、`main.py`、新增测试文件）以及 pytest 实测输出摘要。
3. 最终回复请简洁但明确列出：
   - 新建/修改的文件清单（绝对路径）
   - 后端 pytest 结果、自动化联调结果、编译/页面验证结果（贴真实数字，不夸大）
   - 需要在 HBuilderX 里由用户手动完成的步骤（如申请 AppID、真机运行、云打包签名证书）
   - 踩坑提醒（如 Android 明文流量、局域网 IP、单 worker、Cookie 与 Bearer 区别）

现在请先阅读第二节列出的后端与前端关键文件，核对真实代码后开始实施。遇到与文档不一致的地方，**以现有后端源码和 `API文档.md` 的真实实现为准**，并在最终汇报中说明差异。
