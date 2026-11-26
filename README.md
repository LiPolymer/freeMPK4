# freeMPK4

> [!CAUTION]
> <img src="https://lipoly.ink/assets/badges/llmWarn.svg" alt="This project contains unaudited AI generated code" width="200">
>
> 项目包含大量 AI 生成的逆向重实现代码，未进行人工审查，仅供原厂功能参照

**Akai Professional MPK mini IV** 的开源替代固件，基于 [LiPolymer/MPK-mini-IV-platformio](https://github.com/LiPolymer/MPK-mini-IV-platformio) 开发，在 C++17 下对照原厂 **v1.43** 行为重实现了板载交互、演奏引擎与多端口宿主协议。

> [!CAUTION]
> **硬件风险与声明：** 刷写第三方固件存在变砖、丢预设甚至损坏硬件并失去保修的风险，本项目按 **“现状”（AS IS）** 提供，一切风险由使用者自行承担。刷机前请先备份重要预设（`C1` 擦除会覆盖应用与预设区）。
>
> 本项目为独立开源项目，与 Akai Professional 或 inMusic Brands, Inc. 无任何关联；仓库及发行物**不包含**任何原厂固件或 Bootloader，完整刷写镜像需在本地结合你自己的原厂固件拼装（详见 [LICENSE](LICENSE) 与 [NOTICE](NOTICE)）。

## 编译与刷写

需要 [PlatformIO](https://platformio.org/) 和 Python 3（刷写工具缺少 `hidapi` 等依赖时会自动尝试通过 `pip` 安装）。

```sh
# 1. 编译固件（另可用 -e bringup 编译硬件自检示例）
pio run -e mpk4

# 2. 首次准备原厂基准镜像（从官方安装包抽取 ~80 KB 数据校验，或用 --from-file 指定本地文件）
python tools/fetch_stock.py

# 3. 刷写到键盘（Windows 刷写前请先关闭占用 MIDI 端口的 DAW / 宿主软件）
python tools/mpk4_flash.py flash .pio/build/mpk4/mpk4_app_package.bin --write
```

常用补充：

- **只检查不写入（dry-run）**：去掉 `--write` 即可；如果本地有已校验的 v1.43 镜像，可加 `--stock <路径>` 指定。
- **快捷刷写 / 恢复原厂**：`pio run -e mpk4 -t flash` 可直接编译并刷写；`python tools/mpk4_flash.py flash stock --write` 可刷回原厂基准固件。
- **救砖与探测**：`python tools/mpk4_flash.py probe` 查看当前模式；若固件卡死不响应复位，拔掉 USB 后按住 **SHIFT + UNDO** 再插回电脑即可进入 Bootloader（屏幕显示 `Upgrade`）。
- **备份原厂预设**：刷写前可用 SysEx `0x66` 或 `open-mpk4` 的 [mpk4_backup.py](https://github.com/giusmarci/open-mpk4/blob/v1.0.0/tools/mpk4_backup.py) 导出自定义预设。

## 离线验证与 UI 预览

- **对照原厂 v1.43 跑离线回归**（需 `unicorn`、`pyelftools`、主机 C++17 编译器及一份 v1.43 原厂镜像）：
  ```sh
  python tools/verify_replica.py /path/to/stock_v143.bin --build .pio/build/mpk4
  ```
- **导出主机端屏幕截图拼图**（无需硬件，需 Pillow，详情见 [tools/ui-preview/README.md](tools/ui-preview/README.md)）：
  ```sh
  python tools/ui-preview/preview.py . -o panel-preview.png
  ```

## 目录与文档

- `src/firmware/`：主固件源码；`src/bringup/`：硬件自检示例
- `lib/mpk4-bsp/`、`boards/`、`ld/`、`scripts/`：承接自上游的 `mpk4-bsp` 板级库、AT32F405 链接分区与构建打包脚本
- `tools/`、`tests/`：镜像与刷写脚本、UI 预览工具、离线对比测试桩

深入文档：

- [docs/architecture.md](docs/architecture.md) — 构建配置、Flash 分区、掉电安全存储与 BSP 接口
- [docs/ui-and-performance.md](docs/ui-and-performance.md) — 按键快捷键、菜单结构、96 PPQN 演奏引擎与灯光显示
- [docs/host-mode-and-sysex.md](docs/host-mode-and-sysex.md) — 多线缆路由、DAW / SIC / NKS 宿主接管与 SysEx 协议
- [docs/verification.md](docs/verification.md) — 离线对照覆盖范围与待实机验证边界

## 上游与许可

- **直接上游**：[LiPolymer/MPK-mini-IV-platformio](https://github.com/LiPolymer/MPK-mini-IV-platformio)（PlatformIO 模板、`mpk4-bsp` 与基础刷写工具链）
- **底层硬件逆向基础**：[giusmarci/open-mpk4](https://github.com/giusmarci/open-mpk4)（原版硬件逆向、C HAL 驱动与 `storage.c`）
- **许可协议**：本项目整体采用 **GPLv3+** 协议（`GPL-3.0-or-later`，[LICENSE](LICENSE)）；`lib/mpk4-bsp/` 等上游与第三方组件沿用各自兼容许可（[NOTICE](NOTICE)）。
