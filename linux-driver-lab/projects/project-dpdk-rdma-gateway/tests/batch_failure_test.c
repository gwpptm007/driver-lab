#include "gateway_rdma_worker.h"

#include <errno.h>
#include <stdio.h>

enum provider_result { POST_PARTIAL, POLL_ERROR, WC_ERROR, WRONG_WR_ID, WRONG_OPCODE, TAIL_SUCCESS, LAST_SLOTS };

static const uint64_t remote_addr = 0x10000;

/* 用 verbs 的两个回调控制提交和完成，其余代码都走正式 worker 与批量 WRITE */
static enum provider_result scenario;
static unsigned int posts, polls;
static int valid_chain;
static struct gateway_ingress_context ingress;
static struct gateway_request requests[2];
static uint8_t records[2 * GATEWAY_RDMA_RECORD_SIZE];

static int fake_post(struct ibv_qp *qp, struct ibv_send_wr *first, struct ibv_send_wr **bad)
{
    struct ibv_send_wr *wr = first;
    size_t start = scenario == LAST_SLOTS ? GATEWAY_RDMA_REMOTE_SLOTS - 2 : 2;

    (void)qp;
    ++posts;
    for (size_t i = 0; i < 2; ++i) {
        if (wr == NULL || wr->wr_id != requests[i].request_id || wr->opcode != IBV_WR_RDMA_WRITE ||
            wr->num_sge != 1 || wr->sg_list == NULL ||
            wr->sg_list->addr != (uintptr_t)(records + i * GATEWAY_RDMA_RECORD_SIZE) ||
            wr->wr.rdma.remote_addr != remote_addr + (start + i) * GATEWAY_RDMA_RECORD_SIZE ||
            wr->send_flags != (i == 1 ? IBV_SEND_SIGNALED : 0))
            return EINVAL;
        wr = wr->next;
    }
    if (wr != NULL)
        return EINVAL;
    valid_chain = 1;
    if (scenario == POST_PARTIAL) {
        /* 第一条已被设备接收，第二条是首个未提交项，尾部完成通知不会出现 */
        *bad = first->next;
        return ENOMEM;
    }
    return 0;
}

static int fake_poll(struct ibv_cq *cq, int count, struct ibv_wc *wc)
{
    (void)cq;
    ++polls;
    if (count < 1 || scenario == POLL_ERROR)
        return -1;
    *wc = (struct ibv_wc){
        .wr_id = scenario == WRONG_WR_ID || scenario == WC_ERROR ? requests[0].request_id : requests[1].request_id,
        .status = scenario == WC_ERROR ? IBV_WC_LOC_PROT_ERR : IBV_WC_SUCCESS,
        .opcode = scenario == WRONG_OPCODE ? IBV_WC_SEND : IBV_WC_RDMA_WRITE,
    };
    return 1;
}

static int run_case(enum provider_result result)
{
    struct ibv_context context = {0};
    struct ibv_qp qp = { .context = &context };
    struct ibv_cq cq = { .context = &context };
    struct ibv_mr mr = { .lkey = 5 };
    struct gateway_rdma_backend backend = {
        .verbs = { .qp = &qp, .cq = &cq },
        .remote = { .addr = remote_addr, .rkey = 9 },
        .role = RDMA_CS_ROLE_CLIENT,
        .batch_buf = records,
        .batch_mr = &mr,
        .next_remote_slot = result == LAST_SLOTS ? GATEWAY_RDMA_REMOTE_SLOTS - 2 : 2,
        .connected = 1,
    };
    struct gateway_rdma_worker worker;

    scenario = result;
    posts = polls = 0;
    valid_chain = 0;
    context.ops.post_send = fake_post;
    context.ops.poll_cq = fake_poll;
    gateway_ring_init(&ingress.request_ring);
    gateway_slot_pool_init(&ingress.slot_pool);
    for (uint32_t i = 0; i < 2; ++i) {
        requests[i] = (struct gateway_request){
            .request_id = 100 + i, .slot_id = i + 3, .payload_len = 1, .opcode = GATEWAY_OP_RDMA_WRITE,
        };
        struct gateway_request *request = &requests[i];
        if (gateway_slot_prepare(&ingress.slot_pool, request->slot_id, request->payload_len, &request->generation) != 0)
            return 1;
        ingress.staging[request->slot_id].payload[0] = (uint8_t)request->request_id;
        if (gateway_ring_enqueue(&ingress.request_ring, request) != 0)
            return 1;
    }

    gateway_rdma_worker_init(&worker, &ingress, &backend);
    gateway_rdma_worker_stop(&worker);
    gateway_rdma_worker_run(&worker);

    if (!valid_chain || posts != 1 || polls != (result == POST_PARTIAL ? 0U : 1U) || worker.stats.dequeued_requests != 2)
        return 1;
    if (result == TAIL_SUCCESS || result == LAST_SLOTS) {
        if (worker.stats.errors != 0 || worker.stats.completed_requests != 2 ||
            gateway_slot_count_phase(&ingress.slot_pool, GATEWAY_SLOT_FREE) != GATEWAY_SLOT_COUNT)
            return 1;
        if (result == TAIL_SUCCESS)
            return backend.next_remote_slot != 4;
        /* 刚好写满后再发一条，检查容量时就应拒绝，发送缓冲里的记录也应保留 */
        if (backend.next_remote_slot != GATEWAY_RDMA_REMOTE_SLOTS)
            return 1;
        ingress.staging[requests[0].slot_id].payload[0] = 0xff;
        return gateway_rdma_write_batch(&backend, requests, ingress.staging, 1) != -ENOSPC ||
               backend.next_remote_slot != GATEWAY_RDMA_REMOTE_SLOTS || posts != 1 || polls != 1 ||
               records[GATEWAY_WIRE_HEADER_SIZE] != requests[0].request_id;
    }

    if (worker.stats.errors != 1 || worker.stats.completed_requests != 0 || backend.next_remote_slot != 2 ||
        gateway_slot_count_phase(&ingress.slot_pool, GATEWAY_SLOT_INFLIGHT) != 2)
        return 1;
    /* 改变下一次调用的数据，验证失败会话不会覆盖设备可能仍在读取的第一条记录 */
    ingress.staging[requests[0].slot_id].payload[0] = 0xff;
    return gateway_rdma_write_batch(&backend, requests, ingress.staging, 2) == 0 ||
           posts != 1 || records[GATEWAY_WIRE_HEADER_SIZE] != requests[0].request_id;
}

static int test_corrupt_first_record(void)
{
    struct ibv_mr mr = {0};
    struct gateway_rdma_backend server = { .role = RDMA_CS_ROLE_SERVER, .batch_buf = records, .batch_mr = &mr };
    const uint8_t payloads[] = { 0x53, 0xa7 };

    for (size_t i = 0; i < 2; ++i) {
        struct gateway_request request = {
            .request_id = i + 1, .generation = 1, .payload_len = 1, .opcode = GATEWAY_OP_RDMA_WRITE,
        };
        uint8_t *record = records + i * GATEWAY_RDMA_RECORD_SIZE;
        if (gateway_wire_encode(&request, record, GATEWAY_RDMA_RECORD_SIZE) != 0)
            return 1;
        record[GATEWAY_WIRE_HEADER_SIZE] = payloads[i];
        if (gateway_rdma_validate_remote_slot(&server, i, request.request_id, &payloads[i], 1) != 0)
            return 1;
    }
    /* 尾记录仍然正确，逐槽验证才能发现前一条的内容发生变化 */
    records[GATEWAY_WIRE_HEADER_SIZE] ^= 1;
    return gateway_rdma_validate_remote_slot(&server, 0, 1, &payloads[0], 1) != -EPROTO ||
           gateway_rdma_validate_remote_slot(&server, 1, 2, &payloads[1], 1) != 0;
}

int main(void)
{
    const char *names[] = { "partial_post", "poll_error", "wc_error", "wrong_wr_id", "wrong_opcode", "tail_success", "last_slots" };

    for (int i = POST_PARTIAL; i <= LAST_SLOTS; ++i) {
        if (run_case(i) != 0) {
            fprintf(stderr, "GATEWAY_BATCH_PROVIDER_FAIL case=%s posts=%u polls=%u\n", names[i], posts, polls);
            return 1;
        }
        printf("GATEWAY_BATCH_PROVIDER_PASS case=%s\n", names[i]);
    }
    if (test_corrupt_first_record() != 0) {
        fputs("GATEWAY_BATCH_PROVIDER_FAIL case=corrupt_non_tail\n", stderr);
        return 1;
    }
    puts("GATEWAY_BATCH_PROVIDER_PASS case=corrupt_non_tail");
    return 0;
}
