# CHINT DDSU666 电表监测

DDSU666 的 Modbus RTU 采集、Python 网页监测和 ESP32-S3 Wi-Fi 网关源码。

当前实测通信配置为 **地址 3、9600 bps、8N1**。

## Ubuntu Server 网页服务

Python 服务只读取电表，每次成功采样写入 SQLite。网页展示电压、电流、有功与无功功率、功率因数、频率、正反向电能和通信参数。

图表可选择最近 1–24 小时或 1–30 天，按时间桶平均为最多 180 个点；数据库保留原始采样记录。

```bash
python3 web/ddsu666_web.py --port /dev/ttyUSB0 --address 3 --baud 9600 \
  --listen 0.0.0.0 --db ./data/ddsu666.sqlite3
```

浏览器访问 `http://服务器IP:8080`。无电表时可使用独立演示数据库预览：

```bash
python3 web/ddsu666_web.py --demo --db ./data/demo.sqlite3
```

详细配置和数据库接口见 [Python 服务说明](web/README.md)，systemd 部署及旧版本迁移见 [Ubuntu 部署说明](deploy/README.md)。

## ESP32-S3 固件

[固件目录](firmware/ddsu666_wifi/)包含 Arduino 工程、RS485 协议实现和网页。Wi-Fi 和网页密码均为占位符，使用前需配置。电表写入默认关闭。

接线、寄存器参考、清零与参数设置行为及验证范围见 [电表与接线说明](docs/meter-and-wiring.md)。ESP32-S3 固件尚未完成开发板工具链编译与硬件验证；Python 串口读取已通过 PTD02HW 实测。

## 目录

```text
chint-ddsu666/
├── web/                 # Python 服务和前端
├── firmware/
│   └── ddsu666_wifi/    # ESP32-S3 Arduino 工程
├── deploy/              # systemd 配置与 Ubuntu 部署说明
├── tools/               # 串口调试脚本
├── tests/               # 协议和网页检查
├── docs/                # 手册参考与接线说明
├── README.md
└── .gitignore
```

`tools/clear_meter_once.py` 执行后会实际清零电表，仅在明确需要清零时手动运行。运行数据建议存放在 `/var/lib/ddsu666/`；本地演示可使用被 Git 忽略的 `data/`。

## 检查

```bash
mkdir -p build
c++ -std=c++11 tests/rtu_test.cpp -o build/rtu_test
./build/rtu_test
node tests/page_test.cjs
```

这些检查不连接串口，也不会向电表发送命令。

数据库、日志、压缩包、重复导出目录和本机编译产物不纳入版本管理。此 HTTP 服务供可信局域网使用；远程访问通过 VPN，不要直接将端口映射到公网。
