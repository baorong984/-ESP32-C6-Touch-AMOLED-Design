# 协议 v1：主机 ↔ 设备

版本：v1（2026-12-11 草案）　传输：USB Serial/JTAG CDC

## 1. 传输层

- 物理链路：ESP32-C6 片上 USB Serial/JTAG 控制器（**无 USB-OTG**，TinyUSB 不可用）。
- 主机按 **921600** 打开 COM 口。该值是名义值，**不决定吞吐**；实际速度取决于设备驱动 RX 缓冲、主机写块大小与块级流控。
- 文本帧：一行一个 UTF-8 JSON 对象，以 `\n` 结尾（兼容 `\r\n`）。
- 二进制块：先发一行 JSON 头（含 `len`），**紧跟**恰好 `len` 字节原始数据，随后一个 `\n`。
- 所有消息都带 `"v":1`。设备收到 `v` 不等于 1 的消息时回复 `err` 并丢弃该消息。

## 2. 主机 → 设备

### 2.1 hello（可选，握手）

```json
{"v":1,"type":"hello","host":"qoder-desktop"}
```

`host` 只是主机自报身份，设备不解析；设备收到 `hello` 后回 `ready`。设备对不认识的消息类型一律忽略。

### 2.2 state（状态帧，高频）

```json
{"v":1,"type":"state","action":"running","label":"Qoder · 进行中",
 "counts":{"error":0,"running":2,"waiting":1,"done":5},
 "services":{"up":3,"total":3,"ok":true},"epoch":1700000000,"tz":480}
```

| 字段 | 类型 | 必填 | 说明 |
|---|---|---|---|
| `action` | string | 否 | `idle` / `running` / `waiting` / `failed`。缺省时设备按 `counts` 自行推导 |
| `label` | string | 否 | 短标签，最长 24 个字符，超长截断 |
| `counts` | object | 是 | `error` / `running` / `waiting` / `done` 四个非负整数 |
| `services` | object | 否 | **已废弃**，设备不再解析也不显示。主机可继续发送以兼容旧固件 |
| `epoch` | int | 否 | Unix 秒（UTC）。设备以它为基准用本地定时器推算顶栏时间；缺省或 0 时隐藏时间 |
| `tz` | int | 否 | 相对 UTC 的分钟偏移（东八区为 480）。缺省按 0 处理，即显示 UTC |

**动作推导规则**（`action` 缺省时）：`error>0`→`failed`；否则 `running>0`→`running`；否则 `waiting>0`→`waiting`；否则 `idle`。与主机 `pet-renderer.js` 的映射一致。

### 2.3 sys（桥接机资源，面板 1）

```json
{"v":1,"type":"sys","cpu":{"pct":37,"cores":16},
 "mem":{"pct":62,"used_mb":12288,"total_mb":16384},
 "gpu":{"ok":true,"pct":81,"vram_used_mb":6144,"vram_total_mb":8192,"temp":72,"power":215}}
```

| 字段 | 类型 | 说明 |
|---|---|---|
| `cpu.pct` | int | CPU 占用 0..100，超出按 100 截断 |
| `cpu.cores` | int | 逻辑核心数 |
| `mem.pct` | int | 内存占用 0..100 |
| `mem.used_mb` / `total_mb` | int | 已用 / 总量，单位 MB（**不要传字节**，单行 JSON 走 `uint32` 解析会溢出） |
| `gpu.ok` | bool | `false` 时设备把 GPU 与 VRAM 两张卡片显示为 `N/A`，其余 GPU 字段忽略 |
| `gpu.pct` | int | GPU 占用 0..100 |
| `gpu.vram_used_mb` / `vram_total_mb` | int | 显存已用 / 总量，单位 MB。**没有 `vram_pct` 字段**：设备自己按 `used/total` 折算成百分比，`total_mb` 为 0 时 VRAM 卡显示 `N/A` |
| `gpu.temp` | int | 温度，摄氏度 |
| `gpu.power` | int | 功耗，瓦 |

面板 1 是 2×2 四张环形进度卡（CPU / MEM / GPU / VRAM），环按占用率着色：≥90 红、≥70 黄、其余绿，
中心显示百分比数字。主机建议 3s 一帧（与采样节拍一致）。设备超过 15s 未收到 `sys` 时把四张卡片回落到占位 `N/A`，
**不触发** §6 的断连降亮与熄屏——那两条规则只认 `state`。

### 2.4 svc（被监控服务，面板 2）

```json
{"v":1,"type":"svc","up":2,"total":3,
 "items":[{"tag":"AP","icon":"api","state":1,"ms":42},
          {"tag":"DB","icon":"db","state":0,"ms":0},
          {"tag":"WB","state":2,"ms":0}]}
```

| 字段 | 类型 | 说明 |
|---|---|---|
| `up` / `total` | int | 汇总：在线数 / 总数，显示在面板顶部 |
| `items[].tag` | string | 服务标识，取服务 key 的**前 2 个字符大写 ASCII**；同一帧内撞车的整组扩到 3 个字符。设备最多保留 3 个字符 |
| `items[].icon` | string | 图标 key，最长 7 个字符，对应 §2.11 下发的位图。缺省或设备尚未缓存时该格只显示 `tag` |
| `items[].state` | int | `0` = down（红），`1` = up（绿），`2` = disabled（灰） |
| `items[].ms` | int | 延迟毫秒数；`state` 不为 1 时设备不显示该值 |

设备按 3×3 九宫格显示，**最多 9 条**；超出部分由主机先按"异常优先、再按原序"截断，
`up`/`total` 仍报真实总数。每格是"图标 + 2~3 字符标识 + 状态文字"，图标与状态文字按 `state` 着色
（绿 / 红 / 灰），卡片底色不变。面板 2 全 ASCII，不占用设备的中文字形缓存。

设备收到 `svc` 后会检查每个 `icon` key 是否已缓存，缺的会发 `icon.req`（见 §3），同一个 key 只请求一次。

主机建议 10s 一帧（与探活节拍一致）。设备超过 30s 未收到 `svc` 时清空九宫格。

### 2.5 面板按需推送

设备切换面板时上报：

```json
{"v":1,"type":"panel","idx":1}
```

`idx`：`0` = 宠物与 3 态计数，`1` = 桥接机资源，`2` = 服务状态，`3` = 今日统计，`4` = 全息棱镜。主机收到后**立即补推一帧**该面板
需要的数据，并只维持该面板的周期推送：

| 面板 | 主机推送 |
|---|---|
| 0 | 只 `state` |
| 1 | `state` + `sys` |
| 2 | `state` + `svc` + `model` |
| 3 | `state` + `daily` |
| 4 | 只 `state`（全息棱镜时钟与状态配色） |

`state` 始终推送——它是 §6 断连判定的唯一依据。

### 2.6 atlas.begin（图集开始）

```json
{"v":1,"type":"atlas.begin","pet":"bamboo","w":192,"h":208,"frames":57,
 "bytes":4552704,"crc":3405691582,
 "actions":[{"name":"idle","first":0,"count":6,"fps":8},
            {"name":"running","first":6,"count":8,"fps":12}]}
```

| 字段 | 说明 |
|---|---|
| `pet` | 桌宠 ID，最长 23 字符 |
| `w` / `h` | v1 固定 192×208，不符则拒绝 |
| `frames` | 总帧数，≤ 分区容量 |
| `bytes` | 必须等于 `frames × w × h × 2` |
| `crc` | 整只图集的 CRC-32 |
| `actions` | 动作名 → 起始帧序号、帧数、帧率。设备不硬编码行号；带 `typing` 动作时打字互动才播左右爪敲键盘（见 §2.14） |

设备校验通过后擦除图集分区并回复 `ack`；否则回复 `err` 且**保持旧图集不变**。
上传开始后设备进入"上传中"：主循环停掉动画、桌宠区保留上一帧，直到 `atlas.commit` 或放弃上传（见 §6）。

### 2.7 atlas.chunk（数据块）

```json
{"v":1,"type":"atlas.chunk","seq":0,"offset":0,"len":4096,"crc":1234567890}
```

紧跟 `len` 字节 RGB565 原始数据（`len` 建议 4096，上限 4096，且 `offset` 必须按 4096 对齐）。

- `offset` 必须等于 `seq × len`（末块可短）。
- 设备对收到的 `len` 字节算 CRC-32，与 `crc` 比对。
- 一致 → 写入 Flash 并回复 `ack`；不一致 → 丢弃该块并回复 `nack`，主机**只重发该块**。
- 设备在二进制模式下严格消费 `len` 字节再期待 `\n`，以此保持同步。

### 2.8 atlas.commit（图集提交）

```json
{"v":1,"type":"atlas.commit","crc":3405691582}
```

设备回读整只图集校验 CRC，通过后写入清单并回复 `ready`；失败回复 `err` 并保留旧图集。

### 2.9 ping

```json
{"v":1,"type":"ping"}
```

### 2.10 glyph.begin / glyph.chunk / glyph.commit（字形下发）

设备不内置中文字库。ASCII 与数字由设备内置的思源黑体子集（`noto_24`）渲染，中文字形由主机按需下发，
存放在设备 RAM 缓存中（最多 32 个字形，每个位图最大 24×32 A8 = 768 B）。

```json
{"v":1,"type":"glyph.begin","size":24,"count":2,"bytes":1344,"crc":1234567890,
 "glyphs":[{"cp":36827,"adv":24,"w":24,"h":28,"ofs_x":0,"ofs_y":-7,"offset":0},
           {"cp":34892,"adv":24,"w":24,"h":28,"ofs_x":0,"ofs_y":-7,"offset":672}]}
```

| 字段 | 说明 |
|---|---|
| `size` | 字形框宽度（字号），v1 固定 24 |
| `count` | 字形个数，≤ 32 |
| `bytes` | 字形数据总长，必须等于各字形 `w×h` 之和 |
| `glyphs[].cp` | Unicode 码点 |
| `glyphs[].adv` | 步进宽度（像素） |
| `glyphs[].w` | 位图宽，≤ `size` |
| `glyphs[].h` | 位图高，≤ `ready.font.glyph_h_max`（当前 32）。**必须高于字号**：汉字墨迹会高出基线约 21px，画布只有 24 行会把顶部裁掉 |
| `glyphs[].ofs_x` / `ofs_y` | 位图相对基线的偏移，`ofs_y` 为负表示下沉 |
| `glyphs[].offset` | 该字形位图在数据块中的起始偏移 |

随后是 `glyph.chunk`（与 `atlas.chunk` 同构：4096 对齐、逐块 CRC、ACK/NACK），
最后 `glyph.commit`。**注意**：`begin` 会先清空旧字形缓存，上传中断期间中文会显示为缺字；
提交成功后设备会重新扫描，仍缺会再请求一次（标签没变且缓存已满时不再重复请求）。

主机渲染字形时必须使用 `ready` 里上报的 `font.base_line`：把基线画在画布
`y = h - base_line` 处，并上报 `ofs_y = -base_line`。画布高度 `h` 按这批字形里最高的墨迹取
（思源黑体 24px 约 28 行），不要写死成字号。

### 2.11 icon（服务图标下发）

面板 2 的图标是主机下发的**单色 A8 蒙版**（40×40，`0xFF` 为不透明），设备按服务状态着色，
所以主机只要给形状，不用管颜色。图标存在设备 RAM 缓存里（最多 12 个 key，共约 19KB）。

```json
{"v":1,"type":"icon","seq":0,"key":"api","len":1600,"crc":1234567890}
```

紧跟 **1600 字节** A8 位图（行优先，原点在左上角），随后一个 `\n`。

| 字段 | 说明 |
|---|---|
| `key` | 图标 key，最长 7 个字符，与 `svc.items[].icon` 对应。**必须唯一**：同 key 会覆盖缓存里的旧位图 |
| `len` | 必须等于 `ready.icon.size²`（当前 1600），不符回复 `err(badfield)` |
| `crc` | 1600 字节的 CRC-32 |

- 校验通过 → 存入缓存并回复 `ack`；CRC 不符 → `nack(crc)`；缓存满且 key 不在里面 → `nack(full)`。
- 图标不分块，也没有 `begin` / `commit`：一条消息发完一个图标。仍按 stop-and-wait，发完等 `ack` 再发下一个。
- 图标到货后设备会重画面板 2，主机不需要重发 `svc`。
- 缓存满时主机应改用新的 key 或减少服务条目，设备不会自动淘汰旧图标。

### 2.12 skin.fail（皮肤不可用）

```json
{"v":1,"type":"skin.fail","pet":"gpt","reason":"missing"}
```

| 字段 | 说明 |
|---|---|
| `pet` | 设备请求的皮肤名，对应 `skin.select.pet` |
| `reason` | 可选，主机自报原因（如 `missing`）。设备不解析，只记日志 |

主机推不了设备请求的皮肤时**必须**回这条消息，否则设备会一直停在"推送中"。
设备收到后清掉待推送标记、设置页状态显示 `No skin`，当前形象不变；
`pet` 与设备当前请求不一致时忽略（迟到的应答不该清掉新的请求）。
主机主动推送图集不需要这条消息：`atlas.commit` 成功即表示切换完成。

### 2.13 notify（一次性事件提醒气泡）

```json
{"v":1,"type":"notify","level":"warn","title":"Agent","body":"Need approval","ttl":8,"sound":true}
```

| 字段 | 类型 | 必填 | 说明 |
|---|---|---|---|
| `level` | string | 否 | `info`（默认，蓝）/ `warn`（黄）/ `error`（红）/ `ok`（绿） |
| `title` | string | 否 | 标题，最长 31 字节 |
| `body` | string | 否 | 正文，最长 63 字节；`title` 与 `body` 同时为空时忽略 |
| `ttl` | int | 否 | 自动消失秒数（0..600，默认 8；0 表示需点击气泡手动消除） |
| `sound` | bool | 否 | 是否播放对应级别提示音（默认 `true`） |

设备收到后唤醒屏幕，在屏幕顶部弹出圆角提醒气泡（点击即消），并按 `level` 播放提示音（静音或盖屏时不响）。文案支持 ASCII 与已缓存中文字形。

### 2.14 typing（主机打字状态互动）

```json
{"v":1,"type":"typing","cps":6,"ch":"a"}
```

| 字段 | 类型 | 必填 | 说明 |
|---|---|---|---|
| `cps` | int | 是 | 当前每秒按键速率（0..30）。`>0` 表示正在打字，`0` 表示停打 |
| `ch` | string | 否 | **字段存在即代表一次按键**（值可以为空串或非法）。值为 1..3 个可打印字符（0x20..0x7E）时显示键帽，空格 / 回车 / 退格 / Tab 用 `SPC` / `ENT` / `BSP` / `TAB` 兜底；空串或非法值时设备仍步进 2 帧但不显示键帽。字段缺失表示只是手速心跳，设备不逐键步进。带 `ch` 的消息必须 `cps > 0` |

打字互动是**最高优先级**，与会话四态无关：只要 `cps > 0` 且未超时，设备就切到图集里的 `typing` 动作
（无则回退 `running` / `waving`），并按 `cps` 动态缩放播放帧率（8..22 fps），期间会话动作变化不改画面；
收到 `cps:0` 或超过 1.5s 未收到新 `typing` 消息后恢复**当前**会话动作与默认帧率。主机建议打字期间每 150ms 发送一次。

**逐键同步**：带 `ch` 字段的消息表示"刚按下一次键"（字段存在即可，值可为空），主机应在每次按键时立即发一条（仍带当前 `cps`）。
设备收到后立刻渲染下一帧拍下帧（偶数帧）并与上一次左右交替（限速 30 次/秒，积压封顶）；`ch` 有可显示字符时在桌宠区显示带尾巴的气泡（跟着当次拍下的爪子左右换边），600ms 无新按键自动隐藏。
`typing` 动作的帧序约定为「拍下 / 抬起」交替（left, idle, right, idle），跳 2 帧保证每键都是一次拍下、爪子左右交替；
不符合该约定的图集照样能用，只是逐键时看起来像快放循环。不带 `ch` 字段的消息只更新手速（行为与老主机完全一致）。

### 2.15 model（当前模型档案，面板 2）

```json
{"v":1,"type":"model","profile":"remote27b","model":"qwen3.8-27b"}
```

| 字段 | 类型 | 说明 |
|---|---|---|
| `profile` | string | 转发器运行态档案名，最长 15 个 ASCII 字符，超长截断 |
| `model` | string | 转发器运行态模型名，最长 31 个 ASCII 字符，超长截断 |

主机从 LLM 转发器的 `/healthz` 取这两个值（profile 在转发器进程启动时固化，是「当前生效模型」的唯一权威源），
与 `svc` 同一节拍推送，显示在面板 2 九宫格下方那一行。两者都拿不到时主机发空串，设备显示 `--`。

这一行全 ASCII，用设备内置的 `noto_24`（覆盖 0x20-0x7E）渲染，不占用设备的 32 个字形缓存。
设备超过 30s 未收到 `model` 时该行回落到占位 `--`，不触发 §6 的断连降亮与熄屏——那两条规则只认 `state`。

### 2.16 screen（主机联动息屏 / 唤醒）

```json
{"v":1,"type":"screen","on":false}
```

| 字段 | 类型 | 必填 | 说明 |
|---|---|---|---|
| `on` | bool | 是 | `false` = 立即息屏（主屏锁屏 / 休眠 / 关机）；`true` = 立即唤醒亮屏（解锁 / 恢复）。缺省或非布尔值时设备回复 `err(badfield)` |

- 息屏期间用户仍可通过触摸屏幕、按电源键或 IMU 手势临时唤醒；主机解锁/恢复时发送 `on:true` 会自动唤醒。
- 主机发送 `on:false` 后应暂停推送 `state` / `sys` / `svc` / `model` / `typing` / `notify`，避免 `on_state()` / `notify` 重新点亮或重置空闲计时；恢复时发送 `on:true` 并补推一帧 `state`。

### 2.17 daily（今日 Agent 统计，面板 3）

```json
{"v":1,"type":"daily","done":18,"tokens_in":142300,"tokens_out":38400,"active_min":135,"cost_cents":42}
```

| 字段 | 类型 | 必填 | 说明 |
|---|---|---|---|
| `done` | int | 否 | 今日已完成任务/会话数（非负整数） |
| `tokens_in` | int | 否 | 今日输入 Token 总量（`uint32`） |
| `tokens_out` | int | 否 | 今日输出 Token 总量（`uint32`） |
| `active_min` | int | 否 | 今日 Agent 累计活跃时长（分钟） |
| `cost_cents` | int | 否 | 今日估算费用（美分，如 `42` 显示为 `$0.42`；缺省或 `<0` 时显示 `--`） |

面板 3 展示「今日完成数（大号）+ 今日 Token 总量与输入/输出比例条 + 活跃时长 + 估算费用」；离线或电池独立时顶部自动突出 RTC 时钟 `HH:MM`。主机建议 10s 一帧（与 `svc` 同节拍），切入面板 3 时立即补推一帧。设备超过 30s 未收到 `daily` 时数值保留但标为离线占位 `--`（不触发 §6 断连降亮与熄屏）。

## 3. 设备 → 主机

| 消息 | 示例 | 说明 |
|---|---|---|
| `ready` | `{"v":1,"type":"ready","fw":"0.1.0","proto":1,"pet":"bamboo","atlas_crc":3405691582,"font":{"size":24,"line_height":30,"base_line":7,"glyph_h_max":32},"icon":{"size":40,"max":12}}` | 开机、握手或图集/字形提交成功后发送。主机据 `pet`/`atlas_crc` 判断是否需要重新下发图集；无图集时 `pet` 为空串、`atlas_crc` 为 0。`font` 是设备字体度量，主机渲染字形时要用；`glyph_h_max` 是字形画布高度上限。`icon.size` 是图标边长（字节数 = `size²`），`icon.max` 是缓存槽数 |
| `glyph.req` | `{"v":1,"type":"glyph.req","chars":[36827,34892,20013]}` | 设备发现缺字时，请求**固定文案 + 当前标签用到的全部中文字形**（不只缺的），因为 `glyph.begin` 会清空缓存；主机应整批下发 |
| `icon.req` | `{"v":1,"type":"icon.req","keys":["api","db"]}` | 设备在 `svc` 里见到未缓存的 `icon` key 时请求对应位图（按 §2.11 下发）。同一个 key 在一次主机会话内只请求一次；设备应答 `hello` 后会重新允许请求 |
| `skin.select` | `{"v":1,"type":"skin.select","pet":"bamboo"}` | 设备请求主机推送指定皮肤图集：顶栏下拉菜单 → 设置 → 点选皮肤，或"换肤"磁贴轮换到下一个皮肤时发送；未连接主机时设备只提示"未连接"、不发这条消息。主机应从皮肤目录取同名图集，按 `atlas.begin` / `atlas.chunk` / `atlas.commit` 整只下发；设备收到新图集后更新当前皮肤并结束"同步中"状态。主机没有该皮肤时必须回 `skin.fail`（§2.12） |
| `panel` | `{"v":1,"type":"panel","idx":1}` | 设备上报当前面板（开机发一次 `idx:0`，之后每次切换都发，**应答 `hello` 时也会重发**）。主机据此开关 `sys` / `svc` 推送，见 §2.5 |
| `ack` | `{"v":1,"type":"ack","seq":0}` | 块校验通过 |
| `nack` | `{"v":1,"type":"nack","seq":0,"reason":"crc","expected":1234567890,"got":987654321}` | 块失败，`reason` 取 `crc` / `flash` / `timeout` / `full` |
| `err` | `{"v":1,"type":"err","reason":"badjson"}` | 协议错误，`reason` 取值见下 |
| `pong` | `{"v":1,"type":"pong"}` | 响应 ping |
| `log` | `{"v":1,"type":"log","level":"info","msg":"..."}` | 设备日志，便于主机侧排障。屏幕状态变化时固定发 `screen=active\|dim\|off on=<亮屏秒数>` |

`err.reason` 取值：`badjson`、`badversion`、`badfield`、`toobig`、`noatlas`、`crc`、`flash`。

## 4. 校验与流控

单行 JSON 上限 **4096 字节**（满载 `glyph.begin` 实测 2367 字节、真实桌宠的 `atlas.begin`
实测 551 字节），超过即 `err(toobig)`；块数据不受此限制。

- 校验算法：**CRC-32/IEEE**（与 zlib、PNG 相同），覆盖原始载荷字节。
- 流控：逐块 **stop-and-wait**——主机发一块，等 `ack` 后再发下一块。4.34MB / 4KB ≈ 1111 块。
- 预期耗时：每块要先擦除一个 4KB 扇区（NOR 扇区擦除约数十毫秒）再写入，整只图集下发约需 **1 分钟**量级。
  这是换桌宠时的一次性开销，动画播放不依赖链路。
- 未知字段一律忽略（向前兼容）；只增不改，破坏性变更升 `v`。

## 5. 图集在 Flash 中的布局

分区名 `pet`，数据分区。首 4KB 存清单，其后存帧数据。

| 偏移 | 内容 |
|---|---|
| `0x0000` | 清单：magic、版本、pet 名、w、h、frames、动作表、整集 CRC |
| `0x1000` | 第 0 帧 |
| `0x1000 + i × w×h×2` | 第 i 帧（RGB565，**高位字节在前**，行优先，原点在左上角） |

帧数据字节序必须与面板一致：固件把 LVGL 显示格式设为 `CONFIG_LV_COLOR_FORMAT_RGB565_SWAPPED=y`
（RGB565 Big-endian），图集帧按 `LV_COLOR_FORMAT_RGB565_SWAPPED` 直接贴图、不做逐像素转换，
因此主机转码时每个像素先写高字节再写低字节。

## 6. 异常与看门狗

| 场景 | 设备行为 |
|---|---|
| 超过 30s 未收到有效 `state` | 显示"未连接"，亮度降到 30% |
| 超过 5min 未收到有效 `state` | 关屏（CO5300 Display Off），触摸/按键/新状态唤醒 |
| 主机重连 | 设备保留 Flash 中的图集；`hello` 后回复 `ready`，主机比对 `atlas_crc` 决定是否重传 |
| CRC 失败 | 丢弃该块，回复 `nack`，不影响已写入部分 |
| 图集上传无进展 | `atlas.begin` 之后连续 15s 没收到任何 `atlas.chunk` / `atlas.commit`，设备放弃本次上传并上报 `log`；清单已在 `begin` 时擦除，等同于没有图集，主机需重新 `atlas.begin` 整只重传 |
| 块数据超时 | 收到 `atlas.chunk` 头后 2s 内未收满 `len` 字节，放弃该块并回复 `nack(timeout)`，链路回到行解析 |
| 动作切换 | 先清空桌宠区再绘制新动作首帧，避免残影 |
| 未知动作名 | 回退到 `idle`，发 `log` 提示 |
| 任务卡死 | 启用硬件看门狗（TWDT），超时复位 |
