# ROADMAP

## 总目标

构建一个可解释、可观测、可回归的 DPDK ingress + RDMA egress 网关，证明用户态 packet fast path 与 verbs one-sided data path 如何通过明确的内存和所有权契约组合，而不是把两个独立 demo 简单拼接。

## 分阶段计划

| Phase | 目标 | 验收状态 |
|---|---|---|
| 1 | request/wire/staging/ring/slot generation contract | PASS |
| 2 | pcap PMD ingress，解析 UDP 并写入 staging | PASS |
| 3 | RXE RDMA backend，独立完成 staging 到 remote MR 的 WRITE | PASS |
| 4 | DPDK producer + RDMA consumer、停机排空与远端逐条核验 | PASS · pcap + RXE |
| 5 | 有界 batch WR、selective signaling、CQ polling 与背压调优 | 批尾通知、64 槽窗口复用、慢接收时暂停与恢复均已通过 RXE 验收。吞吐与尾延迟矩阵待测 |
| 6 | eBPF/软件统计观测、错误注入与真实硬件复验 | FUTURE_EXTENSION |

## 当前环境收口结论

| 验收面 | 判定依据 |
|---|---|
| 协议长度 | 按线上 32 位原值校验，长度上限为 2048 字节 |
| 停机排空 | 固定「读空、发布最后一个请求、stop」的顺序，检查尾项完成且槽已归还 |
| 本地完成 | 每个 WRITE 写一条记录，每个成功批只产生一个批尾 CQE，worker 核对后逐条归还 staging 槽 |
| 远端验证 | 64 包样本中的 48 条 UDP 记录各占一个远端槽，server 全量比对后回执 |
| 远端槽位复用 | 188 帧产生 141 条 UDP 记录，分为 64、64、13 三窗。确认序号必须与窗口末尾一致，损坏第 130 条时只归还前 128 条 |
| 失败所有权 | 部分提交、错误 CQE 或错误批尾身份均停止会话，未确认的槽保持在途 |

联合回归沿用 `DPDK_RDMA_GATEWAY_CURRENT_ENV_COMPLETE`。单批 CQE 对照见[批量 RXE 验收记录](tests/TEST_RECORD_20261128_BATCH_RXE.md)，多窗背压与异常输入见[持续流 RXE 验收记录](tests/TEST_RECORD_20261201_STREAM_RXE.md)。

## 最终验收指标

- 功能：已发布请求数、完成的 WRITE 数和远端验证记录数相等。成功批数另与批尾 CQE 数核对。
- 正确性：无 slot 重用竞态、无 stale CQE 误释放、无 mbuf/MR 生命周期泄漏。
- 性能：吞吐、端到端 p50/p99、ring occupancy、CQ batch 和 drop/backpressure。
- 边界：Soft-RoCE 数据不包装成 RNIC 性能，pcap PMD 不包装成真实 NIC RSS。
