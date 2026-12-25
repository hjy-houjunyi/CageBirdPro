笼中鸟，快快逃（Cage Bird PRO）
====================================

围绕“联结”的 UE5 C++ 双人合作恐怖解谜：分房锁闭、投掷拼图共享大厅、换灯引怪、3秒破门、红蓝六角星连钉。
个人作品：侯君仪。

快速试玩
--------
前往本仓库的 GitHub Releases 页面，下载最新 v1.0 的 Windows x64 Shipping 成品：
  CageBirdPro_Win64_Shipping_v1.0.zip
（完整可运行，包含 HJY_ALQ.exe、启动 bat、README 和完整运行目录。）

解压后：
  * 单人演示：运行 启动单人演示.bat
  * 双人：先运行 启动Host.bat，再运行 启动Client.bat
  * 同机连接 127.0.0.1；局域网填 Host IPv4；跨网络先用 ZeroTier/Radmin VPN。

操作：
  * A/B 均使用 WASD + 鼠标
  * A 使用 R 拾取/交互，B 使用 T 拾取/交互
  * G 或鼠标左键蓄力投掷
  * 通关/被吃页 R 或 Enter 重开，ESC 退出
  * 单人演示 F1→Stage1、F2→Stage2、F3→Stage3、F4→Stage4

核心流程
--------
Stage0 教学 -> Stage1 投掷/换灯/3秒破门 -> Stage2 12秒表+两房绿+5/5
-> Stage3 A蓝3+B红3六角星 -> Stage4 手绘结尾动画与统计。
Listen Server 服务器权威、State 复制、Server RPC、快照回滚。

仓库说明
--------
本仓库是轻量源码/文档仓库（Source、Config、Docs、工程文件、截图），
不包含 Content、Binaries、Intermediate、Saved、DerivedDataCache、Build、
.vs、*.sln、备份、日志或压缩包；未启用 Git LFS。
clone 后不能直接运行；请从 Releases 下载完整 Shipping 成品。
（完整 Content 工程网盘链接：待维护者补充。详见 README.md / RELEASES_NOTES.md。）
