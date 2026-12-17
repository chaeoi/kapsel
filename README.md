# Kapsel

Windows x64 便携虚拟机。首次启动在安装配置窗口确认虚拟硬件后，自动从 Debian 官方下载并安装 Debian 13，完成后直接进入 `root@debian` 终端。以后从本地系统盘启动，可离线使用。

[下载 Windows x64 便携包](https://github.com/chaeoi/kapsel/releases/latest)

## 首次启动

在 Windows 10 2004 或更新版本的 x64 系统上，将 ZIP 完整解压到有写入权限的目录，双击 `Kapsel.exe`。首次启动会打开安装配置窗口，确认 CPU 核心数、内存、虚拟硬盘容量和 WHPX 后点击「开始安装」。安装期间请保持联网。程序先下载约 51 MiB 的安装内核和初始文件系统，随后安装器从 Debian 软件仓库下载系统软件包。耗时取决于网络和虚拟化性能。

Kapsel 使用 [Debian 13 官方网络安装文件](https://deb.debian.org/debian/dists/trixie/main/installer-amd64/current/images/netboot/debian-installer/amd64/)中的 `linux` 和 `initrd.gz`，通过 HTTPS 获取并核对同一目录树的 [SHA256SUMS](https://deb.debian.org/debian/dists/trixie/main/installer-amd64/current/images/SHA256SUMS)。安装器通过 [Debian 预配置](https://www.debian.org/releases/trixie/amd64/apb.en.html) 完成分区、安装和终端配置。便携包仅带安装配置归档，无需自行准备 ISO 或空白磁盘模板。

虚拟硬盘默认 4 至 256 GiB 可选（默认 16 GiB，步进 2 GiB），按实际写入量占用宿主机空间。安装阶段临时使用 2 个虚拟 CPU 和 1 GiB 内存。安装后默认使用 1 个虚拟 CPU、512 MiB 内存和用户态 NAT。

仅本地终端 `/dev/hvc0` 自动登录 root。安装时会锁定 root 密码，空密码也无法通过密码验证。能打开 Kapsel 的人就能获得虚拟机内的 root 权限，请妥善保管便携目录。

## 使用

| 操作 | 用法 |
| --- | --- |
| 启动 | 双击 `Kapsel.exe`。重复打开会唤起已有窗口。 |
| 设置 | 点击右上角齿轮或按 `Ctrl+,`。字号立即生效，CPU、内存、WHPX 加速和调试日志设置在下次启动时生效。 |
| 终端 | `Ctrl+Shift+C` / `Ctrl+Shift+V` 复制和粘贴。双击选词，三击选行。 |
| 缩放 | `Ctrl+=`、`Ctrl+-`、`Ctrl+0` 或 `Ctrl+滚轮`。 |
| 重启 | 点击齿轮左侧的刷新图标按钮，重新启动当前系统并应用最新设置。 |
| 退出 | 点击 × 或按 `Alt+F4` 立即关闭窗口并断电。执行 `poweroff` 正常关机后窗口也会自动关闭。 |

重启按钮和关窗都会直接断电。请先保存文件并执行 `sync`，避免丢失尚未写入磁盘的更改。虚拟硬件设置可开启 [WHPX 加速](https://www.qemu.org/docs/master/system/whpx.html)，不可用时自动回退到 TCG。

## 重装和升级

「设置 → 常规 → 重装…」会打开独立的重装配置窗口，可重新选择 CPU、内存、虚拟硬盘容量和 WHPX。取消或关闭该窗口不会修改系统盘或设置。

**点击「删除并重装」后，Kapsel 会停止虚拟机，立即删除 `data/system.qcow2` 和旧设置，再执行首次启动的联网安装流程。** 即使断网或退出，旧盘也无法恢复。请提前退出程序，将 `data/system.qcow2` 备份到其他目录。

重装只保留运行日志和本次选择的新配置。安装中断后再次打开程序，会从头初始化。若旧盘被占用、无法删除，程序会提示错误并停止重装。

升级程序时保留 `data` 文件夹。已有系统盘直接启动，升级不会改动盘内的软件包和系统配置。安装配置的变化只在首次安装或重装时生效。启动失败时可查看日志、重试或进入设置重装。

## 网络和日志

Kapsel 使用 Debian 安装器默认的内核、网卡命名、DHCP 和 DNS 配置，不指定额外软件包，也不配置 mDNS。需要其他工具时，可在虚拟机内通过 APT 安装。

「设置 → 运行日志」可以查看、刷新和复制日志。`data/logs/kapsel.log` 记录启动、重装和退出事件。`install.log` 记录最近一次安装器的控制台输出。`qemu.log` 保存 QEMU 输出，`firmware.log` 记录 BIOS 启动结果。

## 源码构建

构建环境为 Ubuntu 24.04 x86-64。

```sh
sudo apt-get install cmake ninja-build g++-mingw-w64-x86-64-win32 \
  binutils-mingw-w64-x86-64 pkg-config python3-venv zstd cpio \
  qemu-system-x86 qemu-utils
build_root="$(mktemp -d)"
python3 tools/build_qemu.py --work-dir "$build_root/qemu" --output-dir "$build_root/runtime"
python3 tools/package.py --qemu-runtime "$build_root/runtime" --output-dir "$build_root/artifacts"
python3 -m unittest discover -s tests -v
```

`images/debian/` 包含安装应答文件和系统配置。`tools/package.py` 生成安装配置归档 `setup.cpio`，系统盘镜像由程序在安装时按所选容量创建。`src/virtualization/` 负责下载校验、系统初始化、QEMU 和终端通信。

GitHub Actions 在 Windows 上检查安装器启动、单实例和中途取消，发布 ZIP、QEMU 源码归档和校验文件。若已完成一次安装，可在退出 Kapsel 后用 `python3 tests/debian_smoke.py /path/to/data/system.qcow2` 在 Linux 下通过临时写入层验证离线登录、root 密码锁定、持久化、NAT 和正常关机。
