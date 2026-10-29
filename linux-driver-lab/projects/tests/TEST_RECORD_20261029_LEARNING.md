# 2026-10-29：projects 学习体验与注释改造

## 范围与环境

- 本地 Windows / PowerShell，仓库 `driver-lab`。
- 只修改 `linux-driver-lab/projects`；参考仓库和其他 track 未修改。
- 网关 C/H 只改中文注释，学习材料新增离线 HTML、源码快照与检查工具。
- 本记录与 2026-07-13 Phase 1-4 历史运行记录分开，不更新其结果或日期。
- 个人学习记录初始未确认，构建和浏览器操作不能将其标记为已掌握。

## 1. 环境探测

在仓库根目录执行：

```powershell
Get-Command clang,gcc,cc,make,ssh,py -ErrorAction SilentlyContinue | Select-Object Name,Source
py --version
wsl --list --quiet
ssh -o BatchMode=yes -o ConnectTimeout=5 wq7@192.168.65.135 "command -v cc; command -v make"
```

实际结果：Python 3.14.5 可用；PATH 未找到 C 编译器或 make，WSL 无可用分发版。SSH 连接 135:22 在 5 秒超时，退出码 1，未进入远端执行命令。未使用或保存密码。

因此本轮 **未执行** C 编译、`make test`、Phase 2-4 和 `make test-all`。不将环境不可达记为业务测试失败，也不伪造运行 PASS。

## 2. 离线材料与源码范围检查

从仓库根目录执行：

```powershell
py linux-driver-lab/projects/learning-tools/build.py
py linux-driver-lab/projects/learning-tools/build.py --check
py linux-driver-lab/projects/learning-tools/verify.py --comments-only
node --check linux-driver-lab/projects/learning-tools/reader.js
node --check linux-driver-lab/projects/learning-tools/browser-check.cjs
git diff --check
```

实际结果：以上命令均退出 0。构建得到 gateway 3 章/14 步/8 个源码快照，portfolio 2 章/6 步/6 个源码快照，`--check` 确认生成物与当前输入一致。

```text
LEARNING_BUILD_PASS project=project-dpdk-rdma-gateway chapters=3 steps=14 sources=8 check=True
LEARNING_BUILD_PASS project=project-network-acceleration-portfolio chapters=2 steps=6 sources=6 check=True
LEARNING_PCAP_PASS packets=64 udp=48 unsupported=16 last_udp_index=62
LEARNING_COMMENTS_ONLY_PASS files=6
LEARNING_VERIFY_PASS scope=materials_not_dataplane
```

相对链接检查通过；两份 JS 语法检查通过；`git diff --check` 退出 0，仅有现有 Git 配置导致的 LF/CRLF 转换提示，没有空白错误。新增文件由生成检查与浏览器检查覆盖。

`--comments-only` 比较 HEAD 与工作区 6 个 C/H 文件的非注释代码，结果一致；不是编译替代品。PCAP 核对使用临时目录，验证 64 包、48 UDP、16 unsupported、32 字节 payload 与最后 UDP index=62，不运行 PMD。

## 3. 浏览器验证

使用现有工具运行时中的 Playwright，不给 C 项目增加 npm 依赖：

```powershell
$env:NODE_PATH = 'C:\Users\WQ\.cache\codex-runtimes\codex-primary-runtime\dependencies\node\node_modules'
node linux-driver-lab/projects/learning-tools/browser-check.cjs
```

测试按 file URL 打开页面，不启动服务器。实际使用 Chrome 156.0.8078.49，命令退出 0。初轮截图发现切换步骤后仍停留在旧页面底部，已修改为回到正文起点；重新构建并复验，最终截图再人工核对。

```text
LEARNING_BROWSER_PASS project=project-dpdk-rdma-gateway width=1440 steps=14 sources=14
LEARNING_BROWSER_PASS project=project-dpdk-rdma-gateway width=390 steps=14 sources=14
LEARNING_BROWSER_PASS project=project-network-acceleration-portfolio width=1440 steps=6 sources=6
LEARNING_BROWSER_PASS project=project-network-acceleration-portfolio width=390 steps=6 sources=6
```

合计检查 40 个步骤视图、40 次源码跳转。报告见 [browser-check.json](results/learning/browser-check.json)，截图见 [gateway 桌面](results/learning/project-dpdk-rdma-gateway.1440.png)、[gateway 手机](results/learning/project-dpdk-rdma-gateway.390.png)、[portfolio 桌面](results/learning/project-network-acceleration-portfolio.1440.png)、[portfolio 手机](results/learning/project-network-acceleration-portfolio.390.png)。

验证内容：两项目全部章节/步骤、实际源码行号跳转、上一步/下一步、连续阅读、复述展开、Canvas 非空、1440×1100 与 390×844 无整页横向溢出、无外部网络请求、无 JS 异常、个人进度文件不变。

## 4. 发现的待补项

这些是读源码发现的边界，本轮没有修改逻辑，也未做全面安全审计：

| 项目 | 当前情况 | 后续最小验证 |
| --- | --- | --- |
| worker stop | 先观察 ring 空，再读 stop，存在两次观察间发布最后请求的窗口 | 固定交错；stop-acquire 后复查 ring，再验证 drain |
| wire payload_len | 32 位 wire 值先缩成 16 位再校验 | 增加大于 65535 且低 16 位合法的负例，先检查全宽值 |
| parser 覆盖 | 仅覆盖实验子集，不含完整 IP 长度/分片/校验和验证 | 补针对性畸形报文，再完善检查 |
| 远端记录 | 48 次覆盖同一地址，仅校验最后一条 | 设计远端槽位与发布/消费协议，再逐条断言 |

## 5. 运行环境恢复后的复验

先在目标 Linux 环境按 [网关 TEST_FLOW](../project-dpdk-rdma-gateway/tests/TEST_FLOW.md) 检查 DPDK/RDMA 依赖，再在项目目录执行：

```bash
make test
# 修改并发/verbs 行为后执行对应测试，阶段收口再运行全套
make test-all
```

保存实际退出码与日志摘要，核对四个阶段 marker；只有本次真实执行结果才能新增运行记录。HTML 的 BUILD/VERIFY/BROWSER marker 不计入数据面回归。
