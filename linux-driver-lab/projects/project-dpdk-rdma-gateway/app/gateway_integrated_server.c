#define _POSIX_C_SOURCE 200809L
#include "gateway_rdma_backend.h"
#include "gateway_stream.h"

#include <errno.h>
#include <inttypes.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define LEGACY_FIXTURE_REQUESTS 48U
#define FIXTURE_PAYLOAD_LEN 32U

/* 从造包脚本约定的五元组计算预期值，这里只依赖包序号，无需信任客户端上报的内容 */
static uint64_t fixture_flow_hash(uint32_t packet_index)
{
    uint16_t src_port = (uint16_t)(10000U + packet_index);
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

static uint32_t fixture_packet_index(uint64_t request_id)
{
    /* 每四帧的最后一帧是 ICMP，绝对请求号只数 UDP，跨窗口后仍接着计数 */
    uint64_t index = request_id - 1;
    return (uint32_t)(index / 3 * 4 + index % 3);
}

static int validate_window(struct gateway_rdma_backend *backend, uint64_t first, uint64_t end)
{
    for (uint64_t id = first; id <= end; id++) {
        uint32_t packet_index = fixture_packet_index(id);
        size_t slot = (size_t)((id - 1) % GATEWAY_RDMA_REMOTE_SLOTS);
        struct gateway_request expected = {
            .request_id = id, .flow_hash = fixture_flow_hash(packet_index),
            .generation = (uint32_t)((id - 1) / GATEWAY_SLOT_COUNT + 1),
            .payload_len = FIXTURE_PAYLOAD_LEN, .opcode = GATEWAY_OP_RDMA_WRITE
        };
        const uint8_t *record = backend->batch_buf + slot * GATEWAY_RDMA_RECORD_SIZE;
        char payload[FIXTURE_PAYLOAD_LEN];
        uint8_t header[GATEWAY_WIRE_HEADER_SIZE];
        int prefix = snprintf(payload, sizeof(payload), "GATEWAY_UDP_%04" PRIu32, packet_index);

        if (prefix < 0 || (size_t)prefix >= sizeof(payload))
            return -1;
        memset(payload + prefix, '.', sizeof(payload) - (size_t)prefix);
        /* 序号防止误读上一圈，代数来自本地 staging 的轮次，剩余报头和完整载荷也要逐字节核对 */
        if (gateway_rdma_validate_remote_slot(backend, slot, id, (const uint8_t *)payload, sizeof(payload)) != 0 ||
            gateway_wire_encode(&expected, header, sizeof(header)) != 0 || memcmp(record, header, sizeof(header)) != 0) {
            fprintf(stderr, "GATEWAY_E2E_REMOTE_RECORD_REJECT slot=%zu expected_id=%" PRIu64 "\n", slot, id);
            return -1;
        }
    }
    return 0;
}

static int read_credit_delay(unsigned int *delay_ms)
{
    const char *text = getenv("GATEWAY_CREDIT_DELAY_MS");
    char *end;
    unsigned long value;

    *delay_ms = 0;
    if (text == NULL)
        return 0;
    if (*text < '0' || *text > '9')
        return -1;
    errno = 0;
    value = strtoul(text, &end, 10);
    if (errno != 0 || *end != '\0' || value > 2000)
        return -1;
    *delay_ms = (unsigned int)value;
    return 0;
}

static int delay_credit(unsigned int delay_ms)
{
    struct timespec remaining = {.tv_sec = delay_ms / 1000, .tv_nsec = (long)(delay_ms % 1000) * 1000000L};

    while (nanosleep(&remaining, &remaining) != 0) {
        if (errno != EINTR)
            return -1;
    }
    return 0;
}

static int parse_open(const char *line, uint32_t *packets)
{
    static const char prefix[] = "STREAM_OPEN packets=";
    const char *text = line + sizeof(prefix) - 1;
    char *end;
    unsigned long long count;

    /* 只接受双方约定的十进制整行，拒绝负数、超长数和换行前的多余字段 */
    if (strncmp(line, prefix, sizeof(prefix) - 1) != 0 || *text < '1' || *text > '9')
        return -1;
    errno = 0;
    count = strtoull(text, &end, 10);
    if (errno != 0 || strcmp(end, "\n") != 0 || count < 4 || count > UINT32_MAX || count % 4 != 0)
        return -1;
    *packets = (uint32_t)count;
    return 0;
}

static int consume_stream(struct gateway_rdma_backend *backend, int fd, uint64_t requests, unsigned int delay_ms)
{
    uint64_t consumed = 0;

    while (consumed < requests) {
        uint64_t count = requests - consumed;
        if (count > GATEWAY_RDMA_REMOTE_SLOTS)
            count = GATEWAY_RDMA_REMOTE_SLOTS;
        uint64_t end = consumed + count;

        /* 发送方先等批尾 CQE 再公布整窗，接收方校完这一窗才允许对端覆盖同一片内存 */
        if (gateway_stream_expect_value(fd, "STREAM_WINDOW", "end", end) != 0 ||
            validate_window(backend, consumed + 1, end) != 0 ||
            (delay_ms != 0 && delay_credit(delay_ms) != 0) ||
            gateway_stream_send_value(fd, "STREAM_CREDIT", "end", end) != 0)
            return -1;
        printf("GATEWAY_STREAM_WINDOW_VALIDATED first=%" PRIu64 " end=%" PRIu64 " records=%" PRIu64 "\n",
               consumed + 1, end, count);
        consumed = end;
    }
    return 0;
}

static int verify_session(struct gateway_rdma_backend *backend, int fd, unsigned int delay_ms)
{
    uint32_t packets = 0;
    uint64_t requests = LEGACY_FIXTURE_REQUESTS;
    char line[RDMA_CS_LINE_SIZE], expected[RDMA_CS_LINE_SIZE];

    if (rdma_cs_recv_line(fd, line, sizeof(line)) != 0)
        return -1;
    if (strncmp(line, "STREAM_OPEN ", sizeof("STREAM_OPEN ") - 1) == 0) {
        if (parse_open(line, &packets) != 0 || gateway_stream_send_value(fd, "STREAM_READY", "packets", packets) != 0)
            return -1;
        requests = (uint64_t)(packets / 4) * 3;
        if (consume_stream(backend, fd, requests, delay_ms) != 0 || rdma_cs_recv_line(fd, line, sizeof(line)) != 0)
            return -1;
    }

    uint64_t payload_bytes = requests * FIXTURE_PAYLOAD_LEN;
    uint64_t write_bytes = payload_bytes + requests * GATEWAY_WIRE_HEADER_SIZE;
    snprintf(expected, sizeof(expected), "BATCH_DONE requests=%" PRIu64 " last=%" PRIu64 " bytes=%" PRIu64 "\n",
             requests, requests, write_bytes);
    if (strcmp(line, expected) != 0)
        return -1;
    /* 旧客户端只在会话末尾通知一次，按原协议在这里核验 48 条；流模式已在每次归还窗口前核验 */
    if (packets == 0 && validate_window(backend, 1, requests) != 0)
        return -1;
    if (gateway_stream_send_value(fd, "E2E_REMOTE_VALIDATED", "requests", requests) != 0)
        return -1;

    if (packets != 0) {
        uint64_t windows = (requests + GATEWAY_RDMA_REMOTE_SLOTS - 1) / GATEWAY_RDMA_REMOTE_SLOTS;
        printf("GATEWAY_STREAM_SERVER_RESULT requests=%" PRIu64 " windows=%" PRIu64 " delay_ms=%u\n",
               requests, windows, delay_ms);
    }
    printf("GATEWAY_E2E_REMOTE_RECORDS_PASS records=%" PRIu64 " first=1 last=%" PRIu64
           " payload_bytes=%" PRIu64 " write_bytes=%" PRIu64 "\n", requests, requests, payload_bytes, write_bytes);
    printf("GATEWAY_E2E_REMOTE_LAST_RECORD_PASS request_id=%" PRIu64 " payload=GATEWAY_UDP_%04" PRIu32 "\n",
           requests, fixture_packet_index(requests));
    return 0;
}

static int run_server(const struct rdma_cs_options *options, unsigned int delay_ms)
{
    struct gateway_rdma_backend backend;
    int listen_fd = -1;
    int conn_fd = -1;
    int rc = EXIT_FAILURE;
    int cleanup_failed;

    if (gateway_rdma_backend_create(&backend, options, RDMA_CS_ROLE_SERVER, 0x34567U) != 0 ||
        gateway_rdma_backend_enable_batch(&backend) != 0)
        goto out;
    listen_fd = rdma_cs_tcp_listen(options->listen_addr, options->tcp_port);
    if (listen_fd < 0)
        goto out;
    puts("GATEWAY_E2E_LISTENING");
    fflush(stdout);
    conn_fd = rdma_cs_tcp_accept(listen_fd);
    if (conn_fd < 0 || gateway_stream_configure_socket(conn_fd) != 0 || gateway_rdma_backend_connect(&backend, conn_fd) != 0)
        goto out;
    puts("GATEWAY_E2E_SERVER_READY");
    if (verify_session(&backend, conn_fd, delay_ms) == 0)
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
    unsigned int delay_ms;
    int parsed = rdma_cs_parse_common(argc, argv, &options, RDMA_CS_ROLE_SERVER);

    if (parsed > 0)
        return EXIT_SUCCESS;
    if (parsed < 0)
        return EXIT_FAILURE;
    if (read_credit_delay(&delay_ms) != 0) {
        fprintf(stderr, "expected GATEWAY_CREDIT_DELAY_MS=0..2000\n");
        return EXIT_FAILURE;
    }
    /* 对端提前断开时沿统一错误路径释放 QP 和内存 */
    if (signal(SIGPIPE, SIG_IGN) == SIG_ERR)
        return EXIT_FAILURE;
    return run_server(&options, delay_ms);
}
