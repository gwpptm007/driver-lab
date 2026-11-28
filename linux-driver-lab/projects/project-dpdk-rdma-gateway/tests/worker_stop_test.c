#include "gateway_rdma_worker.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

static struct gateway_ingress_context ingress;
static struct gateway_rdma_backend backend;
static struct gateway_rdma_worker worker;
static const uint8_t payload[] = { 0x12, 0x34, 0x56, 0x78 };
static struct gateway_request tail = {
    .request_id = 42,
    .slot_id = 7,
    .payload_len = sizeof(payload),
    .opcode = GATEWAY_OP_RDMA_WRITE,
};
static int published;
static unsigned int writes;

int __real_gateway_ring_dequeue(struct gateway_request_ring *ring, struct gateway_request *request);

/* 先取得真实的空队列结果，再插入生产者的两步操作，每次运行都能命中同一个退出窗口 */
int __wrap_gateway_ring_dequeue(struct gateway_request_ring *ring, struct gateway_request *request)
{
    int ret = __real_gateway_ring_dequeue(ring, request);

    if (ret == -ENOENT && !published) {
        published = gateway_ring_enqueue(ring, &tail) == 0;
        gateway_rdma_worker_stop(&worker);
    }
    return ret;
}

/* 在后端入口核对尾请求和在途槽，让 worker 走完真实的完成与回收逻辑 */
int gateway_rdma_write_batch(struct gateway_rdma_backend *target, const struct gateway_request *requests,
                             const struct gateway_staging_slot *staging, size_t count)
{
    if (target != &backend || count != 1 || requests[0].request_id != tail.request_id ||
        requests[0].slot_id != tail.slot_id || requests[0].generation != tail.generation ||
        requests[0].payload_len != sizeof(payload) || staging != ingress.staging ||
        atomic_load(&ingress.slot_pool.slots[tail.slot_id].phase) != GATEWAY_SLOT_INFLIGHT ||
        memcmp(staging[tail.slot_id].payload, payload, sizeof(payload)) != 0)
        return -EINVAL;

    ++writes;
    return 0;
}

int main(void)
{
    struct gateway_request pending;

    gateway_ring_init(&ingress.request_ring);
    gateway_slot_pool_init(&ingress.slot_pool);
    if (gateway_slot_prepare(&ingress.slot_pool, tail.slot_id, tail.payload_len, &tail.generation) != 0)
        return 1;
    memcpy(ingress.staging[tail.slot_id].payload, payload, sizeof(payload));
    gateway_rdma_worker_init(&worker, &ingress, &backend);
    gateway_rdma_worker_run(&worker);

    if (!published || writes != 1 || worker.stats.dequeued_requests != 1 ||
        worker.stats.completed_requests != 1 || worker.stats.errors != 0 ||
        __real_gateway_ring_dequeue(&ingress.request_ring, &pending) != -ENOENT ||
        gateway_slot_count_phase(&ingress.slot_pool, GATEWAY_SLOT_FREE) != GATEWAY_SLOT_COUNT) {
        fprintf(stderr, "GATEWAY_WORKER_STOP_FAIL published=%d writes=%u\n", published, writes);
        return 1;
    }
    puts("GATEWAY_WORKER_STOP_PASS tail_requests=1 ring=empty slots=free");
    return 0;
}
