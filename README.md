<!-- markdownlint-disable MD041 MD028 -->
<p align="center">
  <img src="data/icons/hicolor/256x256/apps/fcitx5-wetypex.png" width="112" alt="WeTypeX 图标">
</p>

<h1 align="center">WeTypeX-Next</h1>

<p align="center">
  将微信输入法 macOS 版的原版输入核心接入 Linux 上的 Fcitx5。基于 WeTypeX，由社区独立维护。
</p>

<p align="center">
  <img src="https://img.shields.io/badge/Linux-x86--64%20%7C%20ARM64-FCC624?style=flat-square&logo=linux&logoColor=black" alt="Linux x86-64 与 ARM64">
  <img src="https://img.shields.io/badge/Input-Fcitx5-27A7E7?style=flat-square" alt="Fcitx5">
  <a href="LICENSE"><img src="https://img.shields.io/badge/License-MIT-blue?style=flat-square" alt="MIT 许可证"></a>
</p>

<p align="center">
  <a href="#安装">安装</a> ·
  <a href="docs/README.md">使用文档</a> ·
  <a href="https://github.com/FengYing1314/WeTypeX-Next/releases">版本发布</a> ·
  <a href="https://github.com/FengYing1314/WeTypeX-Next/issues">问题反馈</a> ·
  <a href="https://github.com/FengYing1314/WeTypeX-Next/discussions">社区讨论</a>
</p>

## 安装

WeTypeX-Next 分发开源适配层，支持 x86-64 和 ARM64。装好适配层后，通过[首次设置](#首次设置)从微信输入法官方渠道准备原版运行时。

| 系统或环境 | 安装方式 |
| --- | --- |
| Arch Linux、Arch Linux ARM 及衍生版 | 使用[项目签名软件源](https://fengying1314.github.io/WeTypeX-Next/)的原生包，也可从 AUR 安装 |
| Debian 12/13、Ubuntu 22.04/24.04/26.04 | 使用项目 `stable` 软件源或下载[标准 deb](docs/installation.md#标准-deb) |
| Ubuntu 20.04 | 先准备兼容的稳定版 Fcitx5，再安装 [legacy deb](docs/installation.md#ubuntu-2004-legacy-deb) |
| Fedora | 使用项目 DNF 软件源或下载 [RPM 包](docs/installation.md#fedora-与兼容的-rpm-发行版) |
| NixOS | 将 `fcitx5-wetypex-next` 加入 [Fcitx5 的 NixOS 配置](docs/installation.md#nixos) |
| Flatpak 版 Fcitx5 | 从项目软件源安装 [WeTypeX 扩展](docs/flatpak.md#安装和首次设置)，再按扩展说明准备运行时 |

Arch 用户已安装 `paru` 时，可安装使用本项目预编译包的 AUR 版本。要安装当前正式版，请以项目签名软件源或 Releases 为准。AUR 的版本以其包页面为准。

```bash
paru -S fcitx5-wetypex-next-bin
```

也可选择 AUR 源码包 `fcitx5-wetypex-next`。AUR 二进制包、源码包和项目原生包按所选渠道安装其中一种即可。包与渠道的区别见 [AUR 说明](docs/installation.md#aur)。

手动安装时，到 [Releases](https://github.com/FengYing1314/WeTypeX-Next/releases/latest) 选择 `fcitx5-wetypex-next` 对应的格式和架构，并按 `SHA256SUMS` 校验。文件名、安装命令、[源码构建](docs/installation.md#从源码构建)和[便携归档](docs/installation.md#便携归档)见[安装指南](docs/installation.md#选择发行格式)。旧 CPU 如需兼容执行，参阅 [CPU 要求](docs/architecture.md#cpu-指令集与兼容执行)和 [ARM64 支持](docs/arm64.md)。

> [!NOTE]
> 已安装 `fcitx5-wetypex` 的用户可通过旧包名过渡版接收更名提示，也可直接安装对应的新包。按[迁移步骤](docs/installation.md#从旧包名迁移)换包并重启 Fcitx5，即可继续使用本机配置、词库和配对身份。

## 首次设置

1. 安装适配层后重启 Fcitx5。在 KDE Plasma Wayland 上，从「系统设置 → 键盘 → 虚拟键盘」依次选择「无」和「Fcitx 5」，每次都应用，或注销后重新登录。在 X11 或由用户独立启动 Fcitx5 的会话中，运行 `fcitx5 -r -d`。 [重启说明](docs/installation.md#重启-fcitx5)
2. 打开 Fcitx5 配置，将 **WeTypeX** 添加到输入法列表。
3. 打开 WeTypeX 完整设置，在「升级和反馈」点击「下载并更新原版核心」。阅读并接受微信输入法的许可后继续。 [微信输入法软件许可及服务协议](https://z.weixin.qq.com/web/agreement)

也可以用日常桌面账号在终端准备运行时，再重启 Fcitx5 并添加 WeTypeX。

```bash
fcitx5-wetypex-setup --download --accept-upstream-license
```

原版核心下载完成后，切到 WeTypeX 输入 `nihao`，确认候选能正常显示。可用 `fcitx5-wetypex-setup --check` 检查核心和资源，离线环境请参阅[官方 ZIP 导入步骤](docs/runtime-updates.md#离线准备)。

## 功能概览

| 能力 | Linux 集成方式 |
| --- | --- |
| 全拼、双拼、五笔 | 使用原版核心生成候选，支持内嵌预编辑、分页和选词 |
| 智能拼写与云候选 | 联网并完成设备配对后可用云候选，云端新增项带 ☁ 标记 |
| 表情 | 普通 emoji 照常可用。可识别的微信客户端还可推荐微信表情 |
| 设备与剪贴板 | 六位匹配码配对，设备组可双向同步文字和 PNG 图片 |
| 个人词库与常用语 | 设备组同步处于预览阶段，全拼可使用[本地扩展词库](docs/configuration.md#本地扩展词库) |
| 语音输入 | 默认使用原版在线识别，也可下载微信输入法官方或第三方模型进行本地识别 |
| 问 AI | `=` 打开本地预览，编辑确认后发送问题 |
| 隔空传送 | 支持传输码和二维码。与 Mac 双向传输已实测，手机主动邀请仍待验证 |
| V 模式 | 计算、剪贴板、常用语和符号快捷栏 |

日常桌面验证主要在 Arch Linux 的 KDE Plasma Wayland 会话中进行。CI 在 Ubuntu 和 Debian 容器中验证软件包安装及设置窗口，并在构建基线环境中运行真实原版核心。各项能力的验证范围见[功能状态](docs/feature-status.md)。

## 工作方式

适配层包含 Fcitx5 插件、兼容宿主、设置界面和命令行工具。首次设置时，从微信输入法官方渠道下载兼容档案，校验 SHA-256，再将原版输入核心、词典和资源准备到用户目录。当前默认核心为 3.0.4.702，隔空传送、语音 VAD 和部分界面资源来自 2.2.3.657。

云候选、设备同步、在线语音和问 AI 使用上游服务。可在设置的「输入」页开启单机模式，本地离线语音仍可用。内置更新检查可在「升级和反馈」中控制。 [联网设置](docs/configuration.md#输入) · [架构说明](docs/architecture.md)

## 日常使用

| 按键 | 作用 |
| --- | --- |
| `Shift` | 单独按下并松开时切换中英文 |
| `Ctrl + .` | 在当前输入框临时切换中英文标点；默认标点在设置“输入”页中选择 |
| `-` / `=`、`[` / `]` | 组合输入时上下翻页 |
| `=` | 普通输入框没有组合时，预览光标前文本，确认后提问 |
| `v` 后按空格 | 中文全拼下打开 V 快捷栏；`v1+1` 等算式直接计算 |
| `Ctrl + Win + Shift` | 启动或结束语音输入 |
| `Ctrl + Win` | 按住说话，松开结束 |

运行 `fcitx5-wetypex-settings` 可打开完整设置，Fcitx5 的配置页也提供该入口。设备配对与同步开关在完整设置的「跨设备」页中。 [配置参考](docs/configuration.md) · [按键与输入模式](docs/input-handling.md) · [Hyprland 兼容](docs/hyprland.md)

常用命令：

```bash
fcitx5-wetypex-settings                  # 打开完整设置窗口
fcitx5-wetypex-setup --status            # 查看当前、默认和待应用的原版运行时
fcitx5-wetypex-setup --check --transport # 检查运行时，并测试本地 TLS 传输通道
fcitx5-wetypex-account network-info      # 检查网络组件与 ARM64 执行方式，不联网
fcitx5-wetypex-account group-info        # 查看设备组和同步功能位
fcitx5-wetypex-account pairing-code      # 生成新的六位匹配码
fcitx5-wetypex-account sync-now          # 请求同步个人词库与常用语
```

## 更新

- **适配层**按安装渠道更新。项目软件源使用 Pacman、APT 或 DNF，AUR 使用 AUR 助手，Nix 和 Flatpak 通过各自渠道更新。启用了内置更新器的原生包也可在设置里检查 Releases，下载并校验后提示安装。
- **原版运行时**在用户目录内更新。新档案准备完成后，等输入、语音和其他请求结束再切换。回退与清理可在完整设置中操作。 [运行时更新指南](docs/runtime-updates.md)

更新或更换适配层软件包后，请[重启 Fcitx5](docs/installation.md#重启-fcitx5)。

## 数据目录

原生安装使用以下默认路径。Flatpak 扩展使用自己的[配置和数据目录](docs/flatpak.md#更新和数据位置)。

| 内容 | 默认位置 |
| --- | --- |
| 当前原版运行时（指向当前版本代） | `~/.local/share/fcitx5-wetypex/runtime` |
| 运行时版本代、数据快照与迁移前的原目录 | `~/.local/share/fcitx5-wetypex/runtime-generations` |
| 账户身份与原版业务状态 | `~/.local/share/fcitx5-wetypex/account` |
| 用户词库、常用语、语音与同步状态 | `~/.local/share/fcitx5-wetypex/state` |
| 原版界面资源 | `~/.local/share/fcitx5-wetypex/ui` |
| 官方 ZIP 与共享只读文件缓存 | `~/.cache/fcitx5-wetypex/archives` |
| 已下载的适配层更新包 | `~/.cache/fcitx5-wetypex/updates` |
| WeTypeX 配置 | `~/.config/fcitx5/wetypex.json` |

卸载软件包会保留这些用户数据。需要重新配对时，按[故障排查](docs/troubleshooting.md#重新配对)先备份再操作。

## 故障排查

```bash
fcitx5-wetypex-setup --check
fcitx5-diagnose | less
```

| 现象 | 处理 |
| --- | --- |
| 输入法列表中没有 WeTypeX | 重启 Fcitx5，再用 `fcitx5-diagnose` 检查插件搜索路径 |
| 提示核心不可用 | 运行 `fcitx5-wetypex-setup --status` 和 `--check`，按输出重新准备运行时 |
| 没有云候选 | 确认单机模式关闭，并用 `fcitx5-wetypex-account group-info` 检查设备身份 |
| 语音没有结果 | 确认默认输入设备可用，再运行 `fcitx5-wetypex-voice status`；VAD 模型缺失时按[修复语音资源](docs/voice-input.md#修复语音资源)恢复 |
| 界面缺少图标 | 运行 `fcitx5-wetypex-setup --icons-only --download --accept-upstream-license` |

更多情形见[故障排查](docs/troubleshooting.md)。

## 文档

完整目录见[文档索引](docs/README.md)。

## 参与开发

- [报告问题或提交具体功能建议](https://github.com/FengYing1314/WeTypeX-Next/issues/new/choose)时，请附上安装来源、版本或提交号、系统环境及复现步骤。请先移除日志中的账户、设备码、剪贴板和输入内容。
- 使用疑问、桌面配置和维护方向欢迎在 [Discussions](https://github.com/FengYing1314/WeTypeX-Next/discussions) 交流。
- 提交代码或文档前请阅读[贡献指南](CONTRIBUTING.md)。安全问题请按[安全策略](SECURITY.md)私密报告。

## 项目来源与维护

[panxuc](https://github.com/panxuc) 创建了 [WeTypeX](https://github.com/panxuc/fcitx5-wetypex)，让 Linux 用户可以在 Fcitx5 中使用微信输入法的原版核心。原项目于 2026 年 12 月 14 日宣布停止开发和维护。感谢 panxuc 和每一位贡献者，也感谢帮助[恢复提交历史](https://github.com/FengYing1314/fcitx5-wetypex/pull/2)的社区成员。

我们从原项目停更前的[最后一次提交](https://github.com/FengYing1314/WeTypeX-Next/commit/4fa35324affddfacb7ea13fa92b34a927056d80c)继续开发，保留原始提交、作者署名和 [MIT 许可](LICENSE)。我们会改进日常输入体验，适配不同的 Linux 桌面和新版输入核心，并维护安装包与更新渠道。欢迎其他维护分支的开发者一起讨论问题、分享修复。

## 许可与声明

WeTypeX-Next 沿用原项目的 [MIT License](LICENSE)。libkqueue 等第三方组件保留各自的上游许可。原版程序、词典、模型、界面资源、服务和商标归各自权利人所有，不受本项目许可证覆盖；详见 [NOTICE](NOTICE)。

本项目未经腾讯或其关联公司授权或背书。项目调用官方服务完成账户、同步和联网功能，不提供绕过账户验证、伪造同步状态或替代官方服务的实现。上游协议、接口和服务可能随时变化。

如对本仓库的内容有权利方面的疑问，请[联系 WeTypeX-Next 维护者](https://github.com/FengYing1314/WeTypeX-Next/issues)。请勿在公开页面提交个人资料或敏感文件。
