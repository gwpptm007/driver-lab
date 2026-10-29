# 综合项目：从原理到源码，再到证据

这里承接各 track 的基础知识，不把“项目已经 PASS”当成“读者已经学会”。先带着一个具体输入走完代码，再解释资源交接、失败分支和测试结论。

| 项目 | 基础层：为什么 | 学习层：代码怎样做 | 验证层：如何证明 |
| --- | --- | --- | --- |
| DPDK-RDMA gateway | [fundamentals](project-dpdk-rdma-gateway/docs/fundamentals/README.md) | [HTML 源码走读](project-dpdk-rdma-gateway/docs/learning/index.html) | [Phase 1-4 测试](project-dpdk-rdma-gateway/tests/TEST_FLOW.md) |
| 网络加速作品集 | [fundamentals](project-network-acceleration-portfolio/docs/fundamentals/README.md) | [HTML 证据走读](project-network-acceleration-portfolio/docs/learning/index.html) | [证据索引](project-network-acceleration-portfolio/tests/EVIDENCE_INDEX.md) |

建议先学 gateway，再用作品集练习比较、复述和划定结论边界。两者共用 [学习与注释规范](LEARNING_GUIDE.md)，个人停点分别保存在各自 `docs/learning/progress.json`，不混入项目完成矩阵。HTML 可直接本地打开，无需服务器。

## 这次改造参考什么

参考同账号 [dpdk-dataplane-platform](https://github.com/gwpptm007/dpdk-dataplane-platform) 的三个提交：

- `f94829f`：中文注释解释调用关系、分支原因和资源责任。
- `2eb7c0e`：围绕实际源码展开章节，避免只有概念清单。
- `380d7da`：学习材料和个人进度分开维护，记录当前停点与下一步原因。

本目录采用同类 HTML 学习体验：章节导航、逐步/连续阅读、输入输出、状态变化、Canvas 路径图和带行号源码。内容保存在各项目 `chapters.json`，由共享的 [构建工具](learning-tools/build.py) 生成离线页面；不复制参考仓库的业务代码或个人学习状态。

```bash
python3 linux-driver-lab/projects/learning-tools/build.py
python3 linux-driver-lab/projects/learning-tools/build.py --check
python3 linux-driver-lab/projects/learning-tools/verify.py
```

以上命令从仓库根目录执行，Windows 可用 `py` 替代 `python3`。维护正文、模板或源代码后重新构建，不手改生成的 HTML。详细维护方式见 [learning-tools](learning-tools/README.md)。

本次修改与检查结果见 [2026-10-29 测试记录](tests/TEST_RECORD_20261029_LEARNING.md)。
