# 离线学习页维护

范围仅为 `linux-driver-lab/projects` 下两个项目，不修改各 track 的学习入口。借鉴参考项目的阅读流程，保留当前仓库自己的教学内容。

## 数据与生成物

```text
project-*/docs/learning/chapters.json  教学内容、源码锚点、实验与复述题
project-*/docs/learning/progress.json  读者确认的进度，只人工更新
learning-tools/reader.html/css/js     两个项目共用的阅读器
                 ↓ build.py
project-*/docs/learning/index.html    离线入口，内嵌章节数据
project-*/docs/learning/sources/      当前源码快照，带可跳转行号
project-*/docs/learning/manifest.json 源码摘要与进度文件摘要
```

页面不依赖 CDN、网络请求、服务器或 localStorage。内容由 `textContent` 创建，源码先转义再放入快照，构建时还会转义内嵌 JSON 中的 `<`。路径图用 Canvas 绘制，同时保留文字路径供辅助阅读。

## 构建与检查

仓库根目录执行，Windows 将 `python3` 换成 `py`：

```bash
python3 linux-driver-lab/projects/learning-tools/build.py
python3 linux-driver-lab/projects/learning-tools/build.py --check
python3 linux-driver-lab/projects/learning-tools/verify.py
# 仅在本轮这类注释改造中使用，比较当前 C/H 与 HEAD
python3 linux-driver-lab/projects/learning-tools/verify.py --comments-only
```

Python 3.9+，只用标准库。锚点采用源文件内唯一文本，不手写行号；锚点缺失或重复直接报错。`--check` 校验生成文件内容，不重新写入。源码修改后必须重建，否则源码快照会被检查标为过期。

`--comments-only` 是本轮范围保护，不用于限制以后正常功能开发。它去掉 C 注释后逐行比较代码，不替代编译器或完整语义分析。PCAP 检查只核对固定输入，不运行 DPDK。

## 浏览器验证

需要 Node.js、Playwright 与 Chrome；已有 Playwright 可通过 `NODE_PATH` 指向其 `node_modules`。没有时在独立工具环境安装，不必给 C 项目增加 npm 工程。

```bash
node linux-driver-lab/projects/learning-tools/browser-check.cjs
```

默认用本机 Chrome；可用 `LEARNING_BROWSER_CHANNEL=msedge` 切到 Edge。测试通过 file URL 打开两项目页面，检查 1440×1100 和 390×844、全部章节与步骤、上一/下一步、连续阅读、复述展开、源码跳转、无外部网络请求、Canvas 非空、进度文件不变。截图与报告写入 `projects/tests/results/learning/`。

## 怎样更新个人学习进度

读者明确确认后，再填写 `progress.json` 的 `confirmed_at`、`current`、`confirmed_chapters` 与 `note`。`current` 格式为 `{"chapter":"01","step":2}`；`step` 从 1 开始。

`suggested` 只是建议起点，不代表确认读到此处。构建、访问页面或测试通过都不修改这个文件。本次所有确认状态留空，不继承参考仓库的个人学习记录。
