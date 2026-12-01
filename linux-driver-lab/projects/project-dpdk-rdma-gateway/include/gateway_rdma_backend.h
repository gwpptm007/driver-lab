#ifndef GATEWAY_RDMA_BACKEND_H
#define GATEWAY_RDMA_BACKEND_H

#include <stddef.h>
#include <stdint.h>

#include "gateway_contract.h"
#include "rdma_cs.h"

#define GATEWAY_RDMA_BATCH_MAX 8U
#define GATEWAY_RDMA_REMOTE_SLOTS 64U
#define GATEWAY_RDMA_RECORD_SIZE (GATEWAY_WIRE_HEADER_SIZE + GATEWAY_MAX_PAYLOAD)

struct gateway_rdma_backend {
    struct rdma_cs_context verbs;
    struct rdma_cs_metadata local;
    struct rdma_cs_metadata remote;
    enum rdma_cs_role role;
    /* 每批从本地表头准备数据，远端游标只在接收方核验整窗后才允许回到表头 */
    uint8_t *batch_buf;
    struct ibv_mr *batch_mr;
    size_t next_remote_slot;
    int connected;
    int batch_failed;
};

/* 批模式需要两端在 connect 前注册同样大小的记录表 */
int gateway_rdma_backend_create(struct gateway_rdma_backend *backend,
                                const struct rdma_cs_options *options,
                                enum rdma_cs_role role, uint32_t psn);
int gateway_rdma_backend_enable_batch(struct gateway_rdma_backend *backend);
int gateway_rdma_backend_connect(struct gateway_rdma_backend *backend,
                                 int control_fd);
int gateway_rdma_write_request(struct gateway_rdma_backend *backend,
                               const struct gateway_request *request,
                               const uint8_t *payload);
int gateway_rdma_write_batch(struct gateway_rdma_backend *backend, const struct gateway_request *requests,
                             const struct gateway_staging_slot *staging, size_t count);
int gateway_rdma_validate_remote(struct gateway_rdma_backend *backend,
                                 uint64_t expected_request_id,
                                 const uint8_t *expected_payload,
                                 size_t expected_payload_len);
int gateway_rdma_validate_remote_slot(struct gateway_rdma_backend *backend, size_t slot, uint64_t expected_request_id,
                                      const uint8_t *expected_payload, size_t expected_payload_len);
/* 销毁失败时保留仍被依赖的对象，调用方以返回值判断清理结果 */
int gateway_rdma_backend_destroy(struct gateway_rdma_backend *backend);

#endif
