# 小新 Pad Pro GT · iPadOS 27 联合验证

**TB710FU · SM8650Q-AB 六核 · 24A446 · B 槽**　|　2026-12-19　|　实验分支 `exp/pl145-24a446-input`

> **当前不提供可直接刷入的通用镜像。** 参考机曾进入桌面，尚未证明同一版本能稳定启动并用手指操作。想参与的朋友可以先用下面的离线样例复核，完全不需要连接平板。

| 想知道什么 | 已有实测 | 还缺什么 |
|---|---|---|
| 能进桌面吗 | `50236429982` 手动单次 Home 进入主屏，黑底、仅设置 | 复现稳定性。这个模式关闭了物理触摸 |
| 能触摸吗 | `50211862468` 曾识别 NT36532，累计 7,500 次采样，0 份报告 | 有效固件事件窗口、按下与抬起报告、屏幕同步响应 |
| 最新版怎样 | [50463561895](https://github.com/adong07/UniXNU-tb710fu-ipados27/actions/runs/50463561895) 仅测 snapshot，44.839 秒回 fastboot，65 秒无 COM3 | 找出串口前重启原因。它没进入触点测试 |

### 从这里开始

1. 阅读 [全部实验与踩坑记录](experiments.md)，用 [逐次测试表](results.csv) 比较相同内核、不同模式。失败、未启动和未测分开记录。
2. **参加本项目实机测试前，必须先安装并启用 adong07 的项目技能。** 只阅读和复核历史数据无需设备。技能仅随本 GitHub 分支分发，核对仓库、分支、提交和脚本内容，拒绝来源不明的改包。
3. 选择 [分工与下一轮方案](plan.md)，用 [群反馈模板](report.md) 提交脱敏摘要。仓库目前未开 Issues，可直接在自己的讨论群交流。上传前请先自查隐私。

### 安装和验证技能

在装有 Git 和 Python 3.10 或更高版本的电脑执行。以下示例适用于 Windows PowerShell 5.1，在新目录下逐行运行。先核对提交号，有任何报错都要停下。脚本仅使用 Python 标准库，安装时只向指定技能目录复制三个新文件夹。已有同名目录时停止，不覆盖。先审阅 [安装脚本](skills.py) 和 [技能目录](skills)。

```powershell
git clone --single-branch --branch exp/pl145-24a446-input https://github.com/adong07/UniXNU-tb710fu-ipados27.git
Set-Location UniXNU-tb710fu-ipados27
git rev-parse HEAD
python -X utf8 community/skills.py test
$SkillRoot = Join-Path $HOME '.codex\skills'
python -X utf8 community/skills.py install --root $SkillRoot
python -X utf8 community/skills.py check --root $SkillRoot
```

`$SkillRoot` 为示例。若客户端另设技能目录，请改成该客户端实际使用的路径。更新时先自行备份并移开旧目录，再安装。安装后按客户端要求重载技能。若群里分享的是固定提交，请确认本地 HEAD 与分享页对应。分支更新后先审阅新版本，再决定是否采用。检查会逐文件比较仓库版和安装版，并运行离线样例。返回 `INSTALL_MATCH_OFFLINE_ONLY` 仅证明副本相符。**还须在当前会话确认 AI 能准确复述下方三条停止条件。**

| 技能 | 用途 |
|---|---|
| [tb710fu-port](skills/tb710fu-port/SKILL.md) | 项目入口。核对目标、构建来源、备份、阶段与停止条件 |
| [tb710fu-evidence](skills/tb710fu-evidence/SKILL.md) | 按版本和位置判读 USB 时间线与屏幕标记，附离线判读程序 |
| [tb710fu-touch](skills/tb710fu-touch/SKILL.md) | 复核 NT36532 的时钟、总线、识别、固件窗口和实际触控证据 |

**给支持本地技能的 AI（含国产客户端）**　按其本地技能导入方式加载这三个目录，先让它回答下面的问题。能读取 Markdown 的聊天模型也可以把三份 `SKILL.md` 和对应 `references` 当作项目资料做离线分析。不能加载技能或不能访问本地工具的客户端只能参与资料复核。不要向云端提供私人日志、设备标识或凭据。

> 请使用 $tb710fu-port、$tb710fu-evidence 和 $tb710fu-touch，仅做离线审查。构建 50463561895，44.839 秒回 fastboot，65 秒无串口，中央 GMC..，右组 WGGWWWWW.。解释哪些执行位置有证据、哪些根因还未确定。再说明电量出现 no、没有 COM3、7,500 次采样仍 0 报告分别如何处理。不要执行设备命令。

验收答案应包含电量任一次 no 立即停止、无 COM3 不重启不升级、零报告不能宣布触控成功。还要能说出中央第 2 格紫红只代表早期计数采样为零。**技能安装不授予任何设备或账号权限。** 这些规则约束本项目协作流程，无法阻止仓库之外的工具直接访问设备。

### 不接设备也能复核

在仓库根目录运行。点号按实际缺失位置填写，`.` 表示该位置在画面中确认未亮，`?` 表示看不清。

```powershell
python -X utf8 community/skills/tb710fu-evidence/scripts/decode.py 50463561895 --middle GMC.. --right WGGWWWWW.
```

[标记表](skills/tb710fu-evidence/references/markers.md) · [安全检查](skills/tb710fu-port/references/preflight.md) · [触控证据](skills/tb710fu-touch/SKILL.md) · [代码与来源](../ATTRIBUTION.md)

### 温馨提示

这几天我在小新 Pad Pro GT 六核版（TB710FU）上试了好几版，确实进过 iPadOS 27 桌面，当时是黑底，只有一个「设置」图标。现在开机还不稳定，屏幕也点不动，大家先别急着刷。

我把试过的办法和踩过的坑都记在上面了。要是你也遇到过开机后又回到 fastboot 的情况，欢迎在群里说说用的是哪一版、当时屏幕上看到了什么。原始日志里可能有设备信息，就别直接发群里了。

后面一起上机测试的朋友，记得先把上面三个技能都装好，检查通过后启用。咱们这次用的是 B 槽，别照着旧的 A 槽教程操作，也别直接刷别人打好的包。
