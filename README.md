# BLE 温湿度监测与远程控制系统

《物联网通信技术》与《物联网感知》**综合课程设计 II**。

BearPi-Pico H3863 每 3 s 采集温度、相对湿度与门磁状态，通过低功耗蓝牙（BLE）上报给电脑上的 Python 网关，并写入本地 SQLite 数据库。电脑或手机浏览器打开看板即可查看温湿度曲线、门磁状态，远程开关板载 LED 并核对执行结果。

> [!NOTE]
>
> - 蓝牙连接由电脑上的网关建立；手机与电脑处于同一局域网即可访问看板，无需与开发板配对。
> - 因任务要求与 [CZXT_Coldchain-Tracker](https://github.com/CQUT-OpenProject/CZXT_Coldchain-Tracker) 重合，部分模块复用了其代码。

## 系统架构

```mermaid
flowchart LR
    sensors["DHT11 / 槽型光耦"] -->|GPIO| board["BearPi-Pico H3863"]
    board -->|GPIO| led["板载 LED"]
    board -->|"BLE Notify · 上报与应答"| gateway["Python 网关<br/>Bleak + FastAPI"]
    gateway -->|"BLE Write · 控制与查询"| board
    gateway <-->|读写| db[("SQLite")]
    web["电脑 / 手机浏览器"] -->|"HTTP · 查询与控制"| gateway
    gateway -->|"WebSocket · 实时更新"| web
```

- **帧格式**：由理论课定长帧改为变长帧，去掉版本号，校验改为 CRC-16/CCITT-FALSE。四类消息帧长为 8～13 字节，均可在默认 BLE ATT MTU 下单次传输。
- **可靠控制**：网关发出控制命令后 1 s 内未收到应答，用原序号重试（最多 2 次）；开发板 5 s 内收到相同序号与命令时直接返回上次应答，避免重复操作 GPIO。

## 目录结构

| 目录                                 | 说明                                                                         |
| ------------------------------------ | ---------------------------------------------------------------------------- |
| [`firmware/`](firmware/)             | H3863 固件、传感器驱动、BLE GATT 服务与 Docker 交叉编译环境                  |
| [`backend/`](backend/)               | Python 蓝牙网关、协议解析、SQLite 存储、FastAPI 接口与测试                   |
| [`web/`](web/)                       | React + Ant Design 监控看板与 Recharts 趋势图                                |
| [`docs/`](docs/)                     | 通信协议、测试向量及与理论课方案的对照                                       |
| [`report/`](report/)                 | 课程设计报告 PDF 与 LaTeX 报告模板（[`report/课程设计报告/template/`](report/课程设计报告/template/)） |
| [`scripts/`](scripts/)               | 网关就绪检查、固件构建与烧录脚本                                             |
| [`tests/firmware/`](tests/firmware/) | 固件协议与传感器解码的主机端测试                                             |

## 硬件接线

| 外设         | BearPi-Pico 引脚 | 默认配置                          |
| ------------ | ---------------- | --------------------------------- |
| DHT11 DATA   | `GPIO_12`        | 数据线接 3.3 V 上拉，与开发板共地 |
| 槽型光耦 OUT | `GPIO_11`        | 低电平表示开门，软件去抖 30 ms    |
| 板载蓝色 LED | `GPIO_02`        | 高电平点亮，无需外接              |

如需调整引脚或有效电平，将 [`board.example.h`](firmware/config/board.example.h) 复制为 `firmware/config/board.local.h`，取消对应宏注释并修改，重新编译烧录。

## 本地开发与验证

在仓库根目录执行以下命令。环境要求：[Vite+](https://viteplus.dev/)（`vp`）、[uv](https://docs.astral.sh/uv/)、Python 3.11+；固件主机端测试需要 CMake 3.20+ 与 C11 编译器。

### 安装与测试

```sh
# 安装前端依赖并同步 backend/.venv
vp install

# 代码检查与测试（无需开发板）
vp check
vp run test
```

`vp run test` 会依次执行 `vp run typecheck`、`vp run test:backend` 和 `vp run test:firmware`，也可按需单独运行。

### 编译与烧录固件

启动 Docker 或 OrbStack；构建脚本优先使用本地 SDK 缓存，缺失时自动下载。若开发板已烧录本项目固件，可跳过本节。

```sh
vp run build:firmware  # 仅编译固件
vp run plan:firmware   # 编译并预览烧录计划，不写入开发板
```

确认预览中仅包含起始地址为 `0x230000` 的应用分区。将 CH340 串口接入 Docker 所在的 Linux 环境后执行：

```sh
export WS63_PORT=/dev/ttyUSB0
vp run probe:firmware  # 探测开发板
vp run flash:firmware  # 编译并写入应用分区
```

### 启动网关与看板

开启电脑蓝牙并给开发板上电（首次在 macOS 上运行时需允许终端访问蓝牙）：

```sh
vp run dev
```

网关自动扫描并连接开发板（默认广播名 `H3863-01`）。本机 8000 端口 API 就绪后前端启动，访问 <http://127.0.0.1:5173>。单独调试可分别运行 `vp run dev:backend` 和 `vp run dev:web`。

上线检查：

- 温湿度读数每 3 s 更新一次；
- 遮挡并松开光耦，确认门磁状态随之切换；
- 依次点击「打开灯光」「关闭灯光」，核对板载 LED、页面状态与操作记录。

### 局域网演示

停止开发服务后，构建前端并由 FastAPI 托管 `web/dist/`：

```sh
vp run build
vp run start
```

电脑访问 <http://127.0.0.1:8000>，同一局域网手机访问 `http://<电脑局域网 IP>:8000`。默认网关监听所有网络接口且控制接口无身份验证，请在可信网络内演示。

### 协议调试

开发与演示共用 `backend/data/monitor.db`。测试异常帧时先停止当前网关，再运行 `vp run debug`。调试模式仅监听 `127.0.0.1:8000`，启用 `POST /api/debug/inject` 并使用独立的 `backend/data/debug.db`，仍会尝试连接真实蓝牙设备。

## 课题要求与实现对应

| 任务书要求                         | 本项目实现                                              |
| ---------------------------------- | ------------------------------------------------------- |
| 感知至少两类不同数据               | DHT11 采集温湿度，槽型光耦模拟门磁检测开关门状态        |
| 控制一个执行器                     | 网关下发开关灯命令，控制板载蓝色 LED 并返回执行结果     |
| 基于理论课协议实现短距离无线通信   | BLE GATT 收发自定义二进制帧，支持上报、控制、应答与查询 |
| 使用数据库存储，禁用物联网云数据库 | 采样数据、控制记录与通信错误保存在本地 SQLite           |
| 在手机或 PC 上展示数据             | React 看板展示实时读数、温湿度趋势、设备状态与操作记录  |

## 详细文档

- [通信协议与测试向量对照](docs/protocol.md)
- [课程设计报告 PDF](report/温湿度监测与远程控制通信协议设计报告.pdf)
- [LaTeX 报告模板](report/课程设计报告/template/)（在模板目录运行 `tectonic template.tex` 编译）
