#include "gateway_rdma_worker.h"

#include <errno.h>
#include <sched.h>
#include <string.h>

void gateway_rdma_worker_init(struct gateway_rdma_worker *worker,
                              struct gateway_ingress_context *ingress,
                              struct gateway_rdma_backend *backend)
{
    memset(worker, 0, sizeof(*worker));
    worker->ingress = ingress;
    worker->backend = backend;
    atomic_init(&worker->stop, 0);
}

void gateway_rdma_worker_stop(struct gateway_rdma_worker *worker)
{
    /* release 与 worker acquire 配对，发布 producer 已结束的事实。 */
    atomic_store_explicit(&worker->stop, 1, memory_order_release);
}

/*
 * 借用主线程的资源，join 后才能释放
 * 每次 WRITE 都等 CQE，不并行发送，也不自动重试
 */
void *gateway_rdma_worker_run(void *argument)
{
    struct gateway_rdma_worker *worker = argument;

    for (;;) {
        struct gateway_request request;
        int ret = gateway_ring_dequeue(&worker->ingress->request_ring,
                                       &request);

        if (ret == -ENOENT) {
            /*
             * 读空后若刚好又入队并 stop，这里可能提前退出
             * 待修复：看到 stop 后复查 ring，并补对应时序测试
             */
            if (atomic_load_explicit(&worker->stop, memory_order_acquire))
                break;
            sched_yield();
            continue;
        }
        if (ret != 0) {
            worker->stats.errors++;
            break;
        }

        worker->stats.dequeued_requests++;
        if (gateway_slot_mark_inflight(&worker->ingress->slot_pool,
                                       request.slot_id,
                                       request.generation) != 0 ||
            gateway_rdma_write_request(
                worker->backend, &request,
                worker->ingress->staging[request.slot_id].payload) != 0 ||
            gateway_slot_complete(&worker->ingress->slot_pool,
                                  request.slot_id,
                                  request.generation) != 0) {
            /* 失败时不假装完成，留给主线程报错和清理 */
            worker->stats.errors++;
            break;
        }
        worker->stats.completed_requests++;
        worker->stats.payload_bytes += request.payload_len;
        worker->stats.write_bytes += GATEWAY_WIRE_HEADER_SIZE +
                                     request.payload_len;
    }
    return NULL;
}
