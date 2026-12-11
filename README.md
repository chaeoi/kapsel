# Kapsel

Windows x64 便携虚拟机。解压后双击 `Kapsel.exe`，随包提供的 `kapsel.yml` 会启动 Debian 13 命令行，离线进入 `root@debian`。

[下载 Windows x64 便携包](https://github.com/chaeoi/kapsel/releases/latest)

## 使用

在 Windows 10 2004 或更新版本的 x64 系统上，将 ZIP 完整解压到有写入权限的目录。

| 操作 | 用法 |
| --- | --- |
| 启动 | 双击 `Kapsel.exe` 进入会话。再次双击会切回当前会话。 |
| 调整终端 | 拖动窗口边缘会更新行列。可通过标题栏左侧的会话菜单调整字号，或按 `Ctrl+=`、`Ctrl+-`、`Ctrl+0`。 |
| 管理会话 | 标题栏左侧提供启动器和会话菜单，右侧齿轮打开设置。会话菜单也可从 `Alt+Space` 打开。 |
| 关机 | 在终端内运行 `poweroff`、在会话菜单点击「关机」，或关闭会话窗口。客户机超过 10 秒仍未退出时，启动器会提供强制关闭。 |

默认使用 1 个虚拟 CPU、512 MiB 内存和用户态 NAT。随包提供的 Debian 磁盘容量为 4 GiB。「设置」可调整 CPU 数、内存，或选择优先使用 WHPX。WHPX 初始化失败时，QEMU 回退到 TCG。 [WHPX 文档](https://www.qemu.org/docs/master/system/whpx.html)

### 启动配置

在与 `Kapsel.exe` 同级的 `kapsel.yml` 中指定镜像。相对路径从便携包目录解析。

```yaml
name: Debian 13
disk: data/system.qcow2
seed: images/debian.qcow2
display: terminal
```

1. 填写了 `disk` 就启动该 QCOW2 磁盘。首次启动时，如果该盘还没有创建，会复制配置里的 `seed`。关机后可以复制工作磁盘备份。
2. 同时填写 `disk` 和 `iso` 时，磁盘优先。磁盘无法打开或 BIOS 找不到可启动系统时，界面会报错。ISO 存在时，可选择「从 ISO 启动」。
3. 要直接全新安装，只填写 `iso`。安装使用 `data/` 下新建的 QCOW2，大小由 `disk_gib` 设置，默认 16 GiB。安装器重启、BIOS 第一次从新盘启动时，Kapsel 会把新盘写入 `disk`，保留 ISO 作为恢复入口。

```yaml
name: Debian
iso: images/debian-installer.iso
disk_gib: 16
```

安装镜像须能通过 x86-64 BIOS 启动，目标系统须支持 VirtIO 磁盘。安装过程和新系统使用 QEMU 屏幕。使用 `display: terminal` 时，虚拟机通过 VirtIO 控制台 `hvc0` 输出。 [QEMU 启动参数](https://www.qemu.org/docs/master/system/invocation.html)

`settings.ini` 保存虚拟硬件、加速和日志设置。

### 日志

`data/logs/kapsel.log` 记录带 UTC 时间的会话事件，达到 1 MiB 后在下次启动时轮换。`data/logs/qemu.log` 保存 QEMU 输出，两者各保留一份上一版日志。`data/logs/firmware.log` 记录当次 BIOS 的启动结果。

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
| `src/launcher/` | Win32 启动器和设置 |
| `src/windows/` | 启动器与 QEMU 共享的标题栏及会话菜单 |
| `src/virtualization/` | 磁盘、QEMU 进程和关机状态 |
| `src/diagnostics/` | 日志格式、级别和轮换 |
| `images/debian/` | Debian 软件包和启动配置 |
| `third_party/qemu/` | QEMU 版本锁、设备清单和终端补丁 |
| `packaging/windows/` | Windows 工具链和应用资源 |
| `tools/`、`tests/` | 构建、打包、验收和发布 |

标题栏布局和窗口按钮图形移植自 Tabby，MIT 许可证随包提供。 [Tabby 标题栏源码](https://github.com/Eugeny/tabby/tree/v1.0.230/tabby-core/src/components)

GitHub Actions 从源码构建 QEMU，在临时写入层验证 Debian 启动、持久化和 NAT，再在 Windows 检查解压后的便携包。通过检查的 `main` 构建会发布 ZIP、QEMU 源码归档和 SHA-256 校验文件。

QEMU 11.1.3 运行时保留 Q35、VirtIO、NAT 和 BIOS 安装所需设备。内置镜像的 `/usr/share/doc/` 保留上游版权说明，`images/debian.packages` 记录软件包与源码包版本。 [QEMU](https://www.qemu.org/) · [Debian 源码归档](https://snapshot.debian.org/)
