#ifndef GATEWAY_STREAM_H
#define GATEWAY_STREAM_H

#include <stdint.h>

/* 对端退出或迟迟不归还窗口时，控制连接应能带着错误返回 */
int gateway_stream_configure_socket(int fd);

/* 双方按同一条累计序号对账，只有消息类型、字段和数值完全吻合才继续 */
int gateway_stream_send_value(int fd, const char *kind, const char *field, uint64_t value);
int gateway_stream_expect_value(int fd, const char *kind, const char *field, uint64_t value);
int gateway_stream_exchange(int fd, const char *request_kind, const char *reply_kind, const char *field, uint64_t value);

#endif
