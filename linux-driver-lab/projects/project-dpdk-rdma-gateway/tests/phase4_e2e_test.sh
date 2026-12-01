#!/usr/bin/env bash
set -euo pipefail

PROJECT_ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
cd "${PROJECT_ROOT}"
mkdir -p tests/runtime

RDMA_DEVICE=${RDMA_DEVICE:-rxe0}
RDMA_GID_INDEX=${RDMA_GID_INDEX:-1}
RDMA_PORT=${RDMA_PORT:-18616}
source tests/rdma_test_env.sh

cleanup() {
  if [[ -n "${server_pid:-}" ]] && kill -0 "${server_pid}" 2>/dev/null; then
    kill "${server_pid}" 2>/dev/null || true
    wait "${server_pid}" 2>/dev/null || true
  fi
}
trap cleanup EXIT

# 保留包头和长度，只改指定 UDP 帧的最后一个填充字节，便于从服务端日志定位损坏记录
corrupt_fixture_payload() {
  python3 - "$@" <<'PY'
from pathlib import Path
import sys

source, output, frame_index = sys.argv[1:]
payload = f"GATEWAY_UDP_{int(frame_index):04d}".encode("ascii").ljust(32, b".")
original = Path(source).read_bytes()
if original.count(payload) != 1:
    raise SystemExit(f"expected exactly one matching payload for frame {frame_index}")
Path(output).write_bytes(original.replace(payload, payload[:-1] + b"!"))
PY
}

run_e2e_case() {
  local name=$1 pcap=$2 expected_packets=$3 i
  shift 3
  SERVER_LOG="tests/runtime/${name}_server.log"
  CLIENT_LOG="tests/runtime/${name}_client.log"
  client_rc=0
  server_rc=0

  # 在父进程先清空旧日志，避免重复运行时把上一次的监听标记误当成本次就绪
  : >"${SERVER_LOG}"
  timeout 30s ./build/gateway-integrated-server \
    --listen 127.0.0.1 --port "${RDMA_PORT}" --device "${RDMA_DEVICE}" \
    --ib-port 1 --gid-index "${RDMA_GID_INDEX}" >"${SERVER_LOG}" 2>&1 &
  server_pid=$!

  # 直接等进程报告 listen 成功，另开 TCP 探针会占去本次唯一的 accept
  for ((i = 0; i < 100; i++)); do
    grep -Fxq 'GATEWAY_E2E_LISTENING' "${SERVER_LOG}" && break
    kill -0 "${server_pid}" 2>/dev/null || break
    sleep 0.1
  done
  if ! grep -Fxq 'GATEWAY_E2E_LISTENING' "${SERVER_LOG}"; then
    cat "${SERVER_LOG}" >&2
    return 1
  fi

  timeout 30s ./build/gateway-integrated-client \
    -l "${GATEWAY_EAL_CORE:-0}" -n 4 --no-pci --no-huge \
    --file-prefix "dpdk_rdma_gateway_${name}_$$" --vdev "net_pcap0,rx_pcap=${pcap}" -- \
    --expected-packets "${expected_packets}" --server 127.0.0.1 --port "${RDMA_PORT}" \
    --device "${RDMA_DEVICE}" --ib-port 1 --gid-index "${RDMA_GID_INDEX}" "$@" \
    >"${CLIENT_LOG}" 2>&1 || client_rc=$?
  wait "${server_pid}" || server_rc=$?
  server_pid=
}

assert_e2e_delivery() {
  if ((client_rc != 0 || server_rc != 0)); then
    cat "${SERVER_LOG}" "${CLIENT_LOG}" >&2
    return 1
  fi
  grep -Fxq 'GATEWAY_E2E_SERVER_READY' "${SERVER_LOG}"
  grep -Fxq 'GATEWAY_E2E_REMOTE_RECORDS_PASS records=48 first=1 last=48 payload_bytes=1536 write_bytes=3456' "${SERVER_LOG}"
  grep -q 'GATEWAY_E2E_REMOTE_LAST_RECORD_PASS request_id=48 payload=GATEWAY_UDP_0062' "${SERVER_LOG}"
  grep -Fxq 'DPDK_RDMA_GATEWAY_PHASE4_SERVER_PASS' "${SERVER_LOG}"
  grep -Fxq 'cleanup=complete role=e2e_server result=pass' "${SERVER_LOG}"
  grep -Fxq 'GATEWAY_E2E_QP_RTS_PASS' "${CLIENT_LOG}"
  grep -Fxq 'GATEWAY_E2E_INGRESS_RESULT rx=64 udp=48 unsupported=16 staged=48 ring_full=0 slot_exhausted=0' "${CLIENT_LOG}"
  grep -Fxq 'GATEWAY_E2E_RDMA_RESULT dequeued=48 completed=48 payload_bytes=1536 write_bytes=3456 errors=0 active_slots=0' "${CLIENT_LOG}"
  grep -Fxq 'GATEWAY_E2E_REMOTE_ACK requests=48' "${CLIENT_LOG}"
  grep -Fxq 'DPDK_RDMA_GATEWAY_PHASE4_E2E_PASS' "${CLIENT_LOG}"
  grep -Fxq 'cleanup=complete role=e2e_client result=pass' "${CLIENT_LOG}"
}

if [[ "${BASH_SOURCE[0]}" == "$0" ]]; then
  gateway_check_rdma_env
  python3 tools/gen_gateway_pcap.py tests/runtime/gateway_phase4.pcap 64
  make integrated
  run_e2e_case phase4 tests/runtime/gateway_phase4.pcap 64
  assert_e2e_delivery
  echo 'DPDK_RDMA_GATEWAY_PHASE4_E2E_PASS'
  echo 'PASS: DPDK-RDMA gateway Phase 4 integrated pcap-to-RDMA path'
  echo 'script_summary name=phase4_e2e_test status=pass'
fi
