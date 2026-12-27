# 伪装压缩包修复器 · Zip Repair Desk

[English](README.en.md)

有些资源把 ZIP、RAR 或 7Z 接在 MP4 后面，后缀却还留着 `.mp4`。播放器照常能放，解压软件打开却提示不是压缩包。

原因不复杂：播放器只看前面的 MP4 盒子，解压软件从文件头找压缩包签名，两边对不上。这个工具顺着 MP4 的盒子结构找到视频真正结束的位置，把后面的压缩包切出来另存成文件。2.4 起，转换并校验成功后默认删除原文件，只保留切出的压缩包；想保留原文件，在主窗口关掉开关，或给命令行加 `--keep-source`。

![中文界面](preview.png)

## 支持格式

| 格式 | 处理方式 |
| --- | --- |
| ZIP / ZIP64（含 WinZip AES 加密） | 识别并切出 |
| 7Z | 校验结构后切出 |
| RAR5 | 校验结构后切出 |
| RAR4 | 只识别，不自动改写（没有结构校验） |
| CAB / ISO / GZIP / BZIP2 / XZ / ZSTD / TAR / ACE / ARJ / LZH | 只识别 |
| MP4 / MKV / AVI / FLV / ASF / MPEG | 认作视频，提示并非压缩包 |

## 能做什么

- 文件或整个文件夹拖进来就能批量处理，后台跑，随时可以取消。
- 输出放在源文件旁边，也可以统一放进指定目录。重名自动加后缀，不覆盖已有文件。
- 默认只保留压缩包：转换并校验成功后删除原文件（包括伪装用的视频），主窗口的开关可随时关闭。
- 可选：清掉压缩包末尾多余的数据。
- 浅色 / 深色主题，中文 / 英文界面，首次启动跟随系统设置。
- 多线程批量处理：线程档位分低 / 中 / 高三档，按本机逻辑处理器数自动分配（低档留余量、中档取一半、高档用满），也可在命令行指定具体线程数。
- 大文件分块并行复制、元数据缓冲读取和更快的 CRC-32；输出文件预分配，内存占用随线程数和块大小受控。
- 启动后自动检查 GitHub 新版本，关于窗口里可手动重新检查。
- 原生 Win32，C++17 编写；单个 exe 约 400 KB，不用另装运行时。

## 怎么用

1. 双击 `ZipRepairDesk.exe`，不需要管理员权限。
2. 把文件或文件夹拖进窗口，也可以点“添加文件”。
3. 确认状态是“待处理”。“成功后删除原文件，仅保留压缩包”默认开启，想保留原文件就点一下关掉；按需在“线程”里选低 / 中 / 高档，点“开始批量转换”。
4. 处理完点“打开输出位置”。

拖进去的是普通视频、完好的 ZIP，或者只能识别的格式，状态会分别显示“视频文件”“无需转换”“暂不支持”，不会生成多余副本。只有真正切出了新压缩包并且校验通过，原文件才会被删除；无需转换的压缩包、纯视频、转换失败或被取消的文件都会原样保留。

### 打开时出现安全警告

先看“发行商”一栏。显示 **KILL-STAR SX** 说明签名已经生效，警告和证书无关；显示“未知发布者”才需要按 [certs/README.txt](certs/README.txt) 安装根证书。

发布者已经识别出来、仍然弹“打开文件 - 安全警告”，通常是下面两种情况之一：

- **文件带着“来自 Internet”标记。** 浏览器或聊天软件下载的 EXE 会有这个标记。右键文件，打开“属性”勾选“解除锁定”，或者在 PowerShell 里执行 `Unblock-File .\ZipRepairDesk.exe`。
- **文件只有低完整性级别。** 从带低完整性标签的目录里构建或复制出来的 EXE，即使没有网络标记、签名也有效，Windows 仍会把它当成不受信任的程序，每次打开都弹警告；程序写注册表也会被拒绝。`build.ps1` 和 `sign.ps1` 现在都会把输出设为中等完整性。单个文件可以这样修：

```powershell
icacls .\dist\ZipRepairDesk.exe /setintegritylevel Medium
```

整个项目树都受影响时，在项目根目录执行一次：

```powershell
icacls . /setintegritylevel "(OI)(CI)M" /T /C
```

## 从源码构建

需要 MinGW-w64 工具链（`g++`、`windres`、`objcopy`），w64devkit 就可以。在 PowerShell 5 或更高版本里运行：

```powershell
# 工具链在 PATH 里，或设置过 W64DEVKIT 时，可以省略 -Toolchain
.\build.ps1 -Toolchain C:\path\to\w64devkit
```

生成的文件在 `dist\ZipRepairDesk.exe`。加 `-WithCli` 会再编一个命令行版。

编译用了 `-O2`、段回收和静态链接。资源节靠 `objcopy` 加锚点留住，否则会被 `--gc-sections` 回收掉。

## 多线程与命令行

界面和命令行共用同一套线程档位，按本机逻辑处理器数自动分配：

| 档位 | 分配方式 | 64 逻辑核机器上的线程数 |
| --- | --- | --- |
| 低（low） | 逻辑处理器数的 1/4，至少 1 | 16 |
| 中（balanced，默认） | 逻辑处理器数的一半，至少 1 | 32 |
| 高（high） | 全部逻辑处理器 | 64 |

线程数上限为 64。多文件时每个线程处理一个文件；文件数少于线程数时，多余线程会帮忙分块复制大文件（单文件最多 4 个复制线程，块大小 256 KB–1 MB）。实测超过 4 个复制线程收益很小，所以高档主要提升多文件吞吐。

```powershell
ZipRepairDesk-CLI.exe convert --thread-mode low  --output out big.mp4
ZipRepairDesk-CLI.exe convert --thread-mode high --output out file1.mp4 file2.mp4
ZipRepairDesk-CLI.exe convert --threads 8 --output out big.mp4   # 手动指定 1–64
ZipRepairDesk-CLI.exe convert --keep-source --output out big.mp4 # 保留原文件
```

命令行默认同样在转换成功后删除原文件，只保留切出的压缩包；加 `--keep-source` 可以保留原文件。

命令行默认用中档；`--threads` 优先于 `--thread-mode`。线程数写进用户注册表，下次启动沿用。

## 检查更新

主窗口右上角的“检查更新”和关于窗口底部的按钮都会向 GitHub 查询最新版本。程序优先请求 GitHub API；未登录请求被限流时改用公开的 releases / tags Atom 源。仓库还没有已发布版本时会提示“GitHub 上还没有已发布的版本”，不会误报为最新。查询在后台线程进行，不阻塞界面。

## 代码签名与证书

发布包用 KILL-STAR SX 代码签名证书（SHA256）签名，证书体系和 Jpg-Raw-Pair-Cleaner 是同一套：

- 根证书：`certs\KILL-STAR SX Root CA.cer`，装在当前用户的“受信任的根证书颁发机构”下。
- 叶证书：CN=KILL-STAR SX，由上面这个根证书签发。开发机可以把它装进“受信任的发布者”。
- 这一套证书能签所有 KILL-STAR SX 软件，每台电脑上的每个用户装一次根证书就行。

安装步骤在 [certs/README.txt](certs/README.txt)。重新构建后，用本机证书签名：

```powershell
.\sign.ps1 -Thumbprint <证书指纹>
```

脚本用 SHA256，并检查 `Status -eq "Valid"`。每次重新构建都要重新签名。签名只能标明发布者是谁，SmartScreen 或杀毒软件放不放行，它保证不了。

## 测试

```powershell
python tests\run_tests.py         # ZIP / ZIP64、批量、尾部清理、唯一命名、CRC、源文件不变
python tests\test_formats.py      # MP4+7Z、MP4+RAR5、RAR4 只识别、视频判定
python tests\gui_smoke.py         # 操作真实窗口完成一次转换并校验 CRC
python tests\capture_previews.py  # 重新截取中英文界面预览
```

## 许可证

[Apache License 2.0](LICENSE)。Copyright © 2026 KILL-STAR SX。
