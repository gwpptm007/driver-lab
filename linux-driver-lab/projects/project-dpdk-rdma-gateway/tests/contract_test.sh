#!/usr/bin/env bash
set -euo pipefail

PROJECT_ROOT=$(cd "$(dirname "$0")/.." && pwd)
cd "${PROJECT_ROOT}"

# 只构建本测试，保留并行运行的 worker 和 RXE 测试所用的程序与日志
make
./build/gateway-contract-test | tee tests/contract_test.log

grep -q 'GATEWAY_CONTRACT_LAYOUT_PASS' tests/contract_test.log
grep -q 'GATEWAY_WIRE_ROUNDTRIP_PASS' tests/contract_test.log
grep -q 'GATEWAY_WIRE_BOUNDARY_PASS cases=6' tests/contract_test.log
grep -q 'GATEWAY_WIRE_PAYLOAD_LENGTH_PASS high_bits=rejected' tests/contract_test.log
grep -q 'GATEWAY_RING_SPSC_PASS requests=256 full_empty_wrap=pass' tests/contract_test.log
grep -q 'GATEWAY_SLOT_LIFECYCLE_PASS stale_completion=blocked generation=2' tests/contract_test.log
grep -q 'DPDK_RDMA_GATEWAY_PHASE1_CONTRACT_PASS' tests/contract_test.log

echo 'PASS: DPDK-RDMA gateway Phase 1 contract and lifecycle'
echo 'script_summary name=contract_test status=pass'
