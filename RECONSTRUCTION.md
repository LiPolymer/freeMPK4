# MPK mini IV v1.43 复刻记录 r3

这版把原 BSP 的自检程序替换为可以独立编译的 MPK mini IV 应用。原厂镜像只用于验证，以及在本地打包时提供配套的 bootloader 与设备配置页。编译后的应用从自己的 C++ 源码运行。

## 交付文件

| 路径 | 用途 |
| --- | --- |
| `src/stock/` | 演奏状态机、板载菜单、MIDI 路由、SysEx、预设与持久化 |
| `src/hal/`、`include/mpk4/` | 从所给 BSP 延伸的硬件抽象、USB 描述符与输入处理 |
| `release/firmware.elf` | ARM ELF，包含用于核对的符号 |
| `release/firmware.bin` | 裸应用，链接基址 `0x0800C000` |
| `release/mpk4_app_package.bin` | 给 `tools/mpk4_flash.py` 的应用包，结合原厂 v1.43 文件生成整片镜像 |
| `tools/verify_replica.py` | 离线执行参考镜像的指定 Thumb 函数，比较编译产物与协议行为 |
| `release/SHA256SUMS.txt` | 交付构建产物的 SHA-256 |

## 已对照的原厂行为

| 部分 | 对照结果 |
| --- | --- |
| USB 枚举资料 | 设备描述符、176 字节配置描述符、52 字节 HID 报告描述符和 11 个字符串匹配。保留 `09E8:005D`、`bcdDevice=0x0143` 和单位序列号。模拟 `SET_CONFIGURATION` 成功开启 HID `0x01/0x81` 和 MIDI `0x02/0x82`。 |
| USB MIDI 线缆 | 主机到设备包括 MIDI、DAW、Plugin、Software Control、DIN 五条。设备到主机前四条。DIN 线缆只向设备发送。 |
| 预设 | DAW、PLUGIN、USER1–USER13、NKS 共 16 槽，工厂预设 4,400 字节逐字节匹配。应用读原厂预设区与镜像区，新增修改写到 BSP 的事务式存储区。 |
| Pad | 1,024 个 10-bit 输入值的默认力度输出逐值匹配。启动阈值 209，释放阈值 62，峰值及最短释放间隔为 1,001 个 20 µs tick。128 项 RGB 数据匹配。应用实现了三种 Pad 模式、银行切换、Full Level 和通道或复音压力。 |
| SysEx | 对照设备识别、预设查询、旋钮名称、力度曲线、Bank/八度、状态、节拍、132 项原厂参数读取等响应。以相同 RGB565 测试画面比较 `0x71/0x72`，每条响应分 30、30、20 行发送。 |
| 宿主握手 | 34 个有状态的命令逐条比较四条输出线缆的字节。覆盖 DAW 启动、Plugin 预设名、NKS 进入和退出、屏幕交接、Pad 模式和旋钮模式查询。屏幕被宿主接管后的 2 秒心跳以及 7 秒无活动超时回包与原厂处理函数对照。Bitwig 脚本用到的屏幕行、8 组参数表、Pad 路由和 LED 另外经过主机测试。 |
| 演奏 | 1,700 次 Scale / Chord 按键与原厂音高函数匹配。24 组 Note Repeat 时值和 Swing 测试与原厂长短分割值匹配。主机测试覆盖外部时钟组合、暂停释放、定位续播，还有 Pattern 重音、延音重叠、Ratchet 和跳步。 |
| Arp 事件及 Pattern | 20 组序列用原厂 `0x080174A4` 逐脉冲生成预期值，比较 Note On、Note Off、音高、力度和 96 PPQN 位置。覆盖七种方向、向下扩展八度、Random、Mutate、重音、跳步及混合 Ratchet/Sustain。主机测试覆盖循环保留旧 Pattern、下一轮切换、16 槽存储快照、恢复以及 Freeze 两路音符释放。 |
| 引导及打包 | 原厂两份 bootloader 内容相同。16 处引导地址常量通过反查。复刻应用从 bootloader 跳转地址进入主循环，在模拟器中安装了新的 RAM 向量表。应用包的整片校验和、保护范围和写入计划通过离线检查。 |

USB 设备资料以 v1.43 启动后 RAM `0x20000724` 起的数据为准，Pad 力度函数位于 `0x0801A800`，颜色表位于 `0x0802CA6C`。预设从 Flash `0x0803D000` 起，记录间距 `0x200`，每份前 275 字节为预设数据。参考文件 SHA-256 为 `4425879b3ec23f5febd6e2134844dc4c6aaa220600602d5c3803b79ac7cdab97`。

## 状态与差异

- 内部使用 96 PPQN。外部从四条 USB MIDI 线缆接收标准 24 PPQN 时钟，分解为四个子脉冲。按 v1.43 的输入处理，Start 重置相位并吸收首个 F8，Stop 后单独的 Continue 不触发音符，之后的 F8 可重新起步，Song Position Pointer 定位。真实宿主的抖动、多线缆重复时钟和同步切换仍需实测。
- Pattern 支持 16 个保存槽，每槽 8 或 16 步。程序会优先读取事务存储里的 Pattern Bank，也能解析原厂 `0x0803A000` 记录区和镜像。保存采用一份 401 字节的完整快照，包含已选槽位。切换时沿用原厂实测的 Pattern 边界。Sustain 按镜像中观察到的行为延音到后续非延音步的 Note Off，同步启用 Ratchet 时 Sustain 优先。Freeze 的直奏通道与琶音音符分别跟踪。
- 屏幕采用本工程的字形和布局。宿主可交接屏幕控制权、显示预设名、更新行颜色、文本和八个宏参数名及数值。宿主按钮灯与 Pad 颜色的协议入口已接通。原厂图形、动画和所有灯效时序仍待核对。
- SIC / DAW / NKS 已实现上表所列协议和设备侧路由。SIC、Komplete Kontrol、Maschine 及各 DAW 的应用端交互尚无真机记录。其他私有命令、工厂校准和产测流程未完整覆盖。
- 新增用户修改写入 `0x0802C000–0x080387FF` 的独立存储区。原厂镜像可以恢复，原厂应用不会直接读取该区域的复刻固件预设。刷写过程会擦除应用数据区，在试刷前可通过 `0x66` 导出原设备的预设。
- 本次验证基于镜像、工具链和外设模型。实体设备刷写、Windows/Android 枚举、SIC 联动和 Pad 手感仍无实测结果。
- 极端多键和弦、长时间外部 MIDI Clock 抖动、Pattern 与模式切换叠加时的完整事件轨迹尚未穷举。实体设备上的持久化写入时序、LCD 版面和固件升级回退仍待核对。

公开手册用于核对面板操作与端口用途。[Akai 用户手册](https://cdn.inmusicbrands.com/akai/AD41/MPK%20mini%20IV%20-%20User%20Guide%20-%20v1.3.pdf) · [Akai MIDI 端口说明](https://support.akaipro.com/en/support/solutions/articles/69000872348-mpk-mini-iv-frequently-asked-questions)

DAW 联动测试使用公开脚本的启动和显示命令顺序。测试从原厂镜像运行相应 Thumb 处理器生成预期回包。Scale 和 Chord 使用 `0x0801818C`、`0x080182C4`，Note Repeat 的 Swing 计算使用 `0x08018AC8`。[Bitwig MPK IV 扩展](https://github.com/bitwig/bitwig-extensions/tree/main/src/main/java/com/bitwig/extensions/controllers/akai/mpkmk4)
