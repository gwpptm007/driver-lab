#include "gateway_rdma_worker.h"

#include <errno.h>
#include <sched.h>
#include <stdio.h>
#include <string.h>

void gateway_rdma_worker_init(struct gateway_rdma_worker *worker,
                              struct gateway_ingress_context *ingress,
                              struct gateway_rdma_backend *backend)
{
    memset(worker, 0, sizeof(*worker));
    worker->ingress = ingress;
    worker->backend = backend;
    worker->batch_limit = GATEWAY_RDMA_BATCH_MAX;
    atomic_init(&worker->stop, 0);
}

int gateway_rdma_worker_set_batch_limit(struct gateway_rdma_worker *worker, size_t limit)
{
    if (limit == 0 || limit > GATEWAY_RDMA_BATCH_MAX)
        return -EINVAL;
    worker->batch_limit = limit;
    return 0;
}

void gateway_rdma_worker_stop(struct gateway_rdma_worker *worker)
{
    /* 发布停止标记前已经入队的描述符，在 worker 复查队列时必须可见 */
    atomic_store_explicit(&worker->stop, 1, memory_order_release);
}

/*
 * 每轮尽量取出队列中已经到达的请求，一条也能立即发送
 * 发送期间由 worker 独占 QP 和 CQ，主线程 join 后才能释放资源
 */
void *gateway_rdma_worker_run(void *argument)
{
    struct gateway_rdma_worker *worker = argument;
    struct gateway_request requests[GATEWAY_RDMA_BATCH_MAX];
    int ret;

    for (;;) {
        size_t count = 0;

        while (count < worker->batch_limit) {
            struct gateway_request *request = &requests[count];

            ret = gateway_ring_dequeue(&worker->ingress->request_ring, request);
            if (ret == -ENOENT && count != 0)
                break;
            if (ret == -ENOENT) {
                if (!atomic_load_explicit(&worker->stop, memory_order_acquire)) {
                    sched_yield();
                    continue;
                }
                /* 首次读空后可能恰好来了最后一笔，看到 stop 后再读空才可以退出 */
                ret = gateway_ring_dequeue(&worker->ingress->request_ring, request);
                if (ret == -ENOENT)
                    return NULL;
            }
            if (ret != 0)
                goto failed;
            worker->stats.dequeued_requests++;
            ret = gateway_slot_mark_inflight(&worker->ingress->slot_pool, request->slot_id, request->generation);
            if (ret != 0)
                goto failed;
            if (worker->ingress->slot_pool.slots[request->slot_id].payload_len != request->payload_len) {
                ret = -EMSGSIZE;
                goto failed;
            }
            count++;
        }

        ret = gateway_rdma_write_batch(worker->backend, requests, worker->ingress->staging, count);
        if (ret != 0)
            goto failed;
        worker->stats.completed_batches++;
        worker->stats.last_batch_size = count;
        if (worker->stats.max_batch_size < count)
            worker->stats.max_batch_size = count;

        /* 只有收到本批尾项的成功通知，才逐个归还这次使用的 staging 槽 */
        for (size_t i = 0; i < count; i++) {
            const struct gateway_request *request = &requests[i];

            ret = gateway_slot_complete(&worker->ingress->slot_pool, request->slot_id, request->generation);
            if (ret != 0)
                goto failed;
            worker->stats.completed_requests++;
            worker->stats.payload_bytes += request->payload_len;
            worker->stats.write_bytes += GATEWAY_WIRE_HEADER_SIZE + request->payload_len;
        }
    }

failed:
    /* 失败批次的槽保留现场，主线程收尾时会同时看到错误计数和未归还的槽 */
    worker->stats.errors++;
    fprintf(stderr, "gateway RDMA worker stopped rc=%d\n", ret);
    return NULL;
}
