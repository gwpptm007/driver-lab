#include "gateway_rdma_worker.h"
#include "gateway_stream.h"

#include <errno.h>
#include <sched.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

void gateway_rdma_worker_init(struct gateway_rdma_worker *worker,
                              struct gateway_ingress_context *ingress,
                              struct gateway_rdma_backend *backend)
{
    memset(worker, 0, sizeof(*worker));
    worker->ingress = ingress;
    worker->backend = backend;
    worker->batch_limit = GATEWAY_RDMA_BATCH_MAX;
    worker->control_fd = -1;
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

/* 批尾 CQE 已经到达，仍须等接收方读完这一窗，才可从远端槽 0 重新写起 */
static int confirm_window(struct gateway_rdma_worker *worker)
{
    struct gateway_rdma_worker_stats *stats = &worker->stats;
    struct timespec start, end;
    int needs_more = stats->completed_requests < worker->stream_records;
    int rc;

    if (needs_more) {
        stats->credit_waits++;
        if (clock_gettime(CLOCK_MONOTONIC, &start) != 0)
            return -errno;
    }
    rc = gateway_stream_exchange(worker->control_fd, "STREAM_WINDOW", "STREAM_CREDIT", "end", stats->completed_requests);
    if (rc != 0)
        return rc;
    if (needs_more) {
        if (clock_gettime(CLOCK_MONOTONIC, &end) != 0)
            return -errno;
        stats->credit_wait_ns += (int64_t)(end.tv_sec - start.tv_sec) * 1000000000 + end.tv_nsec - start.tv_nsec;
    }
    stats->credited_records = stats->completed_requests;
    stats->windows++;
    worker->backend->next_remote_slot = 0;
    return 0;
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
        size_t limit = worker->batch_limit;

        /* 每个批尾只对应一个窗口，剩余槽位不足一批时先发送短批 */
        if (worker->stream_records && GATEWAY_RDMA_REMOTE_SLOTS - worker->backend->next_remote_slot < limit)
            limit = GATEWAY_RDMA_REMOTE_SLOTS - worker->backend->next_remote_slot;
        while (count < limit) {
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
            if (worker->stream_records && worker->stats.dequeued_requests >= worker->stream_records) {
                ret = -EPROTO;
                goto failed;
            }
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
        if (worker->stream_records) {
            size_t used = worker->backend->next_remote_slot;

            /* 新窗口第一批实际写完，才记作一次从背压中恢复 */
            if (used == count && worker->stats.credited_records)
                worker->stats.resumed++;
            if (used > worker->stats.max_outstanding)
                worker->stats.max_outstanding = used;
            if (used == GATEWAY_RDMA_REMOTE_SLOTS || worker->stats.completed_requests == worker->stream_records) {
                ret = confirm_window(worker);
                if (ret != 0)
                    goto failed;
            }
        }
    }

failed:
    /* 失败批次的槽保留现场，主线程收尾时会同时看到错误计数和未归还的槽 */
    worker->stats.errors++;
    /* 唤醒还在等本地空槽的生产者，避免失败时双方互等 */
    atomic_store_explicit(&worker->stop, 1, memory_order_release);
    fprintf(stderr, "gateway RDMA worker stopped rc=%d\n", ret);
    return NULL;
}
