# 主机接入指南

给主机侧桥接（串口 → 设备）写的接入说明。字段与示例的权威定义在
[PROTOCOL.md](PROTOCOL.md)，这里讲**怎么接、踩过哪些坑**。

本仓库里的 `tools/pet_smoke.py` 是一份可运行的参考实现：不接板子时用
`python tools/pet_smoke.py --fake --atlas` 走假设备联调。

## 1. 链路

- 设备是 ESP32-C6，**没有 USB-OTG**，CDC 来自片上 USB Serial/JTAG。波特率是名义值
  （主机按 921600 打开即可），吞吐取决于设备驱动缓冲、主机写块大小与流控。
- 协议是**一行一条 JSON**，块数据紧跟在 `atlas.chunk` / `glyph.chunk` 头之后。
- 单行 JSON 上限 **4096 字节**，超过设备回 `err(toobig)`。
- 设备对不认识的 `type` 一律忽略；`v` 必须是 1，否则 `err(badversion)`。

## 2. 握手

```
主机 → {"v":1,"type":"hello","host":"<自报身份>"}
设备 → {"v":1,"type":"ready","fw":"0.1.0","proto":1,"pet":"bamboo",
        "atlas_crc":3405691582,
        "font":{"size":24,"line_height":30,"base_line":7,"glyph_h_max":32}}
```

- 设备开机、握手、图集/字形提交成功都会发 `ready`。
- 用 `pet` + `atlas_crc` 判断要不要重传图集：与本地转码结果一致就跳过。
- `font` 是设备字体度量，渲染中文字形必须用（见 §5）。

## 3. 状态帧

```json
{"v":1,"type":"state","action":"running","label":"Qoder · 进行中",
 "counts":{"error":0,"running":2,"waiting":1,"done":5},
 "services":{"up":3,"total":3,"ok":true},"epoch":1700000000,"tz":480}
```

- `label` 最长 39 字节，超长设备会截断；顶栏放不下时显示省略号。
- `action` 可省略，设备按 `counts` 推导（error→failed 优先，其次 running、waiting，否则 idle）。
- `epoch`（UTC 秒）+ `tz`（分钟偏移，东八区 480）用于顶栏时间；不给 `epoch` 就不显示时间。
- 建议 1–3 秒一帧；超过 30 秒没收到有效 `state`，设备显示"未连接"并降亮，5 分钟熄屏。

## 4. 图集下发

设备不能解码 WebP/GIF，换桌宠必须由主机转码：

```cmd
python tools\make_atlas.py --pet-dir <主机桌宠目录>
python tools\pet_smoke.py --port COM5 --atlas-file tools\out\<pet>
```

- 产物是 `<pet>.bin`（原始帧，RGB565 **高位字节在前**、行优先、帧序即图集帧序）
  和 `<pet>.json`（`atlas.begin` 的字段）。
- **精灵图行序不固定**：同一批桌宠里就存在两种尾行顺序，脚本按 `previews/*.gif`
  的内容逐帧比对后做全局指派，不要自己写死行序。
- 帧带透明通道，设备帧格式没有 alpha，脚本把透明像素合成到桌宠底板色 `#101010`。
- 帧尺寸固定 192×208；`bytes` 必须等于 `frames × 192 × 208 × 2`。
- 分块规则（设备会校验）：
  - 每块 `len ≤ 4096`，`offset` 必须 4096 对齐；
  - 除最后一块外必须正好 4096 字节（覆盖整扇区），最后一块可以不足；
  - 逐块带 CRC-32/IEEE，设备回 `ack(seq)` 或 `nack(seq, reason, expected, got)`；
  - 收到块头后 2 秒内没收满 `len` 字节，设备回 `nack(timeout)`，链路回到行解析。
- 失败重试：按 `nack` 的 `seq` 重发该块；`err` 表示这条消息本身有问题，别重发。
- 全部块 ACK 后发 `atlas.commit`（带整只图集的 CRC），设备回 `ready`；
  CRC 不对会回 `err(crc)`，需要整只重传。
- **主机可以主动换形象**：不必等设备的 `skin.select`，`atlas.begin` 不校验设备是否请求过。
  推之前先看 `ready.pet` / `ready.atlas_crc`，与本地图集一致就跳过。
- 设备请求的皮肤推不了时回 `{"v":1,"type":"skin.fail","pet":"<名字>","reason":"missing"}`，
  否则设备会一直停在"推送中"。
- `atlas.begin` 之后 15s 内没有任何块进展，设备会放弃上传并上报 `log`
  （清单已在 `begin` 时擦除，等同于没有图集），需要重新 `atlas.begin` 整只重传。

## 5. 中文字形

设备不内置中文字库，ASCII 与数字用内置的思源黑体子集（`noto_24`），中文由主机渲染后下发。

**渲染规则**（照做，否则字形会错位或被裁）：

1. 字体用**思源黑体 Medium**（`C:\Windows\Fonts\NotoSansSC-VF.ttf`，可变字体要固定字重）。
2. 画布宽度 = `ready.font.size`（24），**高度按这批字形里最高的墨迹取**
   （思源黑体 24px 实测 28 行），不要写死成字号——汉字墨迹会高出基线约 21px，
   画布只有 24 行会把顶部裁掉。高度上限是 `ready.font.glyph_h_max`（32）。
3. 基线画在画布 `y = h - base_line` 处（`base_line` 取 `ready.font.base_line`）。
4. 每个字形上报 `adv`（步进宽度）、`w`、`h`、`ofs_x = 0`、`ofs_y = -base_line`、
   `offset`（在数据块里的起始偏移）；`bytes` 必须等于各字形 `w×h` 之和。

**请求语义**（重要）：设备发现缺字时，`glyph.req.chars` 里是
**固定文案 + 当前标签用到的全部中文字形**（去重、固定文案优先、最多 32 个），
不是只请求缺的那几个——因为 `glyph.begin` 会**清空**字形缓存，只补缺的会把固定文案挤掉，
下一轮又反过来补，文字来回抖动。主机按请求整批下发即可。

流程：`glyph.req` → `glyph.begin`（带 `glyphs` 数组）→ `glyph.chunk`×N → `glyph.commit`。
提交成功后设备会重新扫描，仍缺会再请求一次。

## 6. 错误处理速查

| 设备回 | 含义 | 主机该做什么 |
|---|---|---|
| `ack` | 块校验通过 | 发下一块 |
| `nack` `crc` | 块数据 CRC 不对 | 重发该 `seq` |
| `nack` `flash` | 写入失败 | 重发该 `seq`，连续失败就整只重传 |
| `nack` `timeout` | 块数据没收全 | 重发该 `seq` |
| `err` `badjson` / `badversion` | 消息本身有问题 | 别重发，查自己的序列化与 `v` |
| `err` `badfield` | 字段或分块规则不对 | 别重发，对照本指南与 PROTOCOL |
| `err` `toobig` | 单行超 4096 字节或块超 4096 | 拆小再发 |
| `err` `noatlas` | 还没 `begin` 就发块 | 先发 `begin` |
| `err` `crc` / `flash` | 提交校验失败 | 整只重传 |
| `skin.fail` | 主机 → 设备：推不了设备请求的皮肤 | 设备据此结束"推送中"，当前形象不变 |
| `log` | 设备日志 | 打印即可；屏幕状态变化会发 `screen=active\|dim\|off on=<秒>` |

## 7. 联调与自检

```cmd
python tools\check_protocol.py   ; 文档与两端代码的消息类型、错误码是否一致
python tools\selftest.py         ; 主机脚本 ↔ 假设备全流程
python tools\pet_smoke.py --fake --atlas   ; 手动跑一遍假设备联调
```

`selftest.py` 验的是"主机脚本 ↔ 协议文档"这一层；固件本身（时序、Flash、显示）仍要真机验证。

## 8. 一次性提醒（notify）

字段定义见 [PROTOCOL.md](PROTOCOL.md) §2.13，这里只讲接入纪律：

- 这是**事件**不是状态：一次事件发一条，别混进 `state` 的周期节拍里。
- `title` 最长 31 字节、`body` 最长 63 字节，超长设备会截断；两者都空设备直接丢弃。
- **文案用 ASCII**：设备只为主机启动与 `state.label` 申请字形（`glyph.req`），**气泡文案不会触发申请**，
  而字形缓存只有 32 个（固定文案已占约 13 个）。中文或 emoji 正文会整段渲染成框框，
  细节请留在主机侧界面，板子只给一句 ASCII 提示。
- 气泡文案里的中文会触发 `glyph.req`，按 §5 整批下发字形；纯 ASCII 文案不占设备的 32 个字形缓存。
- **不要在图集 / 字形分块上传期间发**：上传是 stop-and-wait，插一行会把块数据打断。
  先丢弃这一条，或等 `commit` 之后再发。

## 9. 打字互动（typing）

设备只认 `cps`（0..30），主机侧拿到的往往是逐键事件（左爪 / 右爪 / 抬起 / 收起），
中间这一层聚合由主机做，参考实现是 `tools/pet_typing.py`：

- **聚合口径**：1 秒滑窗内的按键次数，夹到 0..30；只有"爪子拍下"算一次按键，抬起与收起不算。
- **发送节拍**：打字期间每 150ms 推一次；滑窗清空后补一条 `cps:0`。
  设备侧 1.5s 收不到新 `typing` 也会自动停打，所以漏发一两条不会卡住画面。
- **优先级**：打字是最高优先级，会盖住会话四态动作（与 PC 悬浮窗一致）；
  停打后设备恢复**当前**会话动作，不是回 `idle`。
- **左右爪敲键盘靠图集**：帧不在精灵表里，主机要把 `previews/typing-{left,idle,right}.png`
  按 `left → idle → right → idle` 的顺序转成 RGB565 帧，追加在整只图集末尾，
  并在 `atlas.begin.actions` 里加一条 `{"name":"typing","first":…,"count":4,"fps":…}`。
  缺任意一张就别加这条动作，设备会回退到 `running` / `waving`。
- **分区容量**：`pet` 分区 6MB，扣掉 4KB 清单后约 78 帧；57 帧基础动作 + 4 帧打字 = 61 帧。
- 和 §8 一样，分块上传期间不要插 `typing` 行。
