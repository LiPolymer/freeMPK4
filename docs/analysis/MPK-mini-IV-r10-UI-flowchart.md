# MPK mini IV r10 UI 流程图

基准为 `MPK-mini-IV-v1.43-reimplementation-r10.zip`。覆盖 LCD、面板菜单、快捷键、宿主画面、面板灯、截屏与 UI 设置保存。`Screen` 含 12 个状态，宿主画面和参数弹窗是主页上的显示分支。

## 1. 输入与输出总览

```mermaid
flowchart TD
    A["开机复位"] --> B["恢复预设、Pattern 与全局设置"]
    B --> C["进入主循环"]
    C --> D["更新 USB 状态和计时器"]
    D --> E["处理面板输入，再处理 USB MIDI"]
    E --> F["更新预设、页面、宿主归属与灯态"]
    F --> G["处理截屏请求并发送 USB MIDI 与 DIN 输出"]
    G --> H["到刷新点时更新面板灯与 LCD"]
    H --> I["执行待保存项目"]
    I --> C
```

| 状态 | 作用 | 变化入口 |
|---|---|---|
| `selected_`、`current_` | 当前预设及实时参数，决定基础模式、MIDI 路由和宿主配置 | 开机、面板选槽、SysEx |
| `screen_`、`field_`、`editing_` | 面板页面、当前项目和浏览／编辑状态 | 面板按键、旋钮和编码器。显式加载预设也会回主页 |
| `screenOwner_` | 主页上的宿主屏幕归属 | 宿主启用或释放、超时、换槽、USB 连线状态变化 |
| `temporaryMenu_`、`arpHeld_`、`repeatHeld_` | 临时菜单与按住键期间的快捷键状态 | ARP、Note Repeat 及组合操作 |

主循环先调用 `advance()`，再消费面板事件和宿主报文。面板灯每 5 ms 检查一次。LCD 距上次绘制至少 30 ms 且空闲时绘制，到点遇到屏幕忙会在后续循环重试。 [main.cpp](../../src/stock/main.cpp#L125)

## 2. 页面导航与调参

```mermaid
flowchart TD
    A{"按下 PLUGIN／DAW"}
    A -->|"同时按住 SHIFT"| B["打开 Load Program"]
    A -->|"普通按下"| C{"当前在主页？"}
    C -->|否| D["返回主页"]
    C -->|是| E{"当前是 Plugin 槽，或是 NKS 槽且 NKS 可用？"}
    E -->|是| F["加载 DAW 槽"]
    E -->|否| G{"NKS 可用？"}
    G -->|是| H["加载 NKS 槽"]
    G -->|否| I["加载 Plugin 槽"]
```

| 页面 | 入口 | 页面内可见内容或操作 |
|---|---|---|
| 主页 | 开机载入完成、加载预设或从菜单退出 | 槽位号、名称、`BPM` 或 `BPM EXT`，也可显示宿主画面 |
| Load Program | `SHIFT + PLUGIN/DAW` | 转编码器或 `−/+` 选 User 槽，按编码器载入 |
| Save To | User 预设下 `SHIFT + OCT+` | 选 User 槽，按编码器保存并载入目标槽 |
| Program Edit | User 预设下 `SHIFT + OCT−` | 显示 `Select a pad or knob`，按 Pad 或转旋钮选目标 |
| Pad Edit | Program Edit 或 Pad Edit 中按 Pad | `Note# → CC# → PC# → Off C → On C`，目标由 Bank 和 Pad 编号决定 |
| Knob Edit | Program Edit 或 Knob Edit 中转 K1–K8 | `CC# → LoVal → HiVal → Mode` |
| Global | `SHIFT + LOOP`，或 ARP 调参路径的 K8 | `MidiCh → PadCh → Oct → KTrns → Tempo → Taps → Aft → Toggle → FullVel → Trnspt → KbdCrv → KnobM → Sust → DINsrc` |
| Arp Setup | `SHIFT + ARP`、主页按住 ARP，或快捷调参 | `Enable → Mode → Div → Oct → Swing → Mutate → Mut% → Rnd% → Clock → Gate → Freeze → FrzCH# → Latch` |
| Note Repeat | `SHIFT + NOTE REPEAT`，或主页按住 NOTE REPEAT | `Enable → Div → Gate` |
| Chord Setup | `SHIFT + PAD 6`，再按一次同组合退出 | `Mode → Type → Key → Scale → Invert` |
| Scale Setup | `SHIFT + PAD 8`，再按一次同组合退出 | `Mode → Key → Scale → Non-S` |
| Pattern Edit | 按住 ARP，再按第 22 个琴键 | `Patt → View → Style → Length → Ac Amt → Patt# → Save?` |

```mermaid
flowchart TD
    A["转编码器、按 −/+ 或按下编码器"] --> B{"当前页面"}
    B -->|"Load Program 或 Save To"| C["移动 User 槽候选，按下确认加载或保存"]
    B -->|"有参数项目"| D{"操作类型"}
    D -->|"转动或 −/+"| E{"编辑中？"}
    E -->|否| F["移动到相邻项目并限位"]
    E -->|是| G["调整该项目并应用运行值"]
    D -->|"按下编码器"| H["进入编辑或结束编辑，处理适用的确认动作"]
    B -->|"在主页转编码器"| I["发送相对步进 CC 14"]
    B -->|"Program Edit"| J["等待 Pad 或 K1–K8 选目标"]
```

- `show()` 会把普通菜单回到第一项并结束编辑。Load／Save 的候选从当前 User 槽开始。当前为系统槽时从 `USER1` 开始。候选范围是 `USER1–USER13`。
- 普通菜单按一下编码器进入编辑，再按一下退出编辑。转动时即可改变运行值。Global 的 `PadCh` 在 DAW 和 Plugin 槽可浏览，但调整无效。`KnobM` 会一次设置全部八个旋钮。
- `Patt#` 或 `Save?` 已进入编辑时，按下编码器执行对应确认动作。Global 的 `Sust` 和 `DINsrc` 也在二次按下时记录持久化值。
- `Clock` 在 Arp Setup，使用 `Int / Ext`。Global 的 `Tempo` 调内部 BPM。 [controller.cpp · 页面入口](../../src/stock/controller.cpp#L681) · [参数定义与确认](../../src/stock/controller.cpp#L837)

## 3. 按住键、快捷调参与 Pattern

```mermaid
flowchart TD
    A{"按下 ARP 或 NOTE REPEAT"}
    A -->|"同时按住 SHIFT"| B["打开常驻菜单"]
    A -->|"普通按下"| C["标记按住与开始时间"]
    C --> D{"按下时在主页？"}
    D -->|是| E["打开对应临时菜单"]
    D -->|否| F["沿用当前页"]
    E --> G["按住期间可执行快捷键"]
    F --> G
    G --> H{"松开时未消费快捷键且短于 500 ms？"}
    H -->|是| I["切换 ARP 或 Note Repeat 开关"]
    H -->|否| J["检查临时页是否需要关闭"]
    I --> J
    J -->|"符合临时页退出条件"| K["返回主页"]
```

| 输入 | 动作 |
|---|---|
| 按住 ARP，琴键 1–8／9–15／16–19 | 分别选时值、琶音方向、八度数。编号从 1 开始 |
| 按住 ARP，琴键 20／21／22 | 打开并编辑 Swing、切换 Pattern 开关、进入 Pattern Edit |
| 按住 ARP，琴键 23／24／25 | 分别切换 Mutate、Freeze、Clock 源 |
| 按住 NOTE REPEAT，琴键 1–8／25 | 选时值或切换 Clock。临时 Note Repeat 页切 Clock 时会显示 Arp Setup 的 Clock 项 |
| 按住 ARP，或屏幕在 Arp Setup／Global，转 K1–K8 | `Div / Swing / Mode / Oct / Latch / Clock / Gate / Tempo`。各旋钮累计阈值依次是 `11 / 6 / 11 / 11 / 11 / 11 / 4 / 4` 步。反向会重置累计量，K8 跳到 Global 的 Tempo |
| `SHIFT + PAD 1–4` | 四个 Pad 都会发对应的 Shift Pad CC。Pad 2／3／4 同时切换 CC／Program Change／Note 模式 |
| `SHIFT + PAD 5／7` | 切换 Chord／Scale 开关 |
| `BANK`、`OCT−/+` | BANK 切换 A/B。OCT 调八度，双键同时按住时归零 |
| `LATCH`、`SHIFT + LATCH` | 切换琶音锁存、Pad 全力度 |
| `TAP`、`SHIFT + TAP` | 内部时钟下敲拍设速，Shift 组合切节拍器 |

```mermaid
flowchart TD
    A["Pattern Edit 中按 Pad"] --> B{"当前项是 Patt# 或 Save?"}
    B -->|是| C["按 Bank A/B 直接选择对应 Pattern 槽"]
    B -->|否| D{"当前 View"}
    D -->|Acc| E["该步在开、重音、关之间循环"]
    D -->|Sust| F["切换该步延音"]
    D -->|Ratch| G["切换该步 Ratchet"]
```

ARP 松开时，临时的 Arp Setup 和由 K8 打开的 Global 会退出。由 ARP＋琴键直接打开的 Pattern Edit 可留在屏幕上。切 Pattern 槽会先更新 UI 的编辑副本。启用 Pattern 且正在跑 ARP 时，播放用的副本在当前循环边界换入。 [controller.cpp · 琴键快捷键](../../src/stock/controller.cpp#L362) · [Pad 分派](../../src/stock/controller.cpp#L468) · [K1–K8 调参](../../src/stock/controller.cpp#L597) · [Pattern 播放切换](../../src/stock/controller.cpp#L1425)

## 4. 宿主归属与主页显示

| 当前预设 | 槽位索引 | 宿主配置编号 | USB 虚拟端口 | `0x2D` 查询结果 |
|---|---:|---:|---:|---:|
| DAW | 0 | 2 | 1 | 0 |
| Plugin／SIC | 1 | 1 | 2 | 1 |
| User | 2–14 | — | Main 0 | 2 |
| Plugin／NKS | 15 | 3 | 3 | 3 |

```mermaid
flowchart TD
    A{"宿主启用与状态命令"}
    A -->|"0x1C 有效启用"| B{"目标预设已加载？"}
    B -->|否| C["加载目标预设并返回主页"]
    B -->|是| D["保留当前页面和运行值"]
    C --> E["设置屏幕归属，刷新计时，回复状态"]
    D --> E
    A -->|"0x19 带配置编号"| F{"编号匹配当前预设？"}
    F -->|是| G["缓存名称时更新名称，设置归属并续期"]
    F -->|否| H["缓存随包名称或 NKS 可用状态"]
    A -->|"0x1C 释放"| I["清理对应配置的显示缓存和匹配的归属"]
    I -->|"释放当前 NKS"| J["回到 Plugin／SIC 槽"]
```

- 空 `0x19` 查询当前预设对应的宿主状态。屏幕已归属时，固件约每 2 s 向活跃端口发心跳，超过 7 s 无活动清除屏幕归属与该配置的显示缓存，继续使用当前演奏预设。
- `0x2D` 带值和 `0x62` 可显式加载预设。NKS 的 `0x2D` 查询值是 `3`，预设变化广播使用 `15`。`0x64` 写当前预设时也会执行载入应用并回主页。
- USB 连线状态变化会清除宿主缓存与 NKS 可用标志。切换不同预设会清掉上一宿主的可见名称、行和参数缓存。用于 SysEx 回复的名称在换槽时仍可读。
- 进入本地菜单会遮住宿主画面。宿主报文仍可更新缓存，退出菜单后，主页重新按当前归属选择画面。 [sysex.cpp · 宿主接管](../../src/stock/sysex.cpp#L147) · [controller.cpp · 计时](../../src/stock/controller.cpp#L1505)

```mermaid
flowchart TD
    A["生成本次 View"] --> B{"主页且当前预设匹配屏幕归属？"}
    B -->|否| C{"有本地菜单标题？"}
    C -->|是| D["画菜单、选槽或选控件提示"]
    C -->|否| E["画本地主页"]
    B -->|是| F["可见时采用宿主名称"]
    F --> G{"最近的旋钮参数有内容且弹窗未过期？"}
    G -->|是| H["绘制宿主参数弹窗"]
    G -->|否| I{"宿主有已绘制行？"}
    I -->|是| J["绘制宿主行，包括空白行背景"]
    I -->|否| E
```

弹窗计时从普通旋钮产生输出时开始，时长 1.5 s。表里对应旋钮的名称或值非空才显示。活跃宿主的 `0x15` 和空白 `0x10` 会立即结束弹窗。宿主行全部清为空后，只要仍有已绘制行，主页继续显示宿主行的背景。 [controller.cpp · View](../../src/stock/controller.cpp#L1019) · [panel.cpp · 显示优先级](../../src/stock/panel.cpp#L116)

## 5. 宿主行绘制、LCD 和截屏

| SysEx | 写入的 UI 状态 |
|---|---|
| `0x10` | 设置行字体，替换最多 32 字节正文。空文字也作为一次绘制 |
| `0x11` | 用调色板设置行前景色、背景色和居中对齐 |
| `0x14` | 设置行字体、对齐、前景色和背景色 |
| `0x15` | 按指定行号及 16／24 px 布局清空正文，沿用行背景色 |
| `0x1D` | 替换八个旋钮的参数名和值，每个字段 8 字节 |
| `0x71 / 0x72` | 排队请求当前 framebuffer 的分块截屏 |

```mermaid
flowchart TD
    A["收到有效的行正文、样式或清行命令"] --> B["更新对应宿主与行的元数据"]
    B --> C{"SIC／NKS 且新绘制带碰到其他行的旧字形？"}
    C -->|是| D["清空相交旧行的正文，保留行背景"]
    C -->|否| E["更新绘制序号与滚动计时"]
    D --> E
    E --> F["下一帧从旧到新逐行画背景和正文"]
```

行号从 0 开始，共 5 行。小字行高 16 px，字体放大时行高 24 px，起始 Y 为行号乘行高。超出 160 px 的正文暂停约 1.5 s 后以每 100 ms 一像素滚动。r10 用旧字形框的纵向范围判断相交。小字第 4 行覆盖 `y=48–63` 而裁到旧大字第 3 行时，旧正文整条失效，下一帧只绘制仍有效的正文。 [sysex.cpp · 重叠处理](../../src/stock/sysex.cpp#L125) · [panel.cpp · 行渲染](../../src/stock/panel.cpp#L126)

```mermaid
flowchart TD
    A["主循环检查截屏请求和 LCD 刷新"] --> B{"截屏正在发送？"}
    B -->|是| C["读取同一帧，按 30、30、20 行发送"]
    C --> D{"已排完三块或 USB 断开？"}
    D -->|否| H["下一循环继续发送"]
    D -->|是| E
    H --> A
    B -->|否| E{"距离上帧至少 30 ms 且显示空闲？"}
    E -->|否| A
    E -->|是| F["取得共享 framebuffer，清帧并生成 160×80 RGB565"]
    F --> G["SPI2 DMA 发送给 LCD"]
    G --> A
```

截屏期间暂停写 framebuffer，面板输入、宿主消息和面板灯仍由主循环处理。截图反映请求被服务时已绘制的帧。 [main.cpp · 显示调度](../../src/stock/main.cpp#L161) · [screen_dump.hpp](../../src/stock/screen_dump.hpp#L10) · [board.c · LCD DMA](../../src/hal/board.c#L289)

## 6. 按钮与 Pad 灯

```mermaid
flowchart TD
    A["每 5 ms 刷新面板灯"] --> B{"输出类型"}
    B -->|"Pad RGB"| C{"SHIFT 按住？"}
    C -->|是| D["显示 Pad 模式、Chord 和 Scale 状态"]
    C -->|否| E{"Pattern Edit？"}
    E -->|是| F["显示步进状态或槽位状态"]
    E -->|否| G{"有宿主颜色覆盖？"}
    G -->|是| H["按宿主颜色、按下状态和灯效计算"]
    G -->|否| I["按当前预设的按下或待机色显示"]
    B -->|"按钮 PWM"| J["BANK 与 PLUGIN／DAW 先判双色灯"]
    J --> K["其余按钮取宿主反馈或本地开关及闪烁状态"]
```

- 开机普通按钮先点亮为最大 PWM 的 1/16，载入预设后刷新 Bank、模式和 Pad 灯。BANK 与 PLUGIN／DAW 的双色输出单独计算。`SHIFT` 优先决定 Pad 指示，随后是 Pattern，再到宿主颜色覆盖及预设颜色。
- `0x70` 可从活跃 USB 端口写入 Pad 颜色。活跃端口上的 Note 反馈可控制按钮或与音高匹配的 Pad。按钮宿主灯有常亮、呼吸、闪烁和熄灭等状态，本地灯还反映八度、ARP、Note Repeat、Tap、Latch、Full Level 与 Shift。 [controller.cpp · 灯态与反馈](../../src/stock/controller.cpp#L1055) · [panel.cpp · 输出](../../src/stock/panel.cpp#L190)

## 7. UI 的保存边界

```mermaid
flowchart TD
    A{"面板确认或选择"}
    A -->|"Save To 确认"| B["标记目标 User 预设并载入该槽"]
    A -->|"加载预设"| C["当前槽变化，等待写入选择记录"]
    A -->|"Global 确认 Sust 或 DINsrc"| D["记录已确认的全局值"]
    A -->|"Pattern 换槽或确认 Save?"| E["标记 Pattern 槽位或 Pattern Bank 为待保存"]
    B --> F["主循环 storage_poll"]
    C --> F
    D --> F
    E --> F
    F --> G{"有写入完成且校验成功？"}
    G -->|是| H["核对已写快照，更新持久化状态"]
    G -->|未完成或失败| I["按存储状态继续轮询或重试"]
```

| 数据 | 持久化触发条件 |
|---|---|
| User 预设记录 | `Save To` 确认。用当前参数覆盖目标槽，保留该槽自己的名称 |
| 当前预设编号 | 当前槽与已保存槽不同 |
| `Sust`、`DINsrc` | 调整后按编码器结束编辑时确认 |
| Pattern Bank | 选中不同 Pattern 槽，或 `Save?` 选择 `Yes` 后确认。已编辑的 Pattern 内容在 `Yes` 确认时写回当前槽记录 |

等待存储空闲后，调度优先级为 User 预设记录 → 当前预设编号 → Global → Pattern Bank。启动读取时优先使用固件存储区，按数据类型回退原厂记录或工厂默认值。 [main.cpp · 存储服务](../../src/stock/main.cpp#L90) · [controller.cpp · 保存与载入](../../src/stock/controller.cpp#L204)
