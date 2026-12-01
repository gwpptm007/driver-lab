#ifndef GATEWAY_RDMA_WORKER_H
#define GATEWAY_RDMA_WORKER_H

#include <stdatomic.h>
#include <stdint.h>

#include "gateway_ingress.h"
#include "gateway_rdma_backend.h"

struct gateway_rdma_worker_stats {
    uint64_t dequeued_requests;
    uint64_t completed_requests;
    uint64_t completed_batches;
    uint64_t max_batch_size;
    uint64_t last_batch_size;
    uint64_t payload_bytes;
    uint64_t write_bytes;
    uint64_t errors;
    /* 服务端确认过的记录才允许被下一窗覆盖 */
    uint64_t credited_records;
    uint64_t windows;
    uint64_t credit_waits;
    uint64_t resumed;
    uint64_t max_outstanding;
    uint64_t credit_wait_ns;
};

struct gateway_rdma_worker {
    struct gateway_ingress_context *ingress;
    struct gateway_rdma_backend *backend;
    struct gateway_rdma_worker_stats stats;
    size_t batch_limit;
    uint64_t stream_records;
    int control_fd;
    _Atomic int stop;
};

/* 主线程完成最后一次入队后调用 stop，worker 仍会处理队列里的尾批 */
void gateway_rdma_worker_init(struct gateway_rdma_worker *worker,
                              struct gateway_ingress_context *ingress,
                              struct gateway_rdma_backend *backend);
/* 启动线程前选定每批最多发送几条，设为 1 时每笔都有单独的完成通知 */
int gateway_rdma_worker_set_batch_limit(struct gateway_rdma_worker *worker, size_t limit);
void gateway_rdma_worker_stop(struct gateway_rdma_worker *worker);
void *gateway_rdma_worker_run(void *argument);

#endif
