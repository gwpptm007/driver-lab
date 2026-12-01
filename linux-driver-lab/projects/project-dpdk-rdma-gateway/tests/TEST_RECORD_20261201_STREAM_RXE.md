# Gateway 远端槽位复用与慢接收验收 · 2026-12-01

在 135 虚拟机上用同一连接、同一张 64 槽远端表交付 3072 条记录。接收方逐窗核验，发送方 47 次收到归还后继续写入，最后两端对账成功。

## 环境与复验

Linux `6.8.0-149-generic`，GCC `11.4.0`，DPDK `21.11.9`，libibverbs pkg-config `1.14.39.0`。两端以普通用户运行，入口使用 pcap PMD，EAL 参数为 `--no-pci --no-huge`。临时 veth 上的 `gwac_rxe/1` 为 ACTIVE，RoCE v2 的 `fe80::34` 位于 GID 索引 1。同步的 32 个构建及测试输入统一使用 LF，在远端逐个核对 SHA-256。清单摘要为 `ed558121f0e9a3de00ebf49bcb0fdd3c972f6c795274c23aee2017bac93c6688`。

```bash
export RDMA_DEVICE=gwac_rxe RDMA_GID_INDEX=1 GATEWAY_RDMA_GID_ADDR=fe80::34
make clean
make -j3 test-all
```

联合回归退出 0。固定 64 帧旧协议、Phase 1–5、模拟 provider、停机尾项、socketpair 信用回执和新的 RXE 测试均通过。单独执行 `make test-stream` 可重复下表前三组。

| 输入与条件 | 服务端核验结果 | 发送端记录 |
| --- | --- | --- |
| 188 帧，接收方每窗延迟 50 ms | 141 条 UDP，分 64、64、13 条归还 | 两次等待后恢复，峰值 64 个未归还，结束为 0 |
| 256 帧，接收方无额外延迟 | 192 条 UDP，三个完整窗口，第三窗直接结束 | 两次恢复，最后无未归还槽 |
| 188 帧，改变第 130 条记录的末字节 | 前 128 条得到确认，复用物理槽 1 时核验失败 | 本地 141 条 WRITE 完成，尾窗 13 条未获归还，未收到最终回执，两端清理后退出 1 |
| 4096 帧，批上限为 8 | 3072 条 UDP，48 个满窗，逐条比对通过 | 47 次等待和恢复，结束时远端未归还与本地活动槽均为 0 |

慢接收组的两次非最终窗口等待合计 101318141 ns，包含控制消息往返、接收方延迟与调度时间。最后一个窗口也等待确认，它没有后续 WRITE，因此不计入等待恢复次数。该计时只描述这次受控场景。

```text
GATEWAY_STREAM_WINDOW_VALIDATED first=1 end=64 records=64
GATEWAY_STREAM_WINDOW_VALIDATED first=65 end=128 records=64
GATEWAY_STREAM_WINDOW_VALIDATED first=129 end=141 records=13
GATEWAY_E2E_INGRESS_RESULT rx=188 udp=141 unsupported=47 staged=141 ring_full=0 slot_exhausted=0
GATEWAY_E2E_RDMA_RESULT dequeued=141 completed=141 payload_bytes=4512 write_bytes=10152 errors=0 active_slots=0
GATEWAY_E2E_STREAM_RESULT records=141 windows=3 credit_waits=2 resumed=2 max_outstanding=64 outstanding=0 credit_wait_ns=101318141
GATEWAY_E2E_REMOTE_ACK requests=141
DPDK_RDMA_GATEWAY_CURRENT_ENV_COMPLETE
```

另外验了 4 帧与 84 帧，两种输入分别产生 3 条与 63 条记录，均只需一次尾窗确认。在 4096 帧输入中破坏第 2 条时，服务端未归还首窗，客户端退出失败并清理。约定 4096 帧而文件只有 84 帧时，两端均报告失败、正常清理。socketpair 单测验证过期、超前、重复窗口以及半条回执被拒绝。

可用以下命令单独复验 4096 帧。

```bash
source tests/phase4_e2e_test.sh
gateway_check_rdma_env
make integrated
python3 tools/gen_gateway_pcap.py tests/runtime/long.pcap 4096
run_e2e_case long tests/runtime/long.pcap 4096 --batch-size 8
test "$client_rc" -eq 0 && test "$server_rc" -eq 0
grep 'GATEWAY_E2E_STREAM_RESULT records=3072 windows=48' "$CLIENT_LOG"
grep 'GATEWAY_E2E_REMOTE_ACK requests=3072' "$CLIENT_LOG"
```

变长模式预先约定输入帧数，按整窗归还信用。背压会暂停 pcap 取包；物理网口在此期间的队列积压和丢包需要实卡验证。真实 RNIC 吞吐、端到端 p50/p99、断线续传和掉电持久化均在本轮验收范围之外。
