# Gateway HTML 学习页

入口：[打开源码学习页](index.html)。本地浏览器直接打开，无需服务器或联网。

| 章节 | 内容 | 步骤数 |
| --- | --- | --- |
| 01 | 真实 PCAP → 初始化 → RX → 解析 → staging → mbuf 归还 | 5 |
| 02 | descriptor/wire → release/acquire → ring 与 slot → generation | 4 |
| 03 | RC 建链 → 批量 WRITE → 批尾 CQE → stop 后复查 → 远端逐槽验证 | 5 |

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

当前示例面向 Ethernet/IPv4/UDP 子集。每个连接只向前分配 64 个远端槽，成功的批尾 CQE 允许回收本地缓冲，远端服务在结束消息到达后逐槽读回。持续消费、槽位循环复用和持久化确认需要单独设计。
