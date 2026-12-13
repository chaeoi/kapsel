# Kapsel

Windows x64 便携虚拟机。解压后直接双击 `Kapsel.exe`，无需任何外挂配置文件，即可在统一原生暗色终端窗口中离线启动内置 Debian 13（`root@debian`）。

[下载 Windows x64 便携包](https://github.com/chaeoi/kapsel/releases/latest)

## 使用

在 Windows 10 2004 或更新版本的 x64 系统上，将 ZIP 完整解压到有写入权限的目录。

| 操作 | 用法 |
| --- | --- |
| 启动 | 双击 `Kapsel.exe` 直接进入会话，首次启动自动从 `images/debian.qcow2` 初始化工作磁盘 `data/system.qcow2`。再次双击会唤起当前窗口。 |
| 终端交互 | 内置 `libvterm` 原生终端，支持 UTF-8 / 中文、256 色与真彩色、5000 行回滚、鼠标拖拽选区 / 双击选词 / 三击选行、`Ctrl+Shift+C` / `Ctrl+Shift+V`（及暗色右键菜单）复制粘贴。 |
| 缩放与自动重排 | 拖动窗口边缘或按 `Ctrl+=`、`Ctrl+-`、`Ctrl+0` / `Ctrl+滚轮` 缩放字号时，已输出内容与历史回滚会自动重排，并同步更新 VirtIO 控制台 `hvc0` 行列（角落短暂显示当前尺寸）。 |
| 电源与设置 | 顶部极简标题栏提供电源菜单（优雅关机 / 重启 / 强制关闭）与设置入口（`Ctrl+,`）。虚拟机名称、显示模式、磁盘/ISO 选择、系统重置、CPU/内存/WHPX 加速、终端字号与运行日志全部集中在自绘暗色设置窗内完成，配置自动保存在 `data/config.ini`。 |
| 关机 | 在终端内运行 `poweroff`、点击标题栏电源菜单中的「优雅关机」，或直接关闭主窗口。客户机超过 10 秒仍未退出时，窗口顶部会显示非阻塞提示条，可继续等待或强制关闭。 |

默认使用 1 个虚拟 CPU、512 MiB 内存和用户态 NAT。随包提供的 Debian 磁盘容量为 4 GiB。在设置窗「虚拟硬件」中可调整 CPU 数、内存，或开启优先使用 WHPX（不可用时 QEMU 自动回退到 TCG）。 [WHPX 文档](https://www.qemu.org/docs/master/system/whpx.html)

### 镜像、图形屏与 ISO 安装

在设置窗「虚拟机」页面可直接完成全部镜像管理，无需手动编辑任何文本配置：

1. **切换磁盘或重置系统**：通过文件选择器指定任意 QCOW2 工作磁盘；停机状态下可一键「重置系统」，下次启动将从内置 Debian 镜像重新初始化。
2. **终端 / 图形屏模式**：内置 Debian 使用 `终端 (hvc0)`；安装其他 Linux / 图形系统时可切换为 `图形屏 (VGA)`，通过内置本地回环 RFB/VNC 客户端在同一窗口内直接显示，顶栏自动提供 `Ctrl+Alt+Del`。
3. **ISO 全新安装或恢复**：选择安装 ISO 并设定新盘容量（默认 16 GiB），点击「从 ISO 安装启动」即在 `data/` 下新建 QCOW2 磁盘并引导安装器；安装器重启、BIOS 首次从新盘启动后，Kapsel 会自动将新盘保存为当前工作磁盘。

### 日志

`data/logs/kapsel.log` 记录带 UTC 时间的会话事件，达到 1 MiB 后在下次启动时轮换；`data/logs/qemu.log` 保存 QEMU 输出；`data/logs/firmware.log` 记录当次 BIOS 启动结果。所有日志均可直接在设置窗「运行日志」中按级别着色浏览、刷新或一键复制。

| 级别 | 记录内容 |
| --- | --- |
| `INFO` | 启动、磁盘准备、关机/重启请求和正常退出 |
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
| `src/app/` | 统一暗色主窗口、极简标题栏、GDI+ 抗锯齿主题与统一内置配置 |
| `src/views/` | 支持自动重排的原生 `libvterm` 终端、内置 RFB 图形屏、空状态页与自绘暗色设置/日志窗 |
| `src/virtualization/` | QEMU 无头进程、命名管道终端/QMP、回环 VNC 与关机状态机 |
| `src/diagnostics/` | 日志格式、级别和轮换 |
| `images/debian/` | Debian 软件包和启动配置 |
| `third_party/qemu/` | QEMU 版本锁、精简设备清单与后端补丁 |
| `packaging/windows/` | Windows 工具链和应用资源 |
| `tools/`、`tests/` | 构建、打包、验收和发布 |

GitHub Actions 从源码构建 QEMU，在临时写入层验证 Debian 启动、持久化和 NAT，再在 Windows 检查解压后的便携包。通过检查的 `main` 构建会发布 ZIP、QEMU 源码归档和 SHA-256 校验文件。

QEMU 11.1.3 运行时保留 Q35、VirtIO、NAT、VNC 和 BIOS 安装所需设备。内置镜像的 `/usr/share/doc/` 保留上游版权说明，`images/debian.packages` 记录软件包与源码包版本。 [QEMU](https://www.qemu.org/) · [Debian 源码归档](https://snapshot.debian.org/)
