# Kapsel

Windows x64 便携虚拟机。解压后双击 `Kapsel.exe`，随包提供的 `kapsel.yml` 会启动 Debian 13 命令行，离线进入 `root@debian`。

[下载 Windows x64 便携包](https://github.com/chaeoi/kapsel/releases/latest)

## 使用

在 Windows 10 2004 或更新版本的 x64 系统上，将 ZIP 完整解压到有写入权限的目录。

| 操作 | 用法 |
| --- | --- |
| 启动 | 双击 `Kapsel.exe`，内置 Tabby 自动打开虚拟机终端。再次双击会切回当前窗口。 |
| 调整终端 | 拖动窗口边缘会更新客户机的终端行列。可在 Tabby 的设置中调整字号、字体和主题。 |
| 管理会话 | 左上角可打开终端或选择配置。右上角齿轮打开 Tabby 设置，在「虚拟机」页调整 CPU、内存、WHPX 和日志选项。 |
| 关机 | 在终端内运行 `poweroff`、关闭终端标签，或在「虚拟机」设置页点击「关机」。客户机超过 10 秒仍未退出时，Kapsel 会提供强制关闭。 |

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

安装镜像须能通过 x86-64 BIOS 启动，目标系统须支持 VirtIO 磁盘。安装过程和图形模式使用 QEMU 窗口，其系统菜单提供设置、日志和关机操作。使用 `display: terminal` 时，Tabby 通过 Windows 命名管道读写 VirtIO 控制台 `hvc0`，窗口尺寸由 Kapsel 通过 QMP 同步给客户机。 [QEMU 启动参数](https://www.qemu.org/docs/master/system/invocation.html)

`settings.ini` 保存虚拟硬件、加速和日志设置。Tabby 的外观与快捷键配置保存在 `runtime/tabby/data/`。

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
| `src/launcher/` | 应用入口、图形模式管理和设置读写 |
| `src/tabby/` | Tabby 的 Kapsel 配置、终端会话和虚拟机设置页 |
| `src/virtualization/` | 磁盘、QEMU 进程和关机状态 |
| `src/diagnostics/` | 日志格式、级别和轮换 |
| `images/debian/` | Debian 软件包和启动配置 |
| `third_party/qemu/` | QEMU 版本锁、设备清单和 Windows 集成补丁 |
| `third_party/tabby/` | Tabby 便携包版本锁和 MIT 许可证 |
| `packaging/windows/` | Windows 工具链和应用资源 |
| `tools/`、`tests/` | 构建、打包、验收和发布 |

打包时下载并校验锁定版本的 Tabby Windows x64 便携包。已有下载可通过 `--tabby-archive PATH` 指定。 [Tabby 1.0.230](https://github.com/Eugeny/tabby/releases/tag/v1.0.230)

GitHub Actions 从源码构建 QEMU，在临时写入层验证 Debian 启动、持久化和 NAT，再在 Windows 检查解压后的便携包。通过检查的 `main` 构建会发布 ZIP、QEMU 源码归档和 SHA-256 校验文件。

QEMU 11.1.3 运行时保留 Q35、VirtIO、NAT 和 BIOS 安装所需设备。内置镜像的 `/usr/share/doc/` 保留上游版权说明，`images/debian.packages` 记录软件包与源码包版本。 [QEMU](https://www.qemu.org/) · [Debian 源码归档](https://snapshot.debian.org/)
