# 作品集 HTML 学习页

入口：[打开证据学习页](index.html)。本地浏览器直接打开，无需服务器或联网。

两章共 6 步：先从业务问题定位 DPDK/RDMA 路径、对象与所有权，再从一条成果描述反查源码、断言、日期和环境，最后设计补证实验。页面包含真实源码/文档节选、行号跳转、路径图、状态说明、连续阅读和复述题。

正文只在 `chapters.json` 维护；`progress.json` 单独记录读者确认，不从项目历史 PASS 推断已掌握。`index.html`、`sources/` 和 `manifest.json` 由 [共享工具](../../../learning-tools/README.md) 生成，不手工修改。

```bash
# 仓库根目录；Windows 用 py 替代 python3
python3 linux-driver-lab/projects/learning-tools/build.py
python3 linux-driver-lab/projects/learning-tools/build.py --check
python3 linux-driver-lab/projects/learning-tools/verify.py
```

相关材料：[知识基础](../fundamentals/README.md)、[历史证据索引](../../tests/EVIDENCE_INDEX.md)、[复验清单](../../tests/REVALIDATION_CHECKLIST.md)、[本轮检查记录](../../../tests/TEST_RECORD_20261029_LEARNING.md)。
