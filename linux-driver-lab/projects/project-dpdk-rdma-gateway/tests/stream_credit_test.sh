#!/usr/bin/env bash
set -euo pipefail

source "$(dirname "$0")/phase4_e2e_test.sh"
gateway_check_rdma_env
make integrated

assert_released_windows() {
  local records=$1 first end
  local windows=$(((records + 63) / 64))
  [[ $(grep -c '^GATEWAY_STREAM_WINDOW_VALIDATED ' "${SERVER_LOG}") -eq ${windows} ]]
  for ((first = 1; first <= records; first += 64)); do
    end=$((first + 63))
    if ((end > records)); then end=${records}; fi
    grep -Fxq "GATEWAY_STREAM_WINDOW_VALIDATED first=${first} end=${end} records=$((end - first + 1))" "${SERVER_LOG}"
  done
}

assert_stream_delivery() {
  local packets=$1 records=$2 delay_ms=$3
  local windows=$(((records + 63) / 64)) min_wait_ns=$((delay_ms * 1000000))
  local waits=$((windows - 1)) payload_bytes=$((records * 32)) write_bytes=$((records * 72))
  local result elapsed

  if ((client_rc != 0 || server_rc != 0)); then
    cat "${SERVER_LOG}" "${CLIENT_LOG}" >&2
    return 1
  fi
  grep -Eq "^GATEWAY_E2E_INGRESS_RESULT rx=${packets} udp=${records} unsupported=$((packets - records)) staged=${records} " "${CLIENT_LOG}"
  grep -Fxq "GATEWAY_E2E_RDMA_RESULT dequeued=${records} completed=${records} payload_bytes=${payload_bytes} write_bytes=${write_bytes} errors=0 active_slots=0" "${CLIENT_LOG}"
  grep -Fxq "GATEWAY_E2E_REMOTE_RECORDS_PASS records=${records} first=1 last=${records} payload_bytes=${payload_bytes} write_bytes=${write_bytes}" "${SERVER_LOG}"
  grep -Fxq "GATEWAY_STREAM_SERVER_RESULT requests=${records} windows=${windows} delay_ms=${delay_ms}" "${SERVER_LOG}"
  grep -Fxq "GATEWAY_E2E_REMOTE_ACK requests=${records}" "${CLIENT_LOG}"
  grep -Fxq 'cleanup=complete role=e2e_server result=pass' "${SERVER_LOG}"
  grep -Fxq 'cleanup=complete role=e2e_client result=pass' "${CLIENT_LOG}"
  assert_released_windows "${records}"

  # 核对的是未归还的远端槽位，WRITE 完成数记录在上一行独立的 RDMA 统计里
  result="GATEWAY_E2E_STREAM_RESULT records=${records} windows=${windows} credit_waits=${waits} resumed=${waits} max_outstanding=64 outstanding=0"
  elapsed=$(sed -nE "s/^${result} credit_wait_ns=([0-9]+)$/\\1/p" "${CLIENT_LOG}")
  if ! [[ "${elapsed}" =~ ^[0-9]+$ ]] || ((elapsed < min_wait_ns)); then
    cat "${CLIENT_LOG}" >&2
    return 1
  fi
  printf '%s credit_wait_ns=%s\n' "${result}" "${elapsed}"
}

short_tail=tests/runtime/gateway_stream_short_tail.pcap
full_tail=tests/runtime/gateway_stream_full_tail.pcap
corrupt=tests/runtime/gateway_stream_corrupt.pcap
python3 tools/gen_gateway_pcap.py "${short_tail}" 188
python3 tools/gen_gateway_pcap.py "${full_tail}" 256

# 前两个窗口各 64 条，接收方每次延迟 50 ms 后归还，最后 13 条也必须核验并归还
GATEWAY_CREDIT_DELAY_MS=50 run_e2e_case stream_slow "${short_tail}" 188 --batch-size 7
assert_stream_delivery 188 141 50

# 刚好写满第三个窗口再结束，无需第四批流量就能收回最后 64 个槽位
GATEWAY_CREDIT_DELAY_MS=0 run_e2e_case stream_full "${full_tail}" 256 --batch-size 7
assert_stream_delivery 256 192 0

# 第 130 条记录重用槽 1，对应输入帧 172，旧一轮的核验结果不能为这份新内容作证
corrupt_fixture_payload "${short_tail}" "${corrupt}" 172
GATEWAY_CREDIT_DELAY_MS=0 run_e2e_case stream_corrupt "${corrupt}" 188 --batch-size 7
if ((client_rc != 1 || server_rc != 1)); then
  cat "${SERVER_LOG}" "${CLIENT_LOG}" >&2
  exit 1
fi
grep -Fxq 'GATEWAY_E2E_REMOTE_RECORD_REJECT slot=1 expected_id=130' "${SERVER_LOG}"
assert_released_windows 128
grep -Fxq 'cleanup=complete role=e2e_server result=fail' "${SERVER_LOG}"
grep -Fxq 'cleanup=complete role=e2e_client result=fail' "${CLIENT_LOG}"
if grep -Fq 'GATEWAY_E2E_REMOTE_RECORDS_PASS' "${SERVER_LOG}" || grep -Fq 'GATEWAY_E2E_REMOTE_ACK requests=' "${CLIENT_LOG}"; then
  exit 1
fi
echo 'GATEWAY_STREAM_REUSED_SLOT_REJECT_PASS slot=1 expected_id=130'
echo 'DPDK_RDMA_GATEWAY_STREAM_CREDIT_PASS'
