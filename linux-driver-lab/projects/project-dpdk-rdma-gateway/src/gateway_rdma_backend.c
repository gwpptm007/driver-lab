#define _POSIX_C_SOURCE 200809L
#include "gateway_rdma_backend.h"

#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

int gateway_rdma_backend_create(struct gateway_rdma_backend *backend,
                                const struct rdma_cs_options *options,
                                enum rdma_cs_role role, uint32_t psn)
{
    memset(backend, 0, sizeof(*backend));
    backend->role = role;
    if (rdma_cs_resources_create(&backend->verbs, options, psn) != 0)
        return -1;
    return rdma_cs_metadata_from_context(&backend->local, &backend->verbs,
                                         role);
}

int gateway_rdma_backend_enable_batch(struct gateway_rdma_backend *backend)
{
    size_t bytes = (size_t)GATEWAY_RDMA_REMOTE_SLOTS * GATEWAY_RDMA_RECORD_SIZE;
    int access = IBV_ACCESS_LOCAL_WRITE;

    if (backend == NULL || backend->verbs.pd == NULL || backend->connected || backend->batch_mr != NULL)
        return -EINVAL;
    if (backend->role == RDMA_CS_ROLE_SERVER)
        access |= IBV_ACCESS_REMOTE_WRITE;
    /* 原有 4 KiB 缓冲只够一条最大记录，批模式把整张表注册到同一个保护域 */
    backend->batch_buf = calloc(1, bytes);
    if (backend->batch_buf == NULL)
        return -ENOMEM;
    backend->batch_mr = ibv_reg_mr(backend->verbs.pd, backend->batch_buf, bytes, access);
    if (backend->batch_mr == NULL) {
        free(backend->batch_buf);
        backend->batch_buf = NULL;
        return -1;
    }
    backend->local.addr = (uintptr_t)backend->batch_buf;
    backend->local.rkey = backend->batch_mr->rkey;
    return 0;
}

static int match_control_line(int fd, const char *line)
{
    char peer_line[RDMA_CS_LINE_SIZE];

    if (rdma_cs_send_line(fd, line) != 0 || rdma_cs_recv_line(fd, peer_line, sizeof(peer_line)) != 0)
        return -EIO;
    return strcmp(line, peer_line) == 0 ? 0 : -EPROTO;
}

int gateway_rdma_backend_connect(struct gateway_rdma_backend *backend,
                                 int control_fd)
{
    int ret;

    if (backend->batch_mr != NULL) {
        char layout[RDMA_CS_LINE_SIZE];

        /* 先约定实际可写的槽数和步长，旧版单槽服务也能在建链前发现协议不同 */
        snprintf(layout, sizeof(layout), "GATEWAY_BATCH_V1 slots=%u stride=%u\n",
                 GATEWAY_RDMA_REMOTE_SLOTS, GATEWAY_RDMA_RECORD_SIZE);
        ret = match_control_line(control_fd, layout);
        if (ret != 0)
            return ret;
    }
    /* TCP 只传建链参数与内存授权，业务数据由后续的 WRITE 送到远端 */
    if (rdma_cs_exchange_metadata(control_fd, &backend->local,
                                  &backend->remote) != 0)
        return -1;
    if (backend->batch_mr != NULL) {
        size_t bytes = (size_t)GATEWAY_RDMA_REMOTE_SLOTS * GATEWAY_RDMA_RECORD_SIZE;
        const char *peer_role = backend->role == RDMA_CS_ROLE_CLIENT ? "server" : "client";

        if (strcmp(backend->remote.role, peer_role) != 0 || backend->remote.addr > UINT64_MAX - (bytes - 1))
            return -EPROTO;
    }
    if (rdma_cs_qp_to_rts(&backend->verbs, &backend->remote) != 0)
        return -1;
    if (backend->batch_mr != NULL) {
        /* 本端到 RTS 时对端可能还在配 QP，两侧就绪后才允许提交首批 */
        ret = match_control_line(control_fd, "GATEWAY_BATCH_READY\n");
        if (ret != 0)
            return ret;
    }
    backend->connected = 1;
    return 0;
}

/*
 * record 会复制到注册 MR，等 CQE 后才返回
 * 每次覆盖同一远端地址，只保留最后一条记录
 */
int gateway_rdma_write_request(struct gateway_rdma_backend *backend,
                               const struct gateway_request *request,
                               const uint8_t *payload)
{
    uint8_t record[GATEWAY_WIRE_HEADER_SIZE + GATEWAY_MAX_PAYLOAD];
    size_t record_len;

    if (!backend->connected || backend->batch_mr != NULL || payload == NULL || gateway_request_validate(request) != 0)
        return -EINVAL;
    record_len = GATEWAY_WIRE_HEADER_SIZE + request->payload_len;
    if (record_len > RDMA_CS_BUFFER_SIZE)
        return -EMSGSIZE;
    if (gateway_wire_encode(request, record, sizeof(record)) != 0)
        return -EINVAL;
    memcpy(record + GATEWAY_WIRE_HEADER_SIZE, payload, request->payload_len);

    /* 单条教学路径仍使用原本的发送缓冲，每次 WRITE 都请求完成通知 */
    if (rdma_cs_post_write_at(&backend->verbs, record, record_len,
                              backend->remote.addr, backend->remote.rkey,
                              request->request_id) != 0)
        return -1;
    /* WRITE 完成不等于远端应用已消费或持久化 */
    return rdma_cs_poll_success(&backend->verbs, "gateway_rdma_write_cqe");
}

static int poll_batch_tail(struct ibv_cq *cq, uint64_t tail_id)
{
    struct timespec start, now;
    struct ibv_wc wc;

    if (clock_gettime(CLOCK_MONOTONIC, &start) != 0)
        return -errno;
    for (;;) {
        int count = ibv_poll_cq(cq, 1, &wc);

        if (count < 0)
            return -EIO;
        if (count == 1)
            break;
        if (clock_gettime(CLOCK_MONOTONIC, &now) != 0)
            return -errno;
        int64_t elapsed_ns = (int64_t)(now.tv_sec - start.tv_sec) * 1000000000 + now.tv_nsec - start.tv_nsec;
        if (elapsed_ns >= (int64_t)RDMA_CS_CQ_TIMEOUT_MS * 1000000)
            return -ETIMEDOUT;
    }
    /* 即使普通项没要通知，出错时也可能先收到它的 CQE，不能据此回收整批 */
    if (wc.status != IBV_WC_SUCCESS) {
        fprintf(stderr, "gateway batch CQE wr_id=%" PRIu64 " status=%s vendor_err=%u\n",
                wc.wr_id, ibv_wc_status_str(wc.status), wc.vendor_err);
        return -EIO;
    }
    return wc.wr_id == tail_id && wc.opcode == IBV_WC_RDMA_WRITE ? 0 : -EPROTO;
}

int gateway_rdma_write_batch(struct gateway_rdma_backend *backend, const struct gateway_request *requests,
                             const struct gateway_staging_slot *staging, size_t count)
{
    struct ibv_send_wr writes[GATEWAY_RDMA_BATCH_MAX] = {0};
    struct ibv_sge segments[GATEWAY_RDMA_BATCH_MAX] = {0};
    struct ibv_send_wr *bad = NULL;
    int ret;

    if (backend == NULL || !backend->connected || backend->batch_mr == NULL || backend->role != RDMA_CS_ROLE_CLIENT ||
        requests == NULL || staging == NULL || count == 0 || count > GATEWAY_RDMA_BATCH_MAX)
        return -EINVAL;
    if (backend->batch_failed)
        return -EIO;
    if (backend->next_remote_slot > GATEWAY_RDMA_REMOTE_SLOTS - count)
        return -ENOSPC;

    for (size_t i = 0; i < count; i++) {
        const struct gateway_request *request = &requests[i];
        uint8_t *record = backend->batch_buf + i * GATEWAY_RDMA_RECORD_SIZE;

        /* 每个 WR 都读自己的注册缓冲，组链期间改写下一条不会破坏前一条 */
        ret = gateway_wire_encode(request, record, GATEWAY_RDMA_RECORD_SIZE);
        if (ret != 0)
            return ret;
        memcpy(record + GATEWAY_WIRE_HEADER_SIZE, staging[request->slot_id].payload, request->payload_len);
        segments[i].addr = (uintptr_t)record;
        segments[i].length = GATEWAY_WIRE_HEADER_SIZE + request->payload_len;
        segments[i].lkey = backend->batch_mr->lkey;
        writes[i].wr_id = request->request_id;
        writes[i].opcode = IBV_WR_RDMA_WRITE;
        writes[i].sg_list = &segments[i];
        writes[i].num_sge = 1;
        writes[i].wr.rdma.remote_addr = backend->remote.addr + (backend->next_remote_slot + i) * GATEWAY_RDMA_RECORD_SIZE;
        writes[i].wr.rdma.rkey = backend->remote.rkey;
        if (i + 1 < count)
            writes[i].next = &writes[i + 1];
    }

    /* 同一 RC 发送队列按顺序完成，只有尾项申请 CQE，一次轮询就能确认整个前缀 */
    writes[count - 1].send_flags = IBV_SEND_SIGNALED;
    ret = ibv_post_send(backend->verbs.qp, writes, &bad);
    if (ret != 0) {
        /* 一部分 WR 可能已被网卡接收，保留缓冲到 QP 销毁，避免覆盖或重发 */
        backend->batch_failed = 1;
        fprintf(stderr, "gateway batch post failed rc=%d first_bad_wr=%" PRIu64 "\n", ret, bad ? bad->wr_id : 0);
        return -EIO;
    }
    ret = poll_batch_tail(backend->verbs.cq, writes[count - 1].wr_id);
    if (ret != 0) {
        backend->batch_failed = 1;
        return ret;
    }
    backend->next_remote_slot += count;
    return 0;
}

static int validate_record(const uint8_t *record, size_t size, uint64_t expected_request_id,
                           const uint8_t *expected_payload, size_t expected_payload_len)
{
    struct gateway_request decoded;

    if (expected_payload == NULL || gateway_wire_decode(record, size, &decoded) != 0)
        return -EINVAL;
    if (decoded.request_id != expected_request_id ||
        decoded.payload_len != expected_payload_len ||
        memcmp(record + GATEWAY_WIRE_HEADER_SIZE, expected_payload,
               expected_payload_len) != 0)
        return -EPROTO;
    return 0;
}

int gateway_rdma_validate_remote(struct gateway_rdma_backend *backend, uint64_t expected_request_id,
                                 const uint8_t *expected_payload, size_t expected_payload_len)
{
    if (backend == NULL || backend->batch_mr != NULL)
        return -EINVAL;
    return validate_record((const uint8_t *)backend->verbs.buf, RDMA_CS_BUFFER_SIZE, expected_request_id,
                           expected_payload, expected_payload_len);
}

int gateway_rdma_validate_remote_slot(struct gateway_rdma_backend *backend, size_t slot, uint64_t expected_request_id,
                                      const uint8_t *expected_payload, size_t expected_payload_len)
{
    if (backend == NULL || backend->batch_mr == NULL || backend->role != RDMA_CS_ROLE_SERVER ||
        slot >= GATEWAY_RDMA_REMOTE_SLOTS)
        return -EINVAL;
    return validate_record(backend->batch_buf + slot * GATEWAY_RDMA_RECORD_SIZE, GATEWAY_RDMA_RECORD_SIZE,
                           expected_request_id, expected_payload, expected_payload_len);
}

static int destroy_failed(const char *resource, int error)
{
    fprintf(stderr, "gateway cleanup failed resource=%s rc=%d\n", resource, error);
    return error > 0 ? -error : error;
}

int gateway_rdma_backend_destroy(struct gateway_rdma_backend *backend)
{
    struct rdma_cs_context *verbs = &backend->verbs;
    int ret;

    /* 即使拆除失败，也要拒绝后续 WRITE，先停 QP 再归还它可能仍在读取的内存 */
    backend->connected = 0;
    if (backend->batch_mr != NULL) {
        if (verbs->qp != NULL && (ret = ibv_destroy_qp(verbs->qp)) != 0)
            return destroy_failed("qp", ret);
        verbs->qp = NULL;
        if ((ret = ibv_dereg_mr(backend->batch_mr)) != 0)
            return destroy_failed("batch_mr", ret);
        backend->batch_mr = NULL;
        free(backend->batch_buf);
        backend->batch_buf = NULL;
    }
    rdma_cs_resources_destroy(verbs);
    return 0;
}
