# 笼中鸟，快快逃（Cage Bird PRO）

围绕“联结”的 UE5 C++ 双人合作恐怖解谜：分房锁闭、投掷拼图共享大厅、换灯引怪、3 秒破门、红蓝六角星连钉。

![Stage 0 教学](Docs/screenshots/01_stage0_lobby.png)

## 快速试玩

**前往 Releases 下载 Windows x64 Shipping 成品：** [Releases · 最新版](../../releases/latest)

- 下载文件：`CageBirdPro_Win64_Shipping_v1.0.zip`（约 444.3 MiB，完整可运行，含 `HJY_ALQ.exe`、启动 bat 与 README）。
- 解压后启动：
  - 单人演示：`启动单人演示.bat`
  - 双人：先运行 `启动Host.bat`，再运行 `启动Client.bat`
- 操作：A/B 均为 `WASD + 鼠标`；A 拾取 = `R`、B 拾取 = `T`；`G` 或鼠标左键蓄力投掷；通关/被吃页 `R` / `Enter` 重开；`ESC` 退出；单人演示 `F1–F4` 跳关。

## 核心玩法与特色

- **Stage0 教学**：移动、观察、拾取与投掷的基础教学。
- **Stage1 投掷 / 换灯 / 3 秒破门**：分房锁闭；把散落拼图投入共享大厅、通过换灯与互相配合处理怪物，并在 3 秒窗口内破门。
- **Stage2 12 秒表 + 两房绿 + 5/5**：倒计时压力下恢复两间房的灯况，集齐 5/5 拼图推进。
- **Stage3 红蓝六角星**：A 的 3 枚蓝钉与 B 的 3 枚红钉分别闭合三角，共同组成六角星后由门边确认通关；错钉拒绝，未满按门会回滚。
- **Stage4 手绘结尾动画与统计**：通关后播放手绘结尾（笼子线稿 → 蓝红线条 → 彩色分镜），随后进入通关统计；`R` / `Enter` 可重开。
- **同机联机**：Listen Server 服务器权威、`State` 属性复制、Server RPC 与快照回滚；支持 Stage0–4 的完整 Host/Client 流程。
- **美术与表现**：手绘 UI / 分镜、CSP/Boss 模型、程序化张嘴与动作。

## 技术架构

- `ACageBirdGameManager`：服务器权威状态机（Stage0→Stage4）、计时/计数、通关与被吃回滚、六钉校验、重置与重启。
- `UCageBirdLightTimerComponent`：换灯冷却、倒计时与大厅灯权状态。
- `ACageBirdMonsterAI` / `ACageBirdWhiteboxMonsterAI`：巡逻与换灯引怪、近身咬合、可打断前摇与状态回滚。
- `ACageBirdPlayerController`：输入、鼠标视角、拾取/投掷/门按钮交互与 Server RPC。
- `ACageBirdWhiteboxPawn` / `ACageBirdWhiteboxHUD`（以及 `CageBirdWhiteboxActors.h` 的白盒门、钉子、开关、拼图板等）：可交互白盒与全部 HUD 表现；`CageBirdHudUI.cpp` 负责 HUD 和 Stage4 结尾动画。
- 工程为 UE 5.8 C++；主逻辑在 `Source/CageBirdPro`，另有工程模板模块 `Source/HJY_ALQ`。

## 操作说明

- **玩家 A**：`WASD` + 鼠标；`R` 拾取/交互；`G` 或鼠标左键蓄力投掷。
- **玩家 B**：`WASD` + 鼠标；`T` 拾取/交互；`G` 或鼠标左键蓄力投掷。
- 通关/被吃页面：`R` 或 `Enter` 重开；`ESC` 退出。
- **单人演示**：`F1`→Stage1、`F2`→Stage2、`F3`→Stage3、`F4`→Stage4（按当前阶段递增跳转；用于快速看后期内容）。单人演示的 Stage3 由 F4 构造 6 钉通关，不能仅凭单人把 B 的红钉全部连满。
- **双人 Host/Client**：同一台机器先开 Host，再开 Client 连接 `127.0.0.1`；同一局域网填写 Host 的 IPv4（并允许系统防火墙通信）；跨网络先用 ZeroTier / Radmin VPN 建虚拟局域网，再连接虚拟 IP。游戏不包含公网穿透、NAT 中继或公网大厅。

## 仓库说明

本仓库是**轻量源码 / 文档仓库**，便于快速 clone 与代码审查：刻意不包含 `Content/`、`Binaries/`、`Intermediate/`、`Saved/`、`DerivedDataCache/`、`Build/`、`.vs/`、`*.sln`、旧备份、日志与压缩包，也没有启用 Git LFS。

因此 clone 后不能直接启动游戏；请从 [Releases](../../releases/latest) 下载完整的 Windows x64 Shipping 成品包（或使用网盘完整工程链接）。完整 Content 工程的网盘链接：**待补充（由维护者填写）**。

## 素材与 AI 说明

地图、美术、UI、CSP 分镜、Boss 模型为用户自制原始素材；玩法与工程实现为个人作品。参考了 UE 官方模板与官方文档；无外部成品抄袭。

AI 仅用于代码辅助、测试脚本、文档整理与占位音/合成音；美术与手绘分镜由用户创作。部分音效为程序合成的占位音，通关音乐使用用户提供的素材；正式素材以完整工程的 Content 为准。

## 文档

- [答辩代码速查表](Docs/答辩代码速查表.md)
- [最终验收摘要](Docs/最终验收摘要.md)
- [录屏脚本](Docs/录屏脚本.md)（原文件：录屏分镜脚本）
- [Release Notes / 已知限制](RELEASES_NOTES.md)

## 截图

![Stage 1 锁房与投掷](Docs/screenshots/02_stage1_lock.png)

![Stage 3 红蓝六角星](Docs/screenshots/03_stage3_hexagram.png)

![Stage 4 手绘结尾动画（原始白底彩漫分镜）](Docs/screenshots/04_stage4_ending.png)
