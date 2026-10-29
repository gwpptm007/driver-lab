# Gateway HTML 学习页

入口：[打开源码学习页](index.html)。本地浏览器直接打开，无需服务器或联网。

| 章节 | 内容 | 步骤数 |
| --- | --- | --- |
| 01 | 真实 PCAP → 初始化 → RX → 解析 → staging → mbuf 归还 | 5 |
| 02 | descriptor/wire → release/acquire → ring 与 slot → generation | 4 |
| 03 | 控制面 → worker → MR → CQE → stop 边界 → 远端验证 | 5 |

每步都有固定输入、源码行号、输入输出、状态变化、原理讲解、失败边界和下一停点。路径图随步骤高亮，支持逐步与连续阅读。测试命令与复述问题位于各章末尾。

## 文件与维护

- `chapters.json`：唯一的教学正文与源码锚点。
- `progress.json`：读者确认的学习停点，初始未确认；点击页面不修改它。
- `index.html`：生成的离线阅读器。
- `sources/`、`manifest.json`：生成的源码快照、行号及 SHA256。
- [共享工具](../../../learning-tools/README.md)：构建、检查与浏览器验证。

```bash
# 仓库根目录；Windows 用 py 替代 python3
python3 linux-driver-lab/projects/learning-tools/build.py
python3 linux-driver-lab/projects/learning-tools/build.py --check
python3 linux-driver-lab/projects/learning-tools/verify.py
```

修改章节、模板或源码后重新构建，不直接编辑生成页。源码缺失或锚点不唯一会使构建失败，避免页面悄悄展示过期位置。

## 边界

[基础知识](../fundamentals/README.md) 保留完整概念说明；HTML 负责当前源码走读。[TEST_FLOW](../../tests/TEST_FLOW.md) 保留真实运行流程。[本轮记录](../../../tests/TEST_RECORD_20261029_LEARNING.md) 只记录实际执行的检查，不冒充 Phase 1-4 新回归。

待补项已在第 02、03 章说明：wire 长度缩窄、stop 交错、parser 子集、远端仅验证最后记录。本轮不修改这些行为，也不宣称完成全面代码审计。
