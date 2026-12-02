# 答案球 · Mystic Ball

心里想个问题，摇一摇，答案自然浮现。

Tikpal Voice 的扩展固件（应用编号 271），用 Tikpal 开发包做的。不联网、不用云、不录音：摇一摇，球里的液体翻滚、慢慢澄清，墨往中间聚拢、打着旋，答案一点点凝成字浮现出来。答案是随机的，图个好玩。

- 设计和规划：[design/plan.md](design/plan.md)
- 手感原型（466×466 圆屏 1:1，带声音和调参面板）、真机摸底代码、商店图标和截图不放在这个仓库里（交审时 AI 读全部源码，放进来太大），在仓库旁边的 `mystic-ball-design/`

```bash
./kit build              # 编译，再跑主机测试
./kit install --slot 2   # USB 写进测试用的 Tikpal Voice 的位置 2，写完直接打开
./kit logs               # 看日志；./kit snap 截图，./kit heap 看内存
./kit build --release    # 提交用的那份
```

- `devkit/` 是开发包（git 子模块），钉在一个版本上，别改它。`git clone` 这个仓库以后，`./kit` 会自己把它拉下来。
- 应用清单是 `app.json`；逻辑写在 `main/`，能不依赖 ESP-IDF 的部分写成纯 C，`test/run.sh` 在电脑上测。
- 做完、自测过，照 `devkit/AGENTS.md` 第 4 步 `./kit submit` 打提交包交审。

现在 `main/` 里还是模板的计数器，答案球的固件照 [design/plan.md](design/plan.md) 第 6 节一步步换进来。
