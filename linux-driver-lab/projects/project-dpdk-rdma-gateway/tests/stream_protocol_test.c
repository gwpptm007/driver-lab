#include "gateway_stream.h"
#include "rdma_cs.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

/* 单独核对回执里的整条消息，复用生产控制连接的收发代码，不需要创建 RDMA 设备 */
static int test_credit(int client, int server, const char *reply, int expected_result)
{
    char window[RDMA_CS_LINE_SIZE];

    if (rdma_cs_send_line(server, reply) != 0 ||
        gateway_stream_exchange(client, "STREAM_WINDOW", "STREAM_CREDIT", "end", 128) != expected_result ||
        rdma_cs_recv_line(server, window, sizeof(window)) != 0 ||
        strcmp(window, "STREAM_WINDOW end=128\n") != 0) {
        fprintf(stderr, "unexpected exchange result for reply: %s", reply);
        return -1;
    }
    return 0;
}

static int timeout_is_set(int fd, int option)
{
    struct timeval value;
    socklen_t size = sizeof(value);

    return getsockopt(fd, SOL_SOCKET, option, &value, &size) == 0 && (value.tv_sec > 0 || value.tv_usec > 0);
}

static int test_control(int client, int server)
{
    if (gateway_stream_configure_socket(client) != 0 || gateway_stream_configure_socket(server) != 0 ||
        !timeout_is_set(client, SO_RCVTIMEO) || !timeout_is_set(client, SO_SNDTIMEO))
        return -1;

    /* 客户端等待第二窗归还时，前窗的重复回执和还没写过的将来序号都不能授权覆盖 */
    if (test_credit(client, server, "STREAM_CREDIT end=64\n", -EPROTO) != 0 ||
        test_credit(client, server, "STREAM_CREDIT end=192\n", -EPROTO) != 0 ||
        test_credit(client, server, "STREAM_READY end=128\n", -EPROTO) != 0 ||
        test_credit(client, server, "STREAM_CREDIT end=128 trailing\n", -EPROTO) != 0 ||
        test_credit(client, server, "STREAM_CREDIT end=128\n", 0) != 0)
        return -1;

    /* 假定前 128 条已经核完，剩余三条只允许公布到 131，旧窗口不能再次进入核验 */
    if (gateway_stream_send_value(client, "STREAM_WINDOW", "end", 128) != 0 ||
        gateway_stream_expect_value(server, "STREAM_WINDOW", "end", 131) != -EPROTO ||
        gateway_stream_send_value(client, "STREAM_WINDOW", "end", 131) != 0 ||
        gateway_stream_expect_value(server, "STREAM_WINDOW", "end", 131) != 0)
        return -1;

    /* 对端带着半行回执离开，未收齐的数据不能解释成一个完整确认 */
    if (rdma_cs_send_line(server, "STREAM_CREDIT end=131") != 0 || shutdown(server, SHUT_WR) != 0 ||
        gateway_stream_expect_value(client, "STREAM_CREDIT", "end", 131) != -EIO)
        return -1;
    return 0;
}

int main(void)
{
    int fds[2];

    if (socketpair(AF_UNIX, SOCK_STREAM, 0, fds) != 0)
        return 1;
    int ret = test_control(fds[0], fds[1]);
    close(fds[0]);
    close(fds[1]);
    if (ret != 0)
        return 1;
    puts("GATEWAY_STREAM_PROTOCOL_PASS stale=fenced future=fenced short_tail=accepted partial_reply=rejected");
    return 0;
}
