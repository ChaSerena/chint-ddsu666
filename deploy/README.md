# Ubuntu Server 部署

以下命令在项目根目录运行。运行环境需要 Python 3.9 或更新版本，无第三方 Python 依赖。

目录用途：源码安装到 `/opt/chint-ddsu666/web/`，数据库存放于 `/var/lib/ddsu666/`，服务日志由 journald 保存。

## 首次安装

```bash
sudo useradd --system --home /var/lib/ddsu666 --shell /usr/sbin/nologin ddsu666
sudo usermod -aG dialout ddsu666
sudo install -d -m 755 /opt/chint-ddsu666/web
sudo install -d -m 750 -o ddsu666 -g dialout /var/lib/ddsu666
sudo install -m 644 web/ddsu666_web.py web/index.html /opt/chint-ddsu666/web/
sudo install -m 644 deploy/ddsu666-web.service /etc/systemd/system/ddsu666-web.service
```

如果 `ddsu666` 用户已经存在，跳过 `useradd`。检查串口后修改服务的 `--port`；优先使用 `/dev/serial/by-id/` 下的稳定设备路径：

```bash
ls -l /dev/serial/by-id/
sudoedit /etc/systemd/system/ddsu666-web.service
sudo systemctl daemon-reload
sudo systemctl enable --now ddsu666-web
sudo systemctl status ddsu666-web
journalctl -u ddsu666-web -f
```

浏览器访问 `http://服务器IP:8080`。默认模板监听局域网地址，适用于可信局域网；外网访问使用 VPN。

## 从旧目录升级

旧安装目录是 `/opt/ddsu666_web/`。新模板的 `WorkingDirectory` 和 `ExecStart` 改为 `/opt/chint-ddsu666/web/`。服务名、通信参数及数据库路径保持一致，升级前核对当前服务中的自定义串口、监听地址、采样间隔及数据库参数。

```bash
sudo systemctl stop ddsu666-web
sudo install -d -m 755 /opt/chint-ddsu666/web
sudo install -m 644 web/ddsu666_web.py web/index.html /opt/chint-ddsu666/web/
sudo install -m 644 deploy/ddsu666-web.service /etc/systemd/system/ddsu666-web.service
sudoedit /etc/systemd/system/ddsu666-web.service
sudo systemctl daemon-reload
sudo systemctl restart ddsu666-web
sudo systemctl status ddsu666-web
```

已有 `/var/lib/ddsu666/ddsu666.sqlite3` 无需移动。如果旧服务使用其他数据库路径，继续在新服务中指定同一个 `--db`，并确认 `ddsu666` 用户有权限；不要仅修改目录后改用空数据库。

升级不会自动删除旧安装目录或数据库。源码更新不应覆盖运行数据。
