# WLWTXJS BLE-DHT11

物联网通信技术课程设计工程：基于 **BearPi-Pico H3863** 的 **BLE GATT** 温湿度/门磁监测与 LED 远程控制系统。全链路本地运行（无云端、无路由器 Wi-Fi 依赖），数据落盘本地 **SQLite**，展示端支持 PC 与局域网手机浏览器访问。

> [!NOTE]
> 本工程独立于操作系统课设仓库 `CZXT_Coldchain-Tracker`（原仓库保持零改动），仅复用了已验证的 DHT11/光耦底层驱动、H3863 Docker 交叉编译与 `ws63flash` 烧录工具链、以及 Web 看板的视觉样式与图表组件。

## 快速启动

在项目根目录运行所有命令。先安装 Vite+（`vp`）和 `uv`，Python 需为 3.11 或以上版本。Node.js 版本由 `.node-version` 指定，pnpm 版本由 `package.json` 指定。

```sh
vp install
vp run dev
```

`vp install` 安装根目录的前端依赖，并通过 `uv sync --directory backend --locked` 创建或同步 `backend/.venv`。JavaScript 和 Python 依赖分别锁定在 `pnpm-lock.yaml` 和 `backend/uv.lock`。

`vp run dev` 先启动 Python 蓝牙网关，等本机 8000 端口的 API 就绪后再启动支持热更新的看板。打开 <http://127.0.0.1:5173>，前端会将 `/api` 和 `/ws` 转发到网关。按 Ctrl+C 一起停止两个进程。首次运行需允许终端使用 macOS 蓝牙。

## 演示与调试

```sh
vp run build
vp run start
```

构建产物位于 `web/dist/`。演示时由 FastAPI 直接托管看板，电脑访问 <http://127.0.0.1:8000>，同一局域网的手机访问 `http://<电脑局域网 IP>:8000`。实机数据保存在 `backend/data/monitor.db`。

需要测试故障注入时，先停止正在运行的网关，再执行 `vp run debug`。调试模式仅监听本机 8000 端口，使用独立的 `backend/data/debug.db`，仍会尝试连接蓝牙设备。

## 常用命令

| 命令                    | 用途                                                   |
| ----------------------- | ------------------------------------------------------ |
| `vp run dev:web`        | 单独启动前端，代理目标为本机 8000 端口                 |
| `vp run dev:backend`    | 单独启动 Python 网关，支持追加 `--port`、`--db` 等参数 |
| `vp check`              | 检查格式和代码规范                                     |
| `vp run test`           | 依次执行前端类型检查、Python 测试和固件宿主机测试      |
| `vp run typecheck`      | 单独检查前端类型                                       |
| `vp run test:backend`   | 运行 pytest，覆盖协议、重试、SQLite 和 API             |
| `vp run test:firmware`  | 使用 CMake、C 编译器和 CTest，无需开发板               |
| `vp run build:firmware` | 使用 Docker 交叉编译 H3863 固件                        |
| `vp run plan:firmware`  | 编译固件并生成烧录预览                                 |
| `vp run probe:firmware` | 通过串口探测开发板                                     |
| `vp run flash:firmware` | 编译并烧录开发板                                       |

交叉编译前启动 Docker 或 OrbStack。脚本优先复用本地 SDK 缓存，缺失时自动下载指定版本。探测和烧录还需将 CH340 接入 Linux 环境，按实际串口设置 `export WS63_PORT=/dev/ttyUSB0`。烧录前先检查预览中的目标分区。

## 项目结构

| 路径                                                    | 内容                                                                 |
| ------------------------------------------------------- | -------------------------------------------------------------------- |
| `package.json`、`pnpm-workspace.yaml`、`vite.config.ts` | 统一任务入口、前端依赖版本和检查规则                                 |
| `web/`                                                  | React 看板、实时控制和趋势图，开发代理在 `web/vite.config.ts` 中配置 |
| `backend/`                                              | Python、Bleak、FastAPI、SQLite 及后端测试                            |
| `docs/`                                                 | [通信协议](docs/protocol.md)及测试向量                               |
| `firmware/`                                             | H3863 采集、BLE GATT 服务和协议实现                                  |
| `scripts/`                                              | 网关启动检查、固件构建和烧录脚本                                     |
| `tests/firmware/`                                       | 固件协议和传感器解码的宿主机测试                                     |

## 硬件接线（BearPi-Pico H3863）

默认引脚与 `CZXT_Coldchain-Tracker` 保持一致，如需覆盖可复制 `firmware/config/board.example.h` 为 `firmware/config/board.local.h`：

- **DHT11 DATA**：`GPIO_12`（3.3 V 上拉，共地，每 3 s 读取一次）
- **槽型光耦 OUT**：`GPIO_11`（低电平表示开门 `OPTO_OPEN_LEVEL=0`，30 ms 去抖）
- **板载蓝色 LED**：`GPIO_02`（极性宏 `LED_ACTIVE_LEVEL` 可在 `board.local.h` 覆盖）
