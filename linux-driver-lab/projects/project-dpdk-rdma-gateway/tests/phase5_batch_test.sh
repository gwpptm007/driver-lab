#!/usr/bin/env bash
set -euo pipefail

source "$(dirname "$0")/phase4_e2e_test.sh"
gateway_check_rdma_env
pcap=tests/runtime/gateway_phase5.pcap
corrupt_pcap=tests/runtime/gateway_phase5_corrupt.pcap
python3 tools/gen_gateway_pcap.py "${pcap}" 64
make integrated

# 同一份 48 条请求，预填队列后实测单发、完整批和最后一个不足上限的批次
run_e2e_case phase5_single "${pcap}" --batch-size 1 --prefill
assert_e2e_delivery
grep -Fx 'GATEWAY_E2E_BATCH_RESULT limit=1 batches=48 max=1 last=1 prefill=1' "${CLIENT_LOG}"

run_e2e_case phase5_batch "${pcap}" --batch-size 7 --prefill
assert_e2e_delivery
grep -Fx 'GATEWAY_E2E_BATCH_RESULT limit=7 batches=7 max=7 last=6 prefill=1' "${CLIENT_LOG}"

# 只改第二条载荷的最后一个填充字节，两端仍能完成 WRITE，服务端必须拒绝给出业务确认
python3 - "${pcap}" "${corrupt_pcap}" <<'PY'
from pathlib import Path
import sys

original = Path(sys.argv[1]).read_bytes()
payload = b"GATEWAY_UDP_0001".ljust(32, b".")
if original.count(payload) != 1:
    raise SystemExit("expected exactly one record for packet 0001")
Path(sys.argv[2]).write_bytes(original.replace(payload, payload[:-1] + b"!"))
PY
run_e2e_case phase5_corrupt "${corrupt_pcap}" --batch-size 7 --prefill
if ((client_rc != 1 || server_rc != 1)); then
  cat "${SERVER_LOG}" "${CLIENT_LOG}" >&2
  exit 1
fi
grep -Fxq 'GATEWAY_E2E_REMOTE_RECORD_REJECT slot=1 expected_id=2' "${SERVER_LOG}"
grep -Fxq 'GATEWAY_E2E_BATCH_RESULT limit=7 batches=7 max=7 last=6 prefill=1' "${CLIENT_LOG}"
grep -Fxq 'GATEWAY_E2E_REMOTE_ACK_MISSING' "${CLIENT_LOG}"
grep -Fxq 'cleanup=complete role=e2e_server result=fail' "${SERVER_LOG}"
grep -Fxq 'cleanup=complete role=e2e_client result=fail' "${CLIENT_LOG}"
if grep -Fq 'GATEWAY_E2E_REMOTE_RECORDS_PASS' "${SERVER_LOG}" || grep -Fq 'DPDK_RDMA_GATEWAY_PHASE4_E2E_PASS' "${CLIENT_LOG}"; then
  exit 1
fi

echo 'GATEWAY_E2E_CORRUPT_RECORD_REJECT_PASS slot=1 expected_id=2'
echo 'DPDK_RDMA_GATEWAY_PHASE5_BATCH_PASS'
echo 'script_summary name=phase5_batch_test status=pass'
