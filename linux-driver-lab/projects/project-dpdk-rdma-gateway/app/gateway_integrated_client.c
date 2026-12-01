#include "gateway_ingress.h"
#include "gateway_rdma_backend.h"
#include "gateway_rdma_worker.h"
#include "gateway_stream.h"

#include <errno.h>
#include <inttypes.h>
#include <limits.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <rte_eal.h>
#include <rte_ethdev.h>
#include <rte_mbuf.h>

#define GATEWAY_E2E_BURST 32U
#define GATEWAY_E2E_NB_MBUF 8192U
#define GATEWAY_E2E_MBUF_CACHE 250U
#define GATEWAY_E2E_IDLE_POLLS 100000U

/* 每个排队请求都持有一个 staging 槽，因此有空槽时也必有对应的队列空间 */
_Static_assert(GATEWAY_RING_CAPACITY >= GATEWAY_SLOT_COUNT, "ingress ring must cover the staging pool");

struct gateway_e2e_config {
    struct rdma_cs_options rdma;
    uint32_t expected_packets;
    size_t batch_size;
    int prefill;
};

static int setup_rx_port(uint16_t port_id, struct rte_mempool *pool)
{
    struct rte_eth_conf config;
    uint16_t rx_desc = 1024;
    int ret;

    memset(&config, 0, sizeof(config));
    config.rxmode.mq_mode = RTE_ETH_MQ_RX_NONE;
    ret = rte_eth_dev_configure(port_id, 1, 0, &config);
    if (ret < 0)
        return ret;
    ret = rte_eth_dev_adjust_nb_rx_tx_desc(port_id, &rx_desc, NULL);
    if (ret < 0)
        return ret;
    ret = rte_eth_rx_queue_setup(port_id, 0, rx_desc,
                                 rte_eth_dev_socket_id(port_id), NULL, pool);
    if (ret < 0)
        return ret;
    return rte_eth_dev_start(port_id);
}

static int read_number(const char *text, unsigned long min, unsigned long max, unsigned long *result)
{
    char *end;
    unsigned long value;

    if (*text < '0' || *text > '9')
        return -1;
    errno = 0;
    value = strtoul(text, &end, 10);
    if (errno || *end || value < min || value > max)
        return -1;
    *result = value;
    return 0;
}

static int parse_app_args(int argc, char **argv, struct gateway_e2e_config *config)
{
    int index;

    rdma_cs_options_init(&config->rdma);
    config->expected_packets = 64;
    config->batch_size = GATEWAY_RDMA_BATCH_MAX;
    config->prefill = 0;
    for (index = 1; index < argc; index++) {
        const char *option = argv[index];
        unsigned long value;

        if (strcmp(option, "--prefill") == 0) {
            config->prefill = 1;
            continue;
        }
        if (++index >= argc)
            return -1;
        if (strcmp(option, "--expected-packets") == 0) {
            /* 夹具每四帧含三条 UDP，服务端按相同序号独立重建预期内容 */
            if (read_number(argv[index], 4, UINT32_MAX, &value) != 0 || value % 4 != 0)
                return -1;
            config->expected_packets = (uint32_t)value;
        } else if (strcmp(option, "--batch-size") == 0) {
            if (read_number(argv[index], 1, GATEWAY_RDMA_BATCH_MAX, &value) != 0)
                return -1;
            config->batch_size = value;
        } else if (strcmp(option, "--server") == 0)
            config->rdma.server_addr = argv[index];
        else if (strcmp(option, "--port") == 0)
            config->rdma.tcp_port = argv[index];
        else if (strcmp(option, "--device") == 0)
            config->rdma.device_name = argv[index];
        else if (strcmp(option, "--ib-port") == 0) {
            if (read_number(argv[index], 1, UINT8_MAX, &value) != 0)
                return -1;
            config->rdma.ib_port = (int)value;
        } else if (strcmp(option, "--gid-index") == 0) {
            if (read_number(argv[index], 0, INT_MAX, &value) != 0)
                return -1;
            config->rdma.gid_index = (int)value;
        } else
            return -1;
    }
    /* 预填实验要先装下全部请求，超过本地窗口时必须让 worker 并行排空 */
    return config->prefill && config->expected_packets / 4 * 3 > GATEWAY_SLOT_COUNT ? -1 : 0;
}

static int receive_fixture(struct gateway_ingress_context *ingress, uint16_t port_id, uint32_t expected_packets,
                           const struct gateway_rdma_worker *worker)
{
    struct rte_mbuf *packets[GATEWAY_E2E_BURST];
    uint32_t idle_polls = 0;

    while (ingress->stats.rx_packets < expected_packets && idle_polls < GATEWAY_E2E_IDLE_POLLS) {
        uint16_t limit = GATEWAY_E2E_BURST;
        uint16_t count;
        int ret = 0;

        /* 每个输入都按可能占一槽预留空间，空槽耗尽时先不从 PMD 取走下一帧 */
        if (worker != NULL) {
            uint32_t free_slots = gateway_slot_count_phase(&ingress->slot_pool, GATEWAY_SLOT_FREE);

            if (atomic_load_explicit(&worker->stop, memory_order_acquire))
                return -EIO;
            if (free_slots == 0) {
                sched_yield();
                continue;
            }
            if (free_slots < limit)
                limit = (uint16_t)free_slots;
        }
        count = rte_eth_rx_burst(port_id, 0, packets, limit);
        if (count == 0) {
            idle_polls++;
            continue;
        }
        idle_polls = 0;
        for (uint16_t index = 0; index < count; index++) {
            /* 中途出错就停止入队，本次 burst 已领到的 mbuf 仍须全部归还 */
            if (ret == 0)
                ret = gateway_ingress_process(ingress, packets[index], port_id, 0);
            rte_pktmbuf_free(packets[index]);
        }
        if (ret != 0)
            return ret;
    }
    return ingress->stats.rx_packets == expected_packets ? 0 : -ENODATA;
}

int main(int argc, char **argv)
{
    struct gateway_ingress_context *ingress = NULL;
    struct gateway_rdma_backend backend;
    struct gateway_rdma_worker worker;
    struct gateway_e2e_config config;
    struct rte_mempool *pool = NULL;
    pthread_t worker_thread;
    char line[RDMA_CS_LINE_SIZE];
    char expected_ack[RDMA_CS_LINE_SIZE];
    uint64_t records;
    int streaming;
    uint32_t active_slots;
    uint16_t port_id = 0;
    int control_fd = -1;
    int worker_started = 0;
    int port_started = 0;
    int cleanup_failed = 0;
    int eal_args;
    int rc = EXIT_FAILURE;

    memset(&backend, 0, sizeof(backend));
    /* 对端拒绝某一窗后可能立即断开，写失败要回到正常的资源清理路径 */
    if (signal(SIGPIPE, SIG_IGN) == SIG_ERR)
        return EXIT_FAILURE;
    eal_args = rte_eal_init(argc, argv);
    if (eal_args < 0)
        return EXIT_FAILURE;
    argc -= eal_args;
    argv += eal_args;
    if (parse_app_args(argc, argv, &config) != 0) {
        fprintf(stderr, "expected a positive multiple of 4 packets, --batch-size 1..%u; prefill must fit local slots\n",
                GATEWAY_RDMA_BATCH_MAX);
        goto out;
    }
    records = (uint64_t)(config.expected_packets / 4) * 3;
    streaming = config.expected_packets != 64;
    if (rte_eth_dev_count_avail() < 1)
        goto out;

    /* staging 槽按缓存行对齐，包含它的整个上下文也要按相同边界申请 */
    ingress = aligned_alloc(_Alignof(struct gateway_ingress_context), sizeof(*ingress));
    pool = rte_pktmbuf_pool_create("gateway_e2e_pool", GATEWAY_E2E_NB_MBUF,
                                   GATEWAY_E2E_MBUF_CACHE, 0,
                                   RTE_MBUF_DEFAULT_BUF_SIZE, rte_socket_id());
    if (ingress == NULL || pool == NULL ||
        setup_rx_port(port_id, pool) < 0)
        goto out;
    port_started = 1;
    gateway_ingress_init(ingress);

    if (gateway_rdma_backend_create(&backend, &config.rdma,
                                    RDMA_CS_ROLE_CLIENT, 0x45678U) != 0 ||
        gateway_rdma_backend_enable_batch(&backend) != 0)
        goto out;
    control_fd = rdma_cs_tcp_connect(config.rdma.server_addr,
                                     config.rdma.tcp_port);
    if (control_fd < 0 ||
        (streaming && gateway_stream_configure_socket(control_fd) != 0) ||
        gateway_rdma_backend_connect(&backend, control_fd) != 0)
        goto out;
    puts("GATEWAY_E2E_QP_RTS_PASS");

    /* 建连后由 worker 独占 QP/CQ，主线程只负责入队 */
    gateway_rdma_worker_init(&worker, ingress, &backend);
    if (streaming) {
        if (gateway_stream_exchange(control_fd, "STREAM_OPEN", "STREAM_READY", "packets", config.expected_packets) != 0)
            goto out;
        worker.stream_records = records;
        worker.control_fd = control_fd;
    }
    if (gateway_rdma_worker_set_batch_limit(&worker, config.batch_size) != 0)
        goto out;
    /* 对照实验先把同一份流量放入队列，消除线程调度对批次大小的影响 */
    if (config.prefill && receive_fixture(ingress, port_id, config.expected_packets, NULL) != 0)
        goto out;
    if (pthread_create(&worker_thread, NULL, gateway_rdma_worker_run,
                       &worker) != 0)
        goto out;
    worker_started = 1;

    if (!config.prefill && receive_fixture(ingress, port_id, config.expected_packets, streaming ? &worker : NULL) != 0)
        goto out;

    /*
     * 停止入队后等待 worker 退出，再读统计
     * join 不代表全部成功，还要检查完成数、错误数和剩余 slot
     */
    gateway_rdma_worker_stop(&worker);
    pthread_join(worker_thread, NULL);
    worker_started = 0;
    active_slots = GATEWAY_SLOT_COUNT - gateway_slot_count_phase(
        &ingress->slot_pool, GATEWAY_SLOT_FREE);

    printf("GATEWAY_E2E_INGRESS_RESULT rx=%" PRIu64 " udp=%" PRIu64
           " unsupported=%" PRIu64 " staged=%" PRIu64
           " ring_full=%" PRIu64 " slot_exhausted=%" PRIu64 "\n",
           ingress->stats.rx_packets, ingress->stats.udp_packets,
           ingress->stats.unsupported_packets,
           ingress->stats.staged_requests, ingress->stats.ring_full,
           ingress->stats.slot_exhausted);
    printf("GATEWAY_E2E_RDMA_RESULT dequeued=%" PRIu64
           " completed=%" PRIu64 " payload_bytes=%" PRIu64
           " write_bytes=%" PRIu64 " errors=%" PRIu64
           " active_slots=%u\n",
           worker.stats.dequeued_requests, worker.stats.completed_requests,
           worker.stats.payload_bytes, worker.stats.write_bytes,
           worker.stats.errors, active_slots);
    printf("GATEWAY_E2E_BATCH_RESULT limit=%zu batches=%" PRIu64 " max=%" PRIu64 " last=%" PRIu64 " prefill=%d\n",
           config.batch_size, worker.stats.completed_batches, worker.stats.max_batch_size,
           worker.stats.last_batch_size, config.prefill);

    if (streaming) {
        printf("GATEWAY_E2E_STREAM_RESULT records=%" PRIu64 " windows=%" PRIu64 " credit_waits=%" PRIu64
               " resumed=%" PRIu64 " max_outstanding=%" PRIu64 " outstanding=%zu credit_wait_ns=%" PRIu64 "\n",
               worker.stats.completed_requests, worker.stats.windows, worker.stats.credit_waits, worker.stats.resumed,
               worker.stats.max_outstanding, backend.next_remote_slot, worker.stats.credit_wait_ns);
        if (worker.stats.credited_records != records || backend.next_remote_slot != 0) {
            fprintf(stderr, "GATEWAY_E2E_REMOTE_ACK_MISSING\n");
            goto out;
        }
    }
    if (ingress->stats.rx_packets != config.expected_packets || ingress->stats.udp_packets != records ||
        ingress->stats.unsupported_packets != config.expected_packets / 4 ||
        ingress->stats.malformed_packets != 0 ||
        ingress->stats.staged_requests != records ||
        ingress->stats.ring_full != 0 ||
        ingress->stats.slot_exhausted != 0 ||
        worker.stats.dequeued_requests != records || worker.stats.completed_requests != records ||
        worker.stats.payload_bytes != records * 32 ||
        worker.stats.write_bytes != records * (GATEWAY_WIRE_HEADER_SIZE + 32) || worker.stats.errors != 0 ||
        worker.stats.completed_batches == 0 || worker.stats.max_batch_size > config.batch_size ||
        (!streaming && backend.next_remote_slot != records) || active_slots != 0)
        goto out;

    /* 本地 CQE 只确认写请求完成，业务验收还要等服务端逐槽比对后回复 */
    snprintf(line, sizeof(line), "BATCH_DONE requests=%" PRIu64 " last=%" PRIu64 " bytes=%" PRIu64 "\n",
             worker.stats.completed_requests, ingress->next_request_id - 1, worker.stats.write_bytes);
    snprintf(expected_ack, sizeof(expected_ack), "E2E_REMOTE_VALIDATED requests=%" PRIu64 "\n", records);
    if (rdma_cs_send_line(control_fd, line) != 0 ||
        rdma_cs_recv_line(control_fd, line, sizeof(line)) != 0 ||
        strcmp(line, expected_ack) != 0) {
        fprintf(stderr, "GATEWAY_E2E_REMOTE_ACK_MISSING\n");
        goto out;
    }
    printf("GATEWAY_E2E_REMOTE_ACK requests=%" PRIu64 "\n", records);
    rc = EXIT_SUCCESS;

out:
    /* 先等 worker 退出，再释放它用到的资源 */
    if (worker_started) {
        gateway_rdma_worker_stop(&worker);
        pthread_join(worker_thread, NULL);
    }
    rdma_cs_close_fd(control_fd);
    if (gateway_rdma_backend_destroy(&backend) != 0)
        cleanup_failed = 1;
    if (port_started && rte_eth_dev_stop(port_id) != 0)
        cleanup_failed = 1;
    /* 关闭端口后再释放队列引用的 mbuf 池 */
    if (rte_eth_dev_is_valid_port(port_id) && rte_eth_dev_close(port_id) != 0)
        cleanup_failed = 1;
    else if (pool != NULL)
        rte_mempool_free(pool);
    free(ingress);
    if (rte_eal_cleanup() != 0)
        cleanup_failed = 1;
    if (cleanup_failed)
        rc = EXIT_FAILURE;
    if (rc == EXIT_SUCCESS)
        puts("DPDK_RDMA_GATEWAY_PHASE4_E2E_PASS");
    printf("cleanup=%s role=e2e_client result=%s\n", cleanup_failed ? "failed" : "complete",
           rc == EXIT_SUCCESS ? "pass" : "fail");
    return rc;
}
