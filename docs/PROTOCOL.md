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
| `services` | object | 是 | `up`、`total` 非负整数；`ok` 布尔 |
| `epoch` | int | 否 | Unix 秒（UTC）。设备以它为基准用本地定时器推算顶栏时间；缺省或 0 时隐藏时间 |
| `tz` | int | 否 | 相对 UTC 的分钟偏移（东八区为 480）。缺省按 0 处理，即显示 UTC |

**动作推导规则**（`action` 缺省时）：`error>0`→`failed`；否则 `running>0`→`running`；否则 `waiting>0`→`waiting`；否则 `idle`。与主机 `pet-renderer.js` 的映射一致。

### 2.3 atlas.begin（图集开始）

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
| `actions` | 动作名 → 起始帧序号、帧数、帧率。设备不硬编码行号 |

设备校验通过后擦除图集分区并回复 `ack`；否则回复 `err` 且**保持旧图集不变**。

### 2.4 atlas.chunk（数据块）

```json
{"v":1,"type":"atlas.chunk","seq":0,"offset":0,"len":4096,"crc":1234567890}
```

紧跟 `len` 字节 RGB565 原始数据（`len` 建议 4096，上限 4096，且 `offset` 必须按 4096 对齐）。

- `offset` 必须等于 `seq × len`（末块可短）。
- 设备对收到的 `len` 字节算 CRC-32，与 `crc` 比对。
- 一致 → 写入 Flash 并回复 `ack`；不一致 → 丢弃该块并回复 `nack`，主机**只重发该块**。
- 设备在二进制模式下严格消费 `len` 字节再期待 `\n`，以此保持同步。

### 2.5 atlas.commit（图集提交）

```json
{"v":1,"type":"atlas.commit","crc":3405691582}
```

设备回读整只图集校验 CRC，通过后写入清单并回复 `ready`；失败回复 `err` 并保留旧图集。

### 2.6 ping

```json
{"v":1,"type":"ping"}
```

### 2.7 glyph.begin / glyph.chunk / glyph.commit（字形下发）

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

## 3. 设备 → 主机

| 消息 | 示例 | 说明 |
|---|---|---|
| `ready` | `{"v":1,"type":"ready","fw":"0.1.0","proto":1,"pet":"bamboo","atlas_crc":3405691582,"font":{"size":24,"line_height":30,"base_line":7,"glyph_h_max":32}}` | 开机、握手或图集/字形提交成功后发送。主机据 `pet`/`atlas_crc` 判断是否需要重新下发图集；无图集时 `pet` 为空串、`atlas_crc` 为 0。`font` 是设备字体度量，主机渲染字形时要用；`glyph_h_max` 是字形画布高度上限 |
| `glyph.req` | `{"v":1,"type":"glyph.req","chars":[36827,34892,20013]}` | 设备发现缺字时，请求**固定文案 + 当前标签用到的全部中文字形**（不只缺的），因为 `glyph.begin` 会清空缓存；主机应整批下发 |
| `skin.select` | `{"v":1,"type":"skin.select","pet":"bamboo"}` | 设备请求主机推送指定皮肤图集：顶栏下拉菜单 → 设置 → 点选皮肤，或"换肤"磁贴轮换到下一个皮肤时发送；未连接主机时设备只提示"未连接"、不发这条消息。主机应从皮肤目录取同名图集，按 `atlas.begin` / `atlas.chunk` / `atlas.commit` 整只下发；设备收到新图集后更新当前皮肤并结束"同步中"状态 |
| `ack` | `{"v":1,"type":"ack","seq":0}` | 块校验通过 |
| `nack` | `{"v":1,"type":"nack","seq":0,"reason":"crc","expected":1234567890,"got":987654321}` | 块失败，`reason` 取 `crc` / `flash` / `timeout` |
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
| 块数据超时 | 收到 `atlas.chunk` 头后 2s 内未收满 `len` 字节，放弃该块并回复 `nack(timeout)`，链路回到行解析 |
| 动作切换 | 先清空桌宠区再绘制新动作首帧，避免残影 |
| 未知动作名 | 回退到 `idle`，发 `log` 提示 |
| 任务卡死 | 启用硬件看门狗（TWDT），超时复位 |
