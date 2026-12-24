# Fuchen HID 3 · ESP32-S3

这是 [Fuchen 2.0Beta 桌面端](https://github.com/Fc100700/Fuchen-open-source/tree/Fuchen-V2.0Beta) 配套的 USB 键鼠固件源码。HID 3 是固件协议版本，桌面端目前处于 Beta 测试阶段。

本仓库包含 [Arduino 固件](FuchenHID/FuchenHID.ino)、[数据块解析与定时执行](FuchenHID/player.h)、[Windows 构建脚本](build.py)和[桌面模拟器](simulator.cpp)。已编译的四段镜像位于桌面端的 [assets/firmware](https://github.com/Fc100700/Fuchen-open-source/tree/Fuchen-V2.0Beta/assets/firmware)。日常使用可在 Fuchen 的设备管理页烧录。写入前请核对板型和串口，并备份原固件。

## 硬件与镜像

面向 ESP32-S3 N16R8 原生 USB 接口。使用 Arduino-ESP32 3.3.7 的 TinyUSB CDC 和 HID，Flash 为 16 MB，DIO 80 MHz，采用与旧烧录工具一致的分区布局。缓冲区使用内部 RAM，不依赖 PSRAM。USB 产品名为 Fuchen HID 3，开发板设备标识为 303A:4005。使用确定的录制时间和位置，不添加随机鼠标动作。新版使用独立的通信协议，原独立连发工具只能与旧固件配套，Fuchen 兼容两代设备。

| 偏移 | 文件 | 用途 |
| --- | --- | --- |
| `0x0000` | bootloader.bin | 引导程序 |
| `0x8000` | partitions.bin | 分区表 |
| `0xE000` | boot_app0.bin | OTA 启动信息 |
| `0x10000` | FuchenHID.bin | 键鼠应用 |

烧录前检查程序内置的文件长度和 SHA-256、芯片和 Flash 容量，拒绝安全启动、加密 Flash 和安全下载设备。备份选项会读取整片 Flash 并校验。烧录后核对所有四个地址段。应用文件不能当成整片镜像写入地址 0。

## 键鼠能力

- 标准键盘事件按 Windows VK 转换为 USB HID Usage，含 F1–F24、编辑导航区、小键盘数字及运算符、符号、左右 Ctrl / Shift / Alt / Win。USB 键盘报告最多 6 个普通键另加修饰键。主回车与小键盘回车在旧录制格式中共用 VK，不能精确区分。未识别的字符键不会自动猜测布局。
- 媒体报告支持静音、音量增减、上一首、下一首、停止、播放暂停。一次 1 个媒体键。
- 绝对鼠标报告使用 0–32767 轴范围，包含左右中键、两个侧键和拖动状态。点击前会先以原按键状态定位。另一个相对鼠标报告负责原地连发和横纵滚动。新录制会在缺少滚动落点时补一条移动记录。多屏定位时比对两个实际光标位置和目标值，误差限为每轴 3 像素，无法匹配时拒绝坐标回放。

## 协议与时序

CDC 以 921600 打开，启用 DTR 和 RTS。每行一个 ASCII 请求和一行响应。每条动作在板内占 10 字节，小端格式为 `<IBBhh`，依次是延时毫秒数、操作、值、X、Y。分块线上传输为小写十六进制，另附十进制起始序号与 CRC32。操作号 1 / 2 表示键盘按下 / 松开，3 为绝对位置及按钮掩码，4 为横纵滚动，5 为原地按钮掩码（仅实时），6 为媒体键（0 释放）。

| 请求 | 响应与处理 |
| --- | --- |
| `PING` | `PONG FUCHEN 3` |
| `BEGIN n` | `READY 2048`，清空旧队列，声明本轮共 n 条 |
| `BLOCK offset crc hex` | 校验后返回 `OK 已接收总数`，一批最多 64 条 |
| `START` | `OK`，预载满 2,048 条或已收完整轮后启动 |
| `STATUS` | `RUN 已执行数`、`DONE 总数` 或具体错误，主机据此补充空位 |
| `STOP` 或 `RELEASE` | 丢弃队列并释放全部键鼠和媒体键 |
| `NOW hex` | 空闲时执行一条即时动作，用于连点和定位测试 |

设备用 20 KiB 环形缓冲保存 2,048 条动作。比如 10,000 条动作共 157 个块，前 32 块在启动前下发。回放速度按累计时间换算后取整，设备用微秒时钟计算累计截止时间，串口往返时间不会逐条叠加。每轮结束会释放按键，多轮重新预载。设备按序执行，USB 报告与操作系统调度仍有实际耗时。队列耗尽、CRC 错误、HID 失败、断开或执行中约 1.2 秒没有主机通信时中止，不会离线继续。释放失败会重试。Flash 不写入录制内容。

## 源码构建与验证

Windows 本机构建使用 Python 3.13 和 Xtensa 工具链。请把以下三个目录放在同一工具链目录下。官方压缩包、平台区分和校验值见 [Arduino-ESP32 3.3.7 工具清单](https://github.com/espressif/arduino-esp32/blob/3.3.7/package/package_esp32_index.template.json)。

| 目录 | 对应版本 |
| --- | --- |
| `esp32-core-3.3.7` | [Arduino-ESP32 3.3.7](https://github.com/espressif/arduino-esp32/tree/3.3.7)，包含 cores、libraries、variants 和 tools |
| `esp32s3-libs` | [esp32-arduino-libs](https://github.com/espressif/esp32-arduino-lib-builder/releases/download/idf-release_v5.5/esp32-arduino-libs-idf-release_v5.5-87912cd2-v3.zip) 中 ESP32-S3 对应目录，含 flags、include、lib、ld 和 bin |
| `xtensa-esp-elf` | [Xtensa GCC esp-14.2.0_20251107](https://github.com/espressif/crosstool-NG/releases/tag/esp-14.2.0_20251107)，包含 bin 目录 |

从固件仓库根目录运行，第二个参数使用独立的构建目录。构建只产生文件，不打开串口。若用 Arduino IDE，选择 ESP32S3 Dev Module、USB-OTG (TinyUSB)，关闭 USB CDC On Boot、MSC 和 DFU，由程序自行创建 CDC。

```powershell
py -3.13 -m pip install esptool==5.7.0 esp-pylib==1.2.1
py -3.13 -B .\build.py "C:\path\to\toolchain" ".\build\hid3"
```

重新构建后，若要更新应用内置包，需要同步四段镜像、SHA256SUMS.txt 和 [flasher.py](https://github.com/Fc100700/Fuchen-open-source/blob/Fuchen-V2.0Beta/fuchen_app/flasher.py) 的 IMAGES 表。发布版校验值见 [SHA256SUMS.txt](SHA256SUMS.txt)。工具链和构建环境的变化可能使重新生成的镜像哈希不同。

桌面模拟器调用固件实际使用的 Player。以下测试只使用标准输入、标准输出和虚拟时间，不接触 USB 设备。最后一行是可选的跨仓库测试，要求相邻目录中有已安装依赖的 Fuchen 桌面端源码。

```powershell
New-Item -ItemType Directory -Path .\build -Force
zig c++ -std=c++17 -O2 .\simulator.cpp -o .\build\simulator.exe
py -3.13 -B .\verify.py .\build\simulator.exe
py -3.13 -B .\verify.py .\build\simulator.exe --desktop ..\Fuchen-open-source
```

测试覆盖预载边界、长脚本补充、停止、超时、断线、错误块和模拟 HID 故障。真机首次使用请先做连接和定位测试，再在空白窗口验证文本输入、拖动、滚轮与停止键。

## 开源许可

Copyright © 2026 Fc100700。本仓库自有源码、构建和测试脚本采用 [Apache-2.0](LICENSE)，详见 [NOTICE](NOTICE)。桌面客户端独立采用 GPL-3.0-only。Arduino-ESP32、ESP-IDF、TinyUSB 和其他外部组件各自保留上游许可，分发编译镜像时请一并核对[组件说明](https://github.com/Fc100700/Fuchen-open-source/blob/Fuchen-V2.0Beta/THIRD_PARTY_NOTICES.md)。
