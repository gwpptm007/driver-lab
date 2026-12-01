#include "gateway_stream.h"
#include "rdma_cs.h"

#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>

int gateway_stream_configure_socket(int fd)
{
    /* 每个窗口允许接收方主动放慢最多两秒，额外留足虚拟机调度和控制消息往返时间 */
    const struct timeval timeout = {.tv_sec = 10};

    if (setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) < 0 ||
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout)) < 0)
        return -errno;
    return 0;
}

static int format_value(char *line, size_t size, const char *kind, const char *field, uint64_t value)
{
    int length = snprintf(line, size, "%s %s=%" PRIu64 "\n", kind, field, value);
    return length < 0 || (size_t)length >= size ? -EMSGSIZE : 0;
}

int gateway_stream_send_value(int fd, const char *kind, const char *field, uint64_t value)
{
    char line[RDMA_CS_LINE_SIZE];
    int ret = format_value(line, sizeof(line), kind, field, value);

    if (ret != 0)
        return ret;
    return rdma_cs_send_line(fd, line) == 0 ? 0 : -EIO;
}

int gateway_stream_expect_value(int fd, const char *kind, const char *field, uint64_t value)
{
    char expected[RDMA_CS_LINE_SIZE];
    char received[RDMA_CS_LINE_SIZE];
    int ret = format_value(expected, sizeof(expected), kind, field, value);

    if (ret != 0)
        return ret;
    if (rdma_cs_recv_line(fd, received, sizeof(received)) != 0)
        return -EIO;
    return strcmp(received, expected) == 0 ? 0 : -EPROTO;
}

int gateway_stream_exchange(int fd, const char *request_kind, const char *reply_kind, const char *field, uint64_t value)
{
    int ret = gateway_stream_send_value(fd, request_kind, field, value);

    if (ret != 0)
        return ret;
    return gateway_stream_expect_value(fd, reply_kind, field, value);
}
