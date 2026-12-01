# Gateway HTML 学习页

入口：[打开源码学习页](index.html)。本地浏览器直接打开，无需服务器或联网。

| 章节 | 内容 | 步骤数 |
| --- | --- | --- |
| 01 | 真实 PCAP → 初始化 → RX → 解析 → staging → mbuf 归还 | 5 |
| 02 | descriptor/wire → release/acquire → ring 与 slot → generation | 4 |
| 03 | RC 建链 → 批量 WRITE → 批尾 CQE → stop 后复查 → 远端核验 → 等待归还与复用 | 7 |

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

[基础知识](../fundamentals/README.md) 配合 HTML 解释源码中的设计选择。运行环境和命令见 [TEST_FLOW](../../tests/TEST_FLOW.md)，对照数据见 [批量 RXE 验收记录](../../tests/TEST_RECORD_20261128_BATCH_RXE.md)。

两个例子都面向 Ethernet/IPv4/UDP 子集。64 帧的原始例子产生 48 条 UDP 记录，全部写完后再由服务端逐槽读回。持续流例子在同一个连接发送 141 条记录，沿用 64 个远端槽。客户端取得批尾 CQE 后可以回收本地缓冲；服务端逐窗读完并返回匹配的 CREDIT 后，客户端才能覆盖上一窗。观察慢接收方、完整末窗以及第 130 条内容损坏时两端如何结束，可运行 [持续流验收](../../tests/stream_credit_test.sh)。会话在启动时约定包数，回执确认远端内存中的内容，持久化与断线重放仍待单独验证。
