# Kapsel

Windows x64 便携虚拟机。解压后双击 `Kapsel.exe`，随包提供的 `kapsel.yml` 会直接在统一原生暗色终端窗口中启动 Debian 13，离线进入 `root@debian`。

[下载 Windows x64 便携包](https://github.com/chaeoi/kapsel/releases/latest)

## 使用

在 Windows 10 2004 或更新版本的 x64 系统上，将 ZIP 完整解压到有写入权限的目录。

| 操作 | 用法 |
| --- | --- |
| 启动 | 双击 `Kapsel.exe` 直接进入会话。再次双击会唤起当前窗口。 |
| 终端交互 | 内置 `libvterm` 原生终端，支持 UTF-8 / 中文、256 色与真彩色、5000 行回滚、鼠标框选 / 双击选词、`Ctrl+Shift+C` / `Ctrl+Shift+V`（及右键暗色菜单）复制粘贴。 |
| 调整终端 | 拖动窗口边缘会自动同步 VirtIO 控制台 `hvc0` 行列，并在角落短暂显示当前行列与字号。支持 `Ctrl+=`、`Ctrl+-`、`Ctrl+0` 与 `Ctrl+滚轮` 缩放字号。 |
| 简洁顶栏与设置 | 顶部极简标题栏仅展示图标、虚拟机名称、实时状态点以及电源控制（关机 / 重启 / 强制关闭）与设置入口（`Ctrl+,`）。硬件参数、终端字号、调试日志、日志查看器与 `kapsel.yml` 入口统一收纳在同源暗色独立设置窗口中。 |
| 关机 | 在终端内运行 `poweroff`、点击标题栏电源菜单中的「优雅关机」，或直接关闭主窗口。客户机超过 10 秒仍未退出时，窗口顶部会显示非阻塞提示条，可继续等待或强制关闭。 |

默认使用 1 个虚拟 CPU、512 MiB 内存和用户态 NAT。随包提供的 Debian 磁盘容量为 4 GiB。在窗口内「设置」面板可调整 CPU 数、内存、终端字号、调试日志，或选择优先使用 WHPX（WHPX 初始化失败时 QEMU 自动回退到 TCG）。 [WHPX 文档](https://www.qemu.org/docs/master/system/whpx.html)

### 启动配置

在与 `Kapsel.exe` 同级的 `kapsel.yml` 中指定镜像。相对路径从便携包目录解析。

```yaml
name: Debian 13
disk: data/system.qcow2
seed: images/debian.qcow2
display: terminal
```

1. 填写了 `disk` 就启动该 QCOW2 磁盘。首次启动时，如果该盘还没有创建，会复制配置里的 `seed`。关机后可以复制工作磁盘备份。
2. 同时填写 `disk` 和 `iso` 时，磁盘优先。磁盘无法打开或 BIOS 找不到可启动系统时，总览页会显示错误详情；若 ISO 存在，可直接点击「从 ISO 恢复安装」。
3. 要直接全新安装，只填写 `iso`。安装使用 `data/` 下新建的 QCOW2，大小由 `disk_gib` 设置，默认 16 GiB。安装器重启、BIOS 第一次从新盘启动时，Kapsel 会自动把新盘写入 `disk`，保留 ISO 作为恢复入口。

```yaml
name: Debian
iso: images/debian-installer.iso
disk_gib: 16
```

安装镜像须能通过 x86-64 BIOS 启动，目标系统须支持 VirtIO 磁盘。`display: terminal` 使用 VirtIO 控制台 `hvc0` 与内置原生终端渲染；`display: screen` 与 ISO 安装模式通过内置本地回环 RFB/VNC 客户端在同一窗口内直接显示图形画面，无需额外的 QEMU 窗口。

`settings.ini` 保存虚拟硬件、加速、终端字号和日志设置。

### 日志

`data/logs/kapsel.log` 记录带 UTC 时间的会话事件，达到 1 MiB 后在下次启动时轮换。`data/logs/qemu.log` 保存 QEMU 输出，两者各保留一份上一版日志。`data/logs/firmware.log` 记录当次 BIOS 的启动结果。点击标题栏日志图标即可在窗口内直接按级别高亮浏览。

| 级别 | 记录内容 |
| --- | --- |
| `INFO` | 启动、磁盘准备、关机请求和正常退出 |
| `WARN` | 关机超时、请求失败和手动强制关闭 |
| `ERROR` | 启动、控制连接和进程异常，附错误码 |
| `DEBUG` | 虚拟硬件和请求的加速模式等排障信息，可在设置中启用 |

## 源码构建

构建环境为 Ubuntu 24.04 x86-64。镜像构建使用独立挂载命名空间，需要 root 和可用的 loop 设备。

```sh
sudo apt-get install cmake ninja-build g++-mingw-w64-x86-64-win32 \
  binutils-mingw-w64-x86-64 pkg-config python3-venv zstd debootstrap \
  grub-pc-bin grub2-common qemu-system-x86 qemu-utils

build_root="$(mktemp -d)"
python3 tools/build_qemu.py --work-dir "$build_root/qemu" --output-dir "$build_root/runtime"
sudo tools/build_debian_image.sh "$build_root/debian.qcow2"
python3 tests/debian_smoke.py "$build_root/debian.qcow2"
python3 tools/package.py --qemu-runtime "$build_root/runtime" \
  --debian-image "$build_root/debian.qcow2" --output-dir "$build_root/artifacts"
```

| 路径 | 职责 |
| --- | --- |
| `src/app/` | 统一暗色主窗口、极简标题栏、GDI+ 抗锯齿主题与设置持久化 |
| `src/views/` | 原生 `libvterm` 终端、内置 RFB 图形屏、空状态/恢复页与同源暗色独立设置/日志窗口 |
| `src/virtualization/` | YAML 配置、QEMU 无头进程、命名管道终端/QMP、回环 VNC 与关机状态机 |
| `src/diagnostics/` | 日志格式、级别和轮换 |
| `images/debian/` | Debian 软件包和启动配置 |
| `third_party/qemu/` | QEMU 版本锁、精简设备清单与后端补丁 |
| `packaging/windows/` | Windows 工具链和应用资源 |
| `tools/`、`tests/` | 构建、打包、验收和发布 |

GitHub Actions 从源码构建 QEMU，在临时写入层验证 Debian 启动、持久化和 NAT，再在 Windows 检查解压后的便携包。通过检查的 `main` 构建会发布 ZIP、QEMU 源码归档和 SHA-256 校验文件。

QEMU 11.1.3 运行时保留 Q35、VirtIO、NAT、VNC 和 BIOS 安装所需设备。内置镜像的 `/usr/share/doc/` 保留上游版权说明，`images/debian.packages` 记录软件包与源码包版本。 [QEMU](https://www.qemu.org/) · [Debian 源码归档](https://snapshot.debian.org/)
