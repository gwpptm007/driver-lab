# Phase 1 只构建纯 C contract，自 Phase 2 起再分别链接 libdpdk 与 libibverbs。
CC ?= cc
CFLAGS ?= -O2 -g -std=c11 -Wall -Wextra -Werror
CPPFLAGS ?= -Iinclude
BUILD_DIR := build
TEST_BIN := $(BUILD_DIR)/gateway-contract-test
SRCS := src/gateway_contract.c tests/contract_test.c
DPDK_BIN := $(BUILD_DIR)/gateway-dpdk-ingress
DPDK_SRCS := app/gateway_dpdk_ingress.c src/gateway_ingress.c src/gateway_contract.c
DPDK_CFLAGS := $(shell pkg-config --cflags libdpdk 2>/dev/null)
DPDK_LIBS := $(shell pkg-config --libs libdpdk 2>/dev/null)
DPDK_APP_CFLAGS := $(filter-out -std=c11,$(CFLAGS)) -std=gnu11
RDMA_CS_DIR := ../../track-rdma-core/project-rdma-one-sided-kv
RDMA_CS_SRCS := $(RDMA_CS_DIR)/src/common.c \
	$(RDMA_CS_DIR)/src/control_plane.c $(RDMA_CS_DIR)/src/rdma_context.c
RDMA_CFLAGS := $(shell pkg-config --cflags libibverbs 2>/dev/null)
RDMA_LIBS := $(shell pkg-config --libs libibverbs 2>/dev/null)
RDMA_CPPFLAGS := $(CPPFLAGS) -I$(RDMA_CS_DIR)/include $(RDMA_CFLAGS)
RDMA_SERVER := $(BUILD_DIR)/gateway-rdma-server
RDMA_CLIENT := $(BUILD_DIR)/gateway-rdma-client
RDMA_COMMON := src/gateway_rdma_backend.c src/gateway_contract.c $(RDMA_CS_SRCS)
INTEGRATED_SERVER := $(BUILD_DIR)/gateway-integrated-server
INTEGRATED_CLIENT := $(BUILD_DIR)/gateway-integrated-client
INTEGRATED_COMMON := src/gateway_ingress.c src/gateway_rdma_worker.c \
	src/gateway_stream.c $(RDMA_COMMON)
RDMA_HEADERS := include/gateway_contract.h include/gateway_rdma_backend.h $(RDMA_CS_DIR)/include/rdma_cs.h
WORKER_HEADERS := include/gateway_ingress.h include/gateway_rdma_worker.h include/gateway_stream.h $(RDMA_HEADERS)
WORKER_STOP_TEST := $(BUILD_DIR)/gateway-worker-stop-test
BATCH_FAILURE_TEST := $(BUILD_DIR)/gateway-batch-failure-test
STREAM_PROTOCOL_TEST := $(BUILD_DIR)/gateway-stream-protocol-test
STREAM_CONTROL := src/gateway_stream.c $(RDMA_CS_DIR)/src/control_plane.c $(RDMA_CS_DIR)/src/common.c

.PHONY: all clean test dpdk test-phase2 rdma test-phase3 integrated test-worker test-phase4 test-phase5 test-stream test-all

all: $(TEST_BIN)

$(TEST_BIN): $(SRCS) include/gateway_contract.h
	mkdir -p $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(SRCS) -o $@

test:
	bash tests/contract_test.sh

dpdk: $(DPDK_BIN)

$(DPDK_BIN): $(DPDK_SRCS) include/gateway_ingress.h include/gateway_contract.h
	mkdir -p $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(DPDK_APP_CFLAGS) $(DPDK_CFLAGS) $(DPDK_SRCS) -o $@ $(DPDK_LIBS)

test-phase2:
	bash tests/phase2_ingress_test.sh

rdma: $(RDMA_SERVER) $(RDMA_CLIENT)

$(RDMA_SERVER): app/gateway_rdma_server.c $(RDMA_COMMON) $(RDMA_HEADERS)
	mkdir -p $(BUILD_DIR)
	$(CC) $(RDMA_CPPFLAGS) $(CFLAGS) app/gateway_rdma_server.c $(RDMA_COMMON) -o $@ $(if $(strip $(RDMA_LIBS)),$(RDMA_LIBS),-libverbs)

$(RDMA_CLIENT): app/gateway_rdma_client.c $(RDMA_COMMON) $(RDMA_HEADERS)
	mkdir -p $(BUILD_DIR)
	$(CC) $(RDMA_CPPFLAGS) $(CFLAGS) app/gateway_rdma_client.c $(RDMA_COMMON) -o $@ $(if $(strip $(RDMA_LIBS)),$(RDMA_LIBS),-libverbs)

test-phase3:
	bash tests/phase3_rdma_test.sh

integrated: $(INTEGRATED_SERVER) $(INTEGRATED_CLIENT)

$(INTEGRATED_SERVER): app/gateway_integrated_server.c src/gateway_stream.c $(RDMA_COMMON) include/gateway_stream.h $(RDMA_HEADERS)
	mkdir -p $(BUILD_DIR)
	$(CC) $(RDMA_CPPFLAGS) $(CFLAGS) $(filter %.c,$^) -o $@ $(if $(strip $(RDMA_LIBS)),$(RDMA_LIBS),-libverbs)

$(INTEGRATED_CLIENT): app/gateway_integrated_client.c $(INTEGRATED_COMMON) $(WORKER_HEADERS)
	mkdir -p $(BUILD_DIR)
	$(CC) $(RDMA_CPPFLAGS) $(DPDK_APP_CFLAGS) $(DPDK_CFLAGS) app/gateway_integrated_client.c $(INTEGRATED_COMMON) -o $@ $(DPDK_LIBS) $(if $(strip $(RDMA_LIBS)),$(RDMA_LIBS),-libverbs) -pthread

$(WORKER_STOP_TEST): src/gateway_contract.c src/gateway_rdma_worker.c tests/worker_stop_test.c $(STREAM_CONTROL) $(WORKER_HEADERS)
	mkdir -p $(BUILD_DIR)
	$(CC) $(RDMA_CPPFLAGS) $(DPDK_APP_CFLAGS) $(DPDK_CFLAGS) $(filter %.c,$^) -o $@ -Wl,--wrap=gateway_ring_dequeue

$(BATCH_FAILURE_TEST): tests/batch_failure_test.c src/gateway_rdma_worker.c src/gateway_stream.c $(RDMA_COMMON) $(WORKER_HEADERS)
	mkdir -p $(BUILD_DIR)
	$(CC) $(RDMA_CPPFLAGS) $(DPDK_APP_CFLAGS) $(DPDK_CFLAGS) $(filter %.c,$^) -o $@ $(if $(strip $(RDMA_LIBS)),$(RDMA_LIBS),-libverbs)

$(STREAM_PROTOCOL_TEST): tests/stream_protocol_test.c $(STREAM_CONTROL) include/gateway_stream.h $(RDMA_CS_DIR)/include/rdma_cs.h
	mkdir -p $(BUILD_DIR)
	$(CC) $(RDMA_CPPFLAGS) $(CFLAGS) $(filter %.c,$^) -o $@

test-worker: $(WORKER_STOP_TEST) $(BATCH_FAILURE_TEST) $(STREAM_PROTOCOL_TEST)
	./$(WORKER_STOP_TEST)
	./$(BATCH_FAILURE_TEST)
	./$(STREAM_PROTOCOL_TEST)

test-phase4:
	bash tests/phase4_e2e_test.sh

test-phase5:
	bash tests/phase5_batch_test.sh

test-stream:
	bash tests/stream_credit_test.sh

test-all: test test-worker test-phase2
	# 集成测试共用 RXE 设备和端口，依次启动两端进程
	$(MAKE) test-phase3
	$(MAKE) test-phase4
	$(MAKE) test-phase5
	$(MAKE) test-stream
	@echo DPDK_RDMA_GATEWAY_CURRENT_ENV_COMPLETE

clean:
	rm -rf $(BUILD_DIR) tests/contract_test.log tests/runtime
