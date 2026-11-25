# MPK mini IV v1.43 复刻记录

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
| 引导及打包 | 原厂两份 bootloader 内容相同。16 处引导地址常量通过反查。复刻应用从 bootloader 跳转地址进入主循环，在模拟器中安装了新的 RAM 向量表。应用包的整片校验和、保护范围和写入计划通过离线检查。 |

USB 设备资料以 v1.43 启动后 RAM `0x20000724` 起的数据为准，Pad 力度函数位于 `0x0801A800`，颜色表位于 `0x0802CA6C`。预设从 Flash `0x0803D000` 起，记录间距 `0x200`，每份前 275 字节为预设数据。参考文件 SHA-256 为 `4425879b3ec23f5febd6e2134844dc4c6aaa220600602d5c3803b79ac7cdab97`。

## 状态与差异

- 演奏入口已经接通琴键、Octave、Pad、旋钮、弯音轮、调制轮、踏板、DIN 与 USB。琶音、Latch、Note Repeat、外部时钟、Scale 和 Chord 已接入状态机。模式切换、门长、Swing、转调和复杂节奏目前属于行为重实现，尚未逐时序对照全部组合。
- 屏幕采用本工程画的布局和字形。预设名、选槽、参数菜单、银行、八度、BPM、宿主机发送的名称和文字都可显示。逐像素原版界面、启动动画及所有宿主机驱动的版面变体未实现。
- SysEx 已实现常用查询、选择和写入、宿主文字、LED RGB 与截图数据。SIC、DAW 脚本和 NKS 的完整交互、其余私有命令、工厂校准和产测流程未逐条验证或实现。
- 新增用户修改写入 `0x0802C000–0x080387FF` 的独立存储区。原厂镜像可以恢复，原厂应用不会直接读取该区域的复刻固件预设。刷写过程会擦除应用数据区，在试刷前可通过 `0x66` 导出原设备的预设。
- 本次验证基于镜像、工具链和外设模型。实体设备刷写、Windows/Android 枚举、SIC 联动和 Pad 手感仍无实测结果。

公开手册用于核对面板操作与端口用途。[Akai 用户手册](https://cdn.inmusicbrands.com/akai/AD41/MPK%20mini%20IV%20-%20User%20Guide%20-%20v1.3.pdf) · [Akai MIDI 端口说明](https://support.akaipro.com/en/support/solutions/articles/69000872348-mpk-mini-iv-frequently-asked-questions)
