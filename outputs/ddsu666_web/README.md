# DDSU666 Python 网页监测

这是一个只读的 Python 标准库网页服务。它按当前实测配置读取 DDSU666：

- Modbus RTU、8N1、从站地址 `3`、`9600` bps
- 电压、电流、有功功率、无功功率、功率因数、频率
- 正向/反向电能
- 版本、地址、波特率、协议原值、电表类型和清零寄存器读数
- 每次成功轮询都写入 SQLite；服务重启后历史仍然保留
- 图表可选最近 1–24 小时或 1–30 天，按时间桶平均为最多 180 个点

页面没有清零和写参数接口；提供 `GET /api/data?span=24h` 和 `GET /api/history?span=30d`。

## 运行

在此目录执行：

```bash
python3 ddsu666_web.py
```

然后打开 <http://127.0.0.1:8080>。默认串口是 `/dev/cu.usbserial-A50285BI`。如端口不同：

```bash
python3 ddsu666_web.py --port /dev/ttyUSB0 --address 3 --baud 9600
```

默认数据库是当前程序目录下的 `data/ddsu666.sqlite3`。Ubuntu Server 建议把数据库放到独立数据目录：

```bash
sudo mkdir -p /var/lib/ddsu666
sudo chown ddsu666:dialout /var/lib/ddsu666
python3 ddsu666_web.py --port /dev/ttyUSB0 --listen 0.0.0.0 \
  --db /var/lib/ddsu666/ddsu666.sqlite3
```

网页固定最多返回 180 个聚合点，数据库仍保存每个原始采样点；`--retention-days 90` 可选地删除 90 天以前的数据，默认 `0` 表示永久保留。

## Ubuntu Server systemd

`ddsu666-web.service` 是服务模板。把程序目录复制到 `/opt/ddsu666_web`，确认串口实际为 `/dev/ttyUSB0`（也可能是 `/dev/ttyUSB1`），按需要修改 unit 后执行：

```bash
sudo useradd --system --home /var/lib/ddsu666 --shell /usr/sbin/nologin ddsu666
sudo usermod -aG dialout ddsu666
sudo mkdir -p /opt/ddsu666_web /var/lib/ddsu666
sudo cp ddsu666_web.py index.html ddsu666-web.service /opt/ddsu666_web/
sudo chown -R ddsu666:dialout /opt/ddsu666_web /var/lib/ddsu666
sudo cp ddsu666-web.service /etc/systemd/system/
sudo systemctl daemon-reload
sudo systemctl enable --now ddsu666-web
sudo systemctl status ddsu666-web
journalctl -u ddsu666-web -f
```

服务账户需要有串口权限；模板使用 `dialout` 组。SQLite 使用 WAL 模式，网页读取与采样写入可以并行。

默认只监听本机，适合先验证。需要同一局域网手机访问时，明确指定监听地址：

```bash
python3 ddsu666_web.py --listen 0.0.0.0 --http-port 8080
```

不要把这个 HTTP 端口直接映射到公网。

## 没有接电表时预览网页

```bash
python3 ddsu666_web.py --demo --http-port 8080
```

演示模式生成变化的电压、电流、功率和电能，方便先检查网页和折线图。

## 数据库接口

每个成功采样点写入 `samples` 表，包含采样时间、8 个实时量和电表通信参数。数据库路径通过 `--db` 指定。网页请求 `span=1h` 到 `span=24h` 或 `span=1d` 到 `span=30d`，服务在所选跨度内按时间桶计算平均值，最多返回 180 个点：

```bash
curl 'http://127.0.0.1:8080/api/history?span=24h'
```

## 注意

程序会尽量把串口设为 9600/8N1；PTD02HW 在 macOS 上可能拒绝 termios 配置，程序会保留设备已有设置。它不发送 Modbus `0x10` 写入命令。如果读取不到数据，先关闭其他串口工具，确认 PTD02HW 两端已配对、Vext 已接好，并核对 A/B 线路。
