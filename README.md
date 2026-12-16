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
| 设置 | 点击右上角齿轮或按 `Ctrl+,`。字号立即生效，CPU、内存、WHPX 加速和调试日志设置在下次启动时生效。 |
| 退出 | 点击主窗口 × 或按 `Alt+F4` 立即关闭窗口并断电。已写入系统盘的数据会保留，未保存或尚未写入磁盘的更改可能丢失。重要操作后建议先在 Debian 中运行 `sync`。 |

默认使用 1 个虚拟 CPU、512 MiB 内存、4 GiB 系统盘和用户态 NAT。在「虚拟硬件」中可以开启优先使用 WHPX，不可用时自动回退到 TCG。 [WHPX 文档](https://www.qemu.org/docs/master/system/whpx.html)

## 重装 Debian

在「设置 → 常规」点击「重装…」，确认「清空并重装」后会结束当前会话，恢复内置 Debian 13 和应用默认设置，然后自动启动。Debian 启动失败时也可以打开设置重装。

**重装会清空虚拟机内的文件和已安装的软件，无法撤销。** 如需完整备份，先退出 Kapsel，再将 `data/system.qcow2` 复制到其他目录。

- 首次启动和重装均从 `images/debian.qcow2` 创建临时副本。便携包会校验副本的 SHA-256，通过后才会替换系统盘。校验失败时，请从同一版本的原始 ZIP 重新解压内置文件。
- 重装会重置 `data/config.ini`，保留运行日志。升级时沿用 `data/system.qcow2`，忽略旧配置中的虚拟机名称、显示方式和自选磁盘路径。其他路径的磁盘文件不会被修改。

## 运行日志

「设置 → 运行日志」可以查看、刷新和复制日志。`data/logs/kapsel.log` 记录启动、重装和退出事件，达到 1 MiB 后在下次启动时轮换。`qemu.log` 保存 QEMU 输出，`firmware.log` 记录 BIOS 启动结果。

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
| `src/views/` | 支持自动重排的原生 `libvterm` 终端、启动失败页、设置和日志窗 |
| `src/virtualization/` | Debian 系统盘初始化与校验、QEMU 进程、命名管道终端和 QMP |
| `src/diagnostics/` | 日志格式、级别和轮换 |
| `images/debian/` | Debian 软件包和启动配置 |
| `third_party/qemu/` | QEMU 版本锁、精简设备清单与后端补丁 |
| `packaging/windows/` | Windows 工具链和应用资源 |
| `tools/`、`tests/` | 构建、打包、验收和发布 |

GitHub Actions 从源码构建 QEMU，在临时写入层验证 Debian 启动、持久化和 NAT，再在 Windows 验证便携包的启动、关窗退出和重装流程。通过检查的 `main` 构建会发布 ZIP、QEMU 源码归档和 SHA-256 校验文件。

QEMU 11.1.3 运行时使用 Q35、VirtIO、NAT 和 BIOS。内置镜像的 `/usr/share/doc/` 保留上游版权说明，`images/debian.packages` 记录软件包与源码包版本。 [QEMU](https://www.qemu.org/) · [Debian 源码归档](https://snapshot.debian.org/)
