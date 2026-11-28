#include "gateway_rdma_backend.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FIXTURE_REQUESTS 48U
#define FIXTURE_PAYLOAD_LEN 32U

/* 从造包脚本约定的五元组计算预期值，这里只依赖包序号，无需信任客户端上报的内容 */
static uint64_t fixture_flow_hash(unsigned int packet_index)
{
    unsigned int src_port = 10000 + packet_index;
    uint8_t tuple[] = {
        10, 1, 0, (uint8_t)(packet_index % 200 + 1), 10, 20, 0, 1,
        (uint8_t)(src_port >> 8), (uint8_t)src_port, (uint8_t)(20000 >> 8), (uint8_t)20000, 17
    };
    uint64_t hash = 1469598103934665603ULL;

    for (size_t i = 0; i < sizeof(tuple); i++) {
        hash ^= tuple[i];
        hash *= 1099511628211ULL;
    }
    return hash;
}

static int validate_fixture(struct gateway_rdma_backend *backend)
{
    for (unsigned int slot = 0; slot < FIXTURE_REQUESTS; slot++) {
        /* 每四帧的最后一帧是 ICMP，只有前三帧占用连续的远端槽位 */
        unsigned int packet_index = slot / 3 * 4 + slot % 3;
        struct gateway_request expected = {
            .request_id = slot + 1, .flow_hash = fixture_flow_hash(packet_index), .generation = 1,
            .payload_len = FIXTURE_PAYLOAD_LEN, .opcode = GATEWAY_OP_RDMA_WRITE
        };
        const uint8_t *record = backend->batch_buf + slot * GATEWAY_RDMA_RECORD_SIZE;
        char payload[FIXTURE_PAYLOAD_LEN];
        uint8_t header[GATEWAY_WIRE_HEADER_SIZE];
        int prefix = snprintf(payload, sizeof(payload), "GATEWAY_UDP_%04u", packet_index);

        if (prefix < 0 || (size_t)prefix >= sizeof(payload))
            return -1;
        memset(payload + prefix, '.', sizeof(payload) - (size_t)prefix);
        /* 先核完整载荷，再比对整段预期报头，包括入口、队列、代数、流哈希和保留位 */
        if (gateway_rdma_validate_remote_slot(backend, slot, expected.request_id,
                                              (const uint8_t *)payload, sizeof(payload)) != 0 ||
            gateway_wire_encode(&expected, header, sizeof(header)) != 0 || memcmp(record, header, sizeof(header)) != 0) {
            fprintf(stderr, "GATEWAY_E2E_REMOTE_RECORD_REJECT slot=%u expected_id=%" PRIu64 "\n",
                    slot, expected.request_id);
            return -1;
        }
    }
    return 0;
}

static int run_server(const struct rdma_cs_options *options)
{
    struct gateway_rdma_backend backend;
    char line[RDMA_CS_LINE_SIZE];
    int listen_fd = -1;
    int conn_fd = -1;
    int rc = EXIT_FAILURE;
    int cleanup_failed;

    if (gateway_rdma_backend_create(&backend, options, RDMA_CS_ROLE_SERVER,
                                    0x34567U) != 0 || gateway_rdma_backend_enable_batch(&backend) != 0)
        goto out;
    listen_fd = rdma_cs_tcp_listen(options->listen_addr, options->tcp_port);
    if (listen_fd < 0)
        goto out;
    puts("GATEWAY_E2E_LISTENING");
    fflush(stdout);
    conn_fd = rdma_cs_tcp_accept(listen_fd);
    if (conn_fd < 0 || gateway_rdma_backend_connect(&backend, conn_fd) != 0)
        goto out;
    puts("GATEWAY_E2E_SERVER_READY");

    /* 客户端等到所有批次的尾项完成才发通知，这时可以逐槽读取结果 */
    if (rdma_cs_recv_line(conn_fd, line, sizeof(line)) != 0 ||
        strcmp(line, "BATCH_DONE requests=48 last=48 bytes=3456\n") != 0 || validate_fixture(&backend) != 0)
        goto out;
    puts("GATEWAY_E2E_REMOTE_RECORDS_PASS records=48 first=1 last=48 payload_bytes=1536 write_bytes=3456");
    puts("GATEWAY_E2E_REMOTE_LAST_RECORD_PASS request_id=48 payload=GATEWAY_UDP_0062");
    if (rdma_cs_send_line(conn_fd, "E2E_REMOTE_VALIDATED requests=48\n") != 0)
        goto out;
    rc = EXIT_SUCCESS;

out:
    rdma_cs_close_fd(conn_fd);
    rdma_cs_close_fd(listen_fd);
    cleanup_failed = gateway_rdma_backend_destroy(&backend) != 0;
    if (cleanup_failed)
        rc = EXIT_FAILURE;
    if (rc == EXIT_SUCCESS)
        puts("DPDK_RDMA_GATEWAY_PHASE4_SERVER_PASS");
    printf("cleanup=%s role=e2e_server result=%s\n", cleanup_failed ? "failed" : "complete",
           rc == EXIT_SUCCESS ? "pass" : "fail");
    return rc;
}

int main(int argc, char **argv)
{
    struct rdma_cs_options options;
    int parsed = rdma_cs_parse_common(argc, argv, &options,
                                      RDMA_CS_ROLE_SERVER);

    if (parsed > 0)
        return EXIT_SUCCESS;
    if (parsed < 0)
        return EXIT_FAILURE;
    return run_server(&options);
}
