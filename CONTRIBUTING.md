# 贡献指南

感谢你帮助改进 WeTypeX-Next。使用问题和初步想法欢迎在 [Discussions](https://github.com/FengYing1314/WeTypeX-Next/discussions) 交流。报告故障时，请在[本仓库的 Issues](https://github.com/FengYing1314/WeTypeX-Next/issues) 中注明安装来源和版本，便于区分同名的软件包。

向本仓库的 `main` 提交 Pull Request 时，如改动来自其他维护分支，请保留原作者署名并附上提交链接。请说明要解决的具体问题和涉及的模块。

- **Linux 集成**：Fcitx5、桌面环境、显示协议、音频、剪贴板、打包；
- **原版兼容**：特定原版版本或兼容档案下的 ABI、映像加载和运行时管理；
- **上游服务变化**：官方接口、账户或服务行为的变化。

项目结构见[架构说明](docs/architecture.md)，全部文档见[文档索引](docs/README.md)。

## 基本要求

- 不提交原版安装包、二进制、词典、模型、界面资源、账户数据或由它们生成的文件，边界见[发行与打包](docs/distribution.md#内容边界)。
- 如实反映候选、登录、配对、同步、语音、AI 和传输的结果，不伪造成功状态。
- 界面变更请注明参考的原版平台和版本，并写明平台差异。
- ABI 相关改动请注明适用的兼容档案或 `abi` 标识、兼容范围和失败时的行为。
- 日志、截图和示例数据请删除 UIN、设备码、传输码、剪贴板内容及私人文本。

## 代码风格

- C/C++：项目以 C++17 为基线，Fcitx5 插件在新版 Fcitx SDK 下以 C++20 编译；两空格缩进，沿用现有命名风格。
- Python 与 Shell：保持依赖少、出错即退出，为创建的账户或用户内容设置严格权限（目录 `0700`、文件 `0600`）。
- 文档：使用中文撰写，命令、文件名、字段名和程序名保持原文，术语遵循[文档索引](docs/README.md#术语)。

## 提交前检查

Python 模板使用 `.py.in`，Shell 模板使用 `.sh.in`。安装后的命令名不带扩展名。以下命令与 CI 的脚本检查一致。

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON
cmake --build build --parallel
(cd build && ctest --output-on-failure)
for script in scripts/*.sh.in; do
  sh -n "$script"
done
for script in packaging/*.sh; do bash -n "$script"; done
python3 -m py_compile scripts/*.py tools/*.py \
  build/fcitx5-wetypex-syncd build/fcitx5-wetypex-update build/fcitx5-wetypex-sync
python3 -m unittest discover -s tools
```

修改 Nix 打包时，另运行 `nix flake check`。涉及原版运行时、传输或语音时，请在实际环境中运行：

```bash
fcitx5-wetypex-setup --download --accept-upstream-license
fcitx5-wetypex-setup --check --transport
```

## Pull Request

请按 PR 模板填写：

- **改动**：具体问题和改动后的行为；
- **验证**：实际执行的构建、运行和界面验证，以及所用的发行版、架构和桌面环境；
- **兼容性与限制**：适用的原版版本、Linux 环境、兼容范围和仍存在的限制。

改动用户可见的行为、命令或配置字段时，请同步更新对应文档。`README.md` 中的当前版本号由原版更新自动化统一替换，编辑时请遵循[维护者自动化](docs/maintainer-automation.md#规范的更新提交)中的约定。

安全问题请按[安全策略](SECURITY.md)私密报告，不要提交公开 Issue。

## 隔离输入回归

已准备好兼容运行时、安装 Fcitx5 和 Python GObject 绑定的 Linux 开发机可以运行以下检查。使用安装前缀 `/usr` 并启用 AI 和语音构建。暂存目录支持 `lib`、`lib64` 和多架构子目录，无需在系统里预装 WeTypeX。脚本把暂存的插件、后端和工具挂入断网的 Bubblewrap 沙盒，创建临时用户目录和私有 D-Bus 会话。仅只读挂入指定的运行时，不导入现有词库、偏好或身份。设备服务、语音、V 工具栏与 AI 助手使用合成响应，脚本检查 Fcitx 确实加载了暂存插件。测试覆盖候选回复延迟、翻页与取消、六种日期和时间入口、词条逐字提交、敏感输入框和设备开关。已安装 Fcitx Kimpanel 模块时，给以下命令追加 `--kimpanel` 可测试多行面板的分批加载、取消和选词。

~~~bash
stage=$(mktemp -d)
DESTDIR="$stage" cmake --install build
python3 tools/check_input.py --prefix "$stage/usr" \
  --runtime "${XDG_DATA_HOME:-$HOME/.local/share}/fcitx5-wetypex/runtime"
~~~

## 语音服务版本

新增影响常驻语音服务的实现文件、协议或模型清单时，同步更新 `cmake/voice-sources.txt`。CMake 安装的启动器和源码运行的控制服务使用同一清单计算版本。可用 `python3 -m unittest tools.test_voice_jobs` 检查控制服务重启判定、终态和转写边界。实际音频解码用例需要 FFmpeg。
