# Gateway 批量 WRITE 软件验收 · 2026-11-28

`make clean` 后执行 `make test-all`，随后执行 `make -j3 test-all`，两次均以状态 0 结束，输出 `DPDK_RDMA_GATEWAY_CURRENT_ENV_COMPLETE`。两次运行均含正常收发、批大小对照和错误载荷拒绝。28 个构建及测试输入的 LF 规范化 SHA-256 清单摘要为 `794aa15e51ea1461cb623c3733f84be513d70f5c879cf1b850649b22db00435e`。额外用 GCC 的未定义行为检查和 Clang 14 运行契约及 worker 单测，均通过。

## 运行环境

在 135 虚拟机上用两个普通用户进程分别运行 client 和 server。内核为 `6.8.0-138-generic`，GCC 为 `11.4.0`，DPDK 为 `21.11.9`，libibverbs 的 pkg-config 版本为 `1.14.39.0`。入口使用 pcap PMD，DPDK 参数为 `--no-pci --no-huge`。出口使用临时 veth 上的 `gwac_rxe`，端口为 1，RoCE v2 GID 为 `fe80::34`，索引为 1。测试使用从本地工作树同步并校验过 SHA-256 的源码。

以下命令可在同类 Linux 实验机上复建本次拓扑。已配置 RXE 的机器可以直接使用自己的设备名和 GID。临时网口名称应空闲。

```bash
sudo modprobe rdma_rxe
sudo ip link add gwac0 type veth peer name gwac1
sudo ip link set gwac1 up
sudo ip link set gwac0 up
sudo ip -6 addr add fe80::34/64 dev gwac0 nodad
sudo rdma link add gwac_rxe type rxe netdev gwac0
rdma link show
ibv_devinfo -d gwac_rxe -v | grep 'GID\['
```

从 Gateway 目录运行。GID 索引取上一条命令显示的实际值。

```bash
export RDMA_DEVICE=gwac_rxe RDMA_GID_INDEX=1 GATEWAY_RDMA_GID_ADDR=fe80::34
make clean
make test-all
```

使用完本次新建的设备后，先删除 RXE，再删除 veth 对。

```bash
sudo rdma link delete gwac_rxe
sudo ip link delete gwac0
```

## 固定交错和协议边界

| 测试 | 对照结果 | 修复后 |
|---|---|---|
| wire 高位长度 | 同一份新测试配合旧 decoder 退出 1，高位非零的长度曾被当作短记录 | Phase 1 退出 0，出现 `GATEWAY_WIRE_PAYLOAD_LENGTH_PASS high_bits=rejected` |
| worker 尾项 | 在修复后的 worker 临时副本中恢复「看到 stop 直接退出」，固定时序得到 `published=1 writes=0`，退出 1 | 实际实现输出 `GATEWAY_WORKER_STOP_PASS tail_requests=1 ring=empty slots=free` |

## 批处理对照

对同一份 64 包 pcap，正常模式保留生产者和 worker 并发。另两组在启动 worker 前预填全部 48 个请求，消除线程调度对分批数量的影响。三组在 135 上均得到 server 的 48 条回执，本地 `errors=0`、`active_slots=0`。

| 输入方式 | 每批上限 | 本次实测批尾 CQE | 尾批请求数 | server 验证记录 |
|---|---:|---:|---:|---:|
| 并发收发 | 8 | 6 | 8 | 48 |
| 预填，同输入逐条发送 | 1 | 48 | 1 | 48 |
| 预填，带短尾批 | 7 | 7 | 6 | 48 |

并发组可能因调度形成不同的短批。对照的是完成通知数量，三组均写入 1536 字节 UDP payload，加上协议头共 3456 字节。server 根据包序号生成预期五元组哈希、报头和 payload，逐槽比对后返回 `E2E_REMOTE_VALIDATED requests=48`。

provider 模拟覆盖 8 项。部分提交、poll 失败、错误完成状态、批尾 ID 不符及操作类型不符时，检查在途槽得到保留，缓冲未被重用。正常批尾、最后两个可用槽及非末槽内容损坏另有独立断言。在额外的建链对照中，旧单槽客户端与新批模式 server 均以状态 1 退出。客户端的批大小 0 和 9 也均被拒绝。

真实 RXE 负例只改第 2 条 UDP 载荷的最后一个填充字节。客户端仍完成全部 48 次 WRITE，服务端指出出错的记录，拒发业务确认。两个进程都正常清理并以状态 1 退出。以下为联合回归和两端日志中的关键输出。

```text
GATEWAY_E2E_REMOTE_RECORD_REJECT slot=1 expected_id=2
GATEWAY_E2E_REMOTE_ACK_MISSING
GATEWAY_E2E_CORRUPT_RECORD_REJECT_PASS slot=1 expected_id=2
DPDK_RDMA_GATEWAY_PHASE5_BATCH_PASS
DPDK_RDMA_GATEWAY_CURRENT_ENV_COMPLETE
```

## 硬件及协议边界

本机 RXE 覆盖 RC 建链、WRITE 完成和另一个进程对远端 MR 的应用层核验。跨主机链路、物理 NIC/RNIC 的 DMA、RSS、NUMA、吞吐与尾延迟需要实卡复验。每个会话最多存 64 条记录，后续持续流处理还需要由接收方归还槽位。控制面回执的含义是本轮内存比对成功，掉电持久化、断线重放和去重仍在验收范围之外。

针对新增的批资源，临时故障桩分别令 QP 销毁和批 MR 注销返回 `EBUSY`，确认保留缓冲后重试成功。原有公共析构函数返回 `void`，基础 CQ、原 MR、PD 和 device context 的各项销毁结果未逐项上报。
