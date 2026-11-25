# MPK mini IV v1.43 复刻记录 r2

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
| 宿主握手 | 34 个有状态的命令逐条比较四条输出线缆的字节。覆盖 DAW 启动、Plugin 预设名、NKS 进入和退出、屏幕交接、Pad 模式和旋钮模式查询。Bitwig 脚本用到的屏幕行、8 组参数表、Pad 路由和 LED 另外经过主机测试。 |
| 演奏 | 1,700 次 Scale / Chord 按键与原厂音高函数匹配。24 组 Note Repeat 时值和 Swing 测试与原厂长短分割值匹配。主机测试覆盖外部时钟组合、暂停释放、定位续播，还有 Pattern 重音、延音重叠、Ratchet 和跳步。 |
| 引导及打包 | 原厂两份 bootloader 内容相同。16 处引导地址常量通过反查。复刻应用从 bootloader 跳转地址进入主循环，在模拟器中安装了新的 RAM 向量表。应用包的整片校验和、保护范围和写入计划通过离线检查。 |

USB 设备资料以 v1.43 启动后 RAM `0x20000724` 起的数据为准，Pad 力度函数位于 `0x0801A800`，颜色表位于 `0x0802CA6C`。预设从 Flash `0x0803D000` 起，记录间距 `0x200`，每份前 275 字节为预设数据。参考文件 SHA-256 为 `4425879b3ec23f5febd6e2134844dc4c6aaa220600602d5c3803b79ac7cdab97`。

## 状态与差异

- 内部使用 96 PPQN。外部从四条 USB MIDI 线缆接收标准 24 PPQN 时钟，分解为四个子脉冲。Start 重置相位，Stop 关闭正在响的生成音符，Song Position Pointer 定位，Continue 恢复。复刻选择在 Stop 之后等待 Start 或 Continue。原厂收到 Stop 后仍可能在后续 MIDI Clock 上重新进入活动状态。真实宿主的抖动和外部时钟切换仍需实测。
- Arp 与 Note Repeat 共用 Swing，保有各自的门长和步进相位。Pattern 支持 8 或 16 步、重音、延音、Ratchet 和 Skip/Rest。Freeze、16 组 Pattern 的存储和触发、随机模式的逐步序列，以及混合 Ratchet 与 Sustain 的完整原厂时序仍待对齐。
- 屏幕采用本工程的字形和布局。宿主可交接屏幕控制权、显示预设名、更新行颜色、文本和八个宏参数名及数值。宿主按钮灯与 Pad 颜色的协议入口已接通。原厂图形、动画和所有灯效时序仍待核对。
- SIC / DAW / NKS 已实现上表所列协议和设备侧路由。SIC、Komplete Kontrol、Maschine 及各 DAW 的应用端交互尚无真机记录。其他私有命令、工厂校准和产测流程未完整覆盖。
- 新增用户修改写入 `0x0802C000–0x080387FF` 的独立存储区。原厂镜像可以恢复，原厂应用不会直接读取该区域的复刻固件预设。刷写过程会擦除应用数据区，在试刷前可通过 `0x66` 导出原设备的预设。
- 本次验证基于镜像、工具链和外设模型。实体设备刷写、Windows/Android 枚举、SIC 联动和 Pad 手感仍无实测结果。

公开手册用于核对面板操作与端口用途。[Akai 用户手册](https://cdn.inmusicbrands.com/akai/AD41/MPK%20mini%20IV%20-%20User%20Guide%20-%20v1.3.pdf) · [Akai MIDI 端口说明](https://support.akaipro.com/en/support/solutions/articles/69000872348-mpk-mini-iv-frequently-asked-questions)

DAW 联动测试使用公开脚本的启动和显示命令顺序。测试从原厂镜像运行相应 Thumb 处理器生成预期回包。Scale 和 Chord 使用 `0x0801818C`、`0x080182C4`，Note Repeat 的 Swing 计算使用 `0x08018AC8`。[Bitwig MPK IV 扩展](https://github.com/bitwig/bitwig-extensions/tree/main/src/main/java/com/bitwig/extensions/controllers/akai/mpkmk4)
