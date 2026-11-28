# driver-lab 全项目学习导读

第一次进仓库，从一个能亲自验证的问题开始：用户程序写入一个值，下一次调用还能读到它吗？把这条路径追清楚，再把一个值换成一块 DMA 内存、一个网络包、一条远端记录。每走一步，都问**谁拿到了数据、谁能改它、什么事件发生后才能把内存交给下一个人**。

如果想先弄清贯穿这些实验的原理，可以从两篇图解选一条路。追一次阻塞读如何被唤醒、网络包如何从设备送到进程，读[内核里的执行、内存与收包](learning-map/principles/kernel.html)。追同一个缓冲何时属于网卡、应用和内存池，读[DPDK 的内存、队列与并发](learning-map/principles/dpdk.html)。两篇都可以直接离线打开。

## 全项目地图

按目录学习时，在本地打开[全仓分册与子项目索引](learning-map/atlas.html)。每个 day、stage、已建的专题实验和综合项目都有对应讲解，可以从原理走到源码和一份能复核的结果。若想先跟一条具体路径，从[《从一次系统调用，读到一次远端写入》](learning-map/index.html)进入，沿 DMA 的往返、NAPI 的分批取包和 RDMA 的远端确认往下读。

```mermaid
flowchart TD
    E["kernel-src · QEMU / BusyBox 实验环境"] --> F["foundation · 从系统调用到设备"]
    F --> M["PCIe / DMA · 设备怎样访问内存"]
    F --> T["基线、ftrace、perf · 怎样验证解释"]
    M --> N["netdev · skb、NAPI、队列与回收"]
    N --> V["真实驱动与虚拟网络 · virtio、vhost、TAP"]
    N --> X["AF_XDP · 内核把选中的包交给用户态"]
    N --> D["DPDK · 用户态轮询队列，再学多队列与 NUMA"]
    M --> R["RDMA · 注册内存、提交请求、读取完成通知"]
    D --> G["Gateway · 本地收一个包，远端收到一条记录"]
    R --> G
    N --> O["eBPF · 在内核路径上找观测点"]
    T --> O
    V --> P["网络数据面作品集 · 用源码和实验记录解释各条路径"]
    X --> P
    D --> P
    O --> P
    P --> H["网络加速作品集 · 延伸到 SmartNIC / DPU 实卡复验"]
    G --> H
    M -.-> B["可选支线 · 块 I/O 与请求完成，当前为规划"]
```

### 顺着问题学

| 顺序 | 关键技术点与联系 | 打开实验前先问自己 |
|---|---|---|
| 1. 从应用进入内核 | `/dev/demo` 提供文件入口，VFS 按 `file_operations` 找到驱动回调。一次调用里的局部变量和驱动持续保存的状态有不同寿命。[Day01 字符设备](../foundation/day01/README.md) | 驱动报告“写入 6 字节”，能据此判断下一次可以读回这 6 字节吗？ |
| 2. 从回调找到设备 | platform 总线匹配设备与驱动，匹配后执行 `probe`。到了 PCIe，驱动经 BAR 映射的寄存器告诉设备要做什么；DMA 缓冲承载实际搬运的数据。[Day08 platform](../foundation/day08/demo_pdrv.c) · [Day29 QEMU EDU](../foundation/day29/README.md) | 分配同一块缓冲为什么返回 CPU 指针和 DMA 地址？哪一个写进设备寄存器？ |
| 3. 从一块缓冲到一排待收的包 | `skb` 在内核里描述一个包。Stage03 用软件队列演示批量收包，Stage04 再学习描述符、所有权和补充接收缓冲。描述符记录包在哪里，包的数据放在缓冲区里。[Stage03 收包](../netdev/stage03_napi_poll/README.md) · [Stage04 ring](../netdev/stage04_ring_dma/README.md) | 同样收到一批包，为什么 poll 次数和包数可以不同？ |
| 4. 从教学网卡到虚拟机和真实驱动 | 在 `virtio_net` 里重新找接收队列、通知和 NAPI。再沿 virtqueue 追到后端，看 guest 与 host 如何交接缓冲和通知。[真实驱动走读](../track-real-driver/README.md) · [虚拟网络实验](../track-virtual-net/README.md) | vhost-user 的 UNIX socket 已出现，但两端包数仍为 0，这两件事能否同时成立？ |
| 5. 比较用户态收包的两条路线 | AF_XDP 由 XDP 将选中的包重定向给 socket，应用从 RX ring 取描述符，用完把 UMEM 缓冲归还。DPDK 的应用经 PMD 批量取回 mbuf，自行处理和回收。掌握单队列后，再看 RSS 如何分配流量、NUMA 如何影响队列和内存放置。[AF_XDP rings](../track-af-xdp/lab-af-xdp-socket-rings/README.md) · [DPDK 主循环](../track-dpdk/project-user-space-fastpath/app/main.c) · [DPDK 进阶](../track-dpdk-advanced/README.md) | DPDK 向 TX 队列提交 8 个 mbuf，只接收了 5 个，余下 3 个由谁重试或释放？ |
| 6. 从本机交接到远端内存 | RDMA 注册内存区域（MR），通过队列对（QP）提交操作，再从完成队列（CQ）取结果。Gateway 把 DPDK 收到的 UDP 内容复制到独立缓冲，worker 负责 RDMA WRITE，接收方还要读取并核验记录。[RDMA 基础](../track-rdma-core/README.md) · [Gateway 实验与证据](../projects/project-dpdk-rdma-gateway/tests/TEST_RECORD_20261128_BATCH_RXE.md) | 为什么同样写 48 条能只收到 7 个批尾完成通知？如果第 2 条内容错误，本地写入和远端核验会分别怎样？ |

W3 的基线、回归与追踪，以及后面的 eBPF 专题，可以随实验一起学。例如看到 NAPI 批量收包时，就去找 poll 的计数或追踪点。网络数据面作品集把各条网络路径的证据放在一起，网络加速作品集再汇总 DPDK、RDMA 与硬件复验条件。块 I/O 保留为规划支线；SmartNIC/DPU 的硬件命中和卸载效果需要设备上的记录。[W3 阶段复盘](../foundation/day21/FINAL_SUBMISSION.md) · [eBPF 观测](../track-ebpf-observability/README.md) · [网络数据面作品集](../project-linux-network-data-plane/README.md) · [SmartNIC/DPU 复验地图](../projects/project-network-acceleration-portfolio/docs/06_SMARTNIC_DPU_MAP.md) · [块 I/O 定位](../track-block-io/README.md)

## 第一课 · 同样是 SET、GET，为什么答案不同？

先假设设备已启用，只在用户测试程序里把待写入的值改为 37，然后运行一次 SET 和一次 GET。先在纸上分别写下 Day02 和 Day03 应该读到什么，再打开驱动找保存值的位置。

- **Day02 预测读回 37。** SET 把值保存在驱动的静态变量 `kernel_value`。这次系统调用返回后，下一次 GET 仍能从那里取值。[Day02 驱动](../foundation/day02/demo.c)
- **Day03 预测读回 88。** 每次进入 `demo_ioctl()` 都会新建局部变量 `val = 88`。SET 把 37 复制到了本次调用的变量，下一次 GET 创建了一个新的 88。原测试刚好也写 88，单看那一次输出发现不了这个区别。[Day03 用户程序](../foundation/day03/test_ioctl.c) · [Day03 驱动](../foundation/day03/demo.c)

这里学到的判断方法会反复用到：调用成功说明回调执行到了哪一步？要证明数据能跨调用保留，还需观察什么？把这一问带到 DMA 和 RDMA，就会自然区分“地址已交给设备”“设备已完成搬运”和“使用者已读到正确内容”。

## 再走一遍收包，看图怎样落到代码

下面画的是 Stage03 **教学网卡的软件环回**。发送端提交一帧，驱动据此构造接收用的 skb。两个模式都能让接收程序收到帧，交给内核接收路径的过程不同。

```mermaid
flowchart TD
    A["发送一帧"] --> B["stage03_start_xmit 构造接收 skb"]
    B -->|direct| C["netif_rx 直接提交给内核接收路径"]
    B -->|napi| D["skb 放入 pending_rxq"]
    D --> E["模拟中断，调度 NAPI"]
    E --> F["stage03_napi_poll 按 budget 取包"]
    F --> G["netif_receive_skb 把取出的包交给协议栈"]
    C --> H["用户接收程序"]
    G --> H
```

对同一批输入，先预测再查 debugfs 的计数。分别在新启动的模式下测量，或比较发送前后的增量：

| 观察点 | direct 模式 | napi 模式 |
|---|---|---|
| 教学驱动自己的待收队列 | `pending_enqueued` 增量为 0 | 成功收包时入队、出队计数都增长 |
| 教学驱动自己的 poll | `napi_poll_count` 增量为 0 | 成功收包时增长，一轮最多取 budget 个 |
| 接收端 | 能读到测试帧 | 也能读到测试帧 |

沿 `stage03_start_xmit → stage03_enqueue_pending_rx → stage03_napi_poll` 读三处代码。把 budget 想成“本轮最多处理几件”：处理满额且队列还有包时，这个实验才增加预算耗尽计数。因此仅凭接收端看到包，无法推断它走了哪个分支；看到队列和 poll 的增量就能区分。这里的 IRQ 由软件模拟。[教学驱动源码](../netdev/stage03_napi_poll/driver/netdev_stage03.c) · [两种模式的验收项](../netdev/stage03_napi_poll/docs/03_ACCEPTANCE.md)

### 把同一个问题带去读其他目录

- **读真实驱动时，先找刚刚认识的角色。** 教学驱动里负责取包的是 `stage03_napi_poll()`，在 `virtio_net` 里对应 `virtnet_poll()`。沿接收队列往回追，你会看到 guest 与后端通过 virtqueue 交接缓冲。这样读数千行源码，就有了具体的起点。[教学阶段与真实驱动的映射](../track-real-driver/lab-virtio-net-source-dive/docs/04_STAGE_MAPPING.md)
- **读 DPDK 时，盯住所有权转移的数量。** 应用给 `rte_eth_tx_burst()` 传 8 个 mbuf，若它只接收 5 个，PMD 接管前 5 个；剩余 3 个仍归应用。这个仓库的 fastpath 选择释放未发出的 mbuf，并统计短发。对照内核路径，此时作出回收决定的是用户态程序。[fastpath 的发送与回收](../track-dpdk/project-user-space-fastpath/app/main.c)
- **读 RDMA 时，把本地完成与远端确认分别画出来。** Gateway 将 48 条记录按每批最多 7 条预先排好，只给每批尾项请求完成通知，得到 7 个 CQE。测试只改第 2 条的一个字节，本地仍完成了 48 次写入，远端逐条比对时却拒绝确认。两边对“完成”的定义可以用这一个反例讲清楚。[正常与损坏输入的验收记录](../projects/project-dpdk-rdma-gateway/tests/TEST_RECORD_20261128_BATCH_RXE.md)

vhost-user 实验也可以这样读。`00_check_env.sh` 收集 hugepage、模块和 socket 等环境信息。启动 backend 后观察 socket，再接上 virtio-user frontend，观察连接和收发计数。这三次观察分别回答“能否开始实验”“是否有后端等待连接”“流量是否真的经过两端”。[环境检查脚本](../track-dpdk/lab-vhost-user-basic/scripts/00_check_env.sh) · [backend 实验](../track-dpdk/lab-vhost-user-basic/README.md) · [前后端互联实验](../track-dpdk/lab-virtio-user-vhost/README.md)

**每学完一站，合上文档试一次。** 画出数据经过的对象，指明哪一刻换了所有者，再选一个条件变化，预测哪项计数会变、哪项可以保持原值。最后，用一处源码和一份运行记录核对预测。已有的 PASS 记录适合用来比较；个人是否掌握，要看能否解释这个变化。

## 环境依赖

从仓库根目录进入 [kernel-src](../../kernel-src/README.md) 可查基础环境的准备方法。foundation 实验使用的主要产物如下。

- x86：`linux-5.15.10/build/x86` + `output/x86/bzImage` + `busybox-1.36.1/output/x86/_install`
- arm64：`linux-5.15.10/build/arm64` + `output/arm64/Image` + `busybox-1.36.1/output/arm64/_install`

---

## 快速导航

### 基础学习（foundation/）

| 周 | 目录 | 入口 |
|----|------|------|
| W1 | `foundation/day01/` ~ `day07/` | `foundation/day07/README.md` |
| W2 | `foundation/day08/` ~ `day14/` | `foundation/day14/README.md` |
| W3 | `foundation/day15/` ~ `day21/` | `foundation/day21/FINAL_SUBMISSION.md` |
| W4 | `foundation/day22/` ~ `day28/` | `foundation/day28/README.md` |
| W5 | `foundation/day29/` ~ `day35/` | `foundation/day35/README.md` |

运行任意 day：
```bash
cd foundation/dayXX
chmod +x build.sh
./build.sh
```

### 第二阶段主线（netdev/）

- `netdev/README.md` — 第二阶段总入口
- `netdev/docs/00_START_HERE.md` — netdev 方向入口

### 第三阶段专题研究

- `track-dpdk-advanced/README.md` — DPDK 进阶已收敛
- `track-rdma-core/README.md` — RDMA core Phase 1~8 已完成
- `projects/project-network-acceleration-portfolio/README.md` — 当前作品集入口与真实硬件复验路线
- [DPDK + RDMA Gateway](../projects/project-dpdk-rdma-gateway/README.md) — pcap 到 RXE 的端到端路径及 Phase 5 批量写入的软件验收

---

## 建议阅读顺序

### 情况 A：你想从头学基础

按 `foundation/day01 -> day35` 顺序推进。

### 情况 B：你想快速看完成度

1. `docs/01_PROGRAMS.md`
2. `docs/02_EXPERT_REVIEW.md`
3. `docs/03_PROGRESS.md`
4. `track-rdma-core/README.md`
5. `track-rdma-core/project-rdma-core-summary/EVIDENCE_INDEX.md`
6. `track-rdma-core/project-rdma-performance-tuning/tests/TEST_RECORD_20260713_NUMACTL_NODE0.md`
7. `projects/project-network-acceleration-portfolio/README.md`
8. `projects/project-network-acceleration-portfolio/tests/EVIDENCE_INDEX.md`
9. `track-dpdk-advanced/project-dpdk-advanced-summary/reports/DPDK_ADVANCED_FINAL_REPORT.md`
10. `projects/project-dpdk-rdma-gateway/tests/TEST_RECORD_20260713_PHASE1_CONTRACT.md`
11. `projects/project-dpdk-rdma-gateway/tests/TEST_RECORD_20260713_PHASE2_INGRESS.md`
12. `projects/project-dpdk-rdma-gateway/tests/TEST_RECORD_20260713_PHASE3_RDMA.md`
13. `projects/project-dpdk-rdma-gateway/tests/TEST_RECORD_20260713_PHASE4_E2E.md`
14. [Gateway 批量 WRITE 与远端逐条核验](../projects/project-dpdk-rdma-gateway/tests/TEST_RECORD_20261128_BATCH_RXE.md)

### 情况 C：你想开始做代码评审

1. `projects/project-network-acceleration-portfolio/docs/01_PORTFOLIO_MAP.md`
2. `projects/project-network-acceleration-portfolio/tests/EVIDENCE_INDEX.md`
3. `track-rdma-core/project-rdma-core-summary/EVIDENCE_INDEX.md`
4. `track-dpdk-advanced/project-dpdk-advanced-summary/reports/EVIDENCE_INDEX.md`

---

## 项目一句话定位

> 这不是"学几个驱动 API"的目录，而是一套从最小驱动骨架、平台/PCIe/DMA、netdev 主线，一直推进到 DPDK、AF_XDP、eBPF、RDMA 和后续 SmartNIC/DPU 的实验型驱动学习项目。
