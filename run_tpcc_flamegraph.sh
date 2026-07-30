#!/usr/bin/env bash
# 仅在 TPC-C 压测（benchmark）阶段对 rmdb 采样，生成 CPU 火焰图（跳过 LOAD）。
#
# 用法:
#   ./run_tpcc_flamegraph.sh              # 复用已有库，-t 4 -n 100
#   ./run_tpcc_flamegraph.sh --fresh       # 先干净 init 再压测采样
#   ./run_tpcc_flamegraph.sh -t 4 -n 50
#   ./run_tpcc_flamegraph.sh --freq 99
#
# 输出:
#   tpcc_bench_run/flame/perf.data
#   tpcc_bench_run/flame/tpcc_bench.svg
#   tpcc_bench_run/flame/tpcc_bench.folded
#
set -euo pipefail

ROOT="$(cd "$(dirname "$0")" && pwd)"
RMDB_ROOT="${RMDB_ROOT:-$ROOT}"
TESTER_ROOT="${TESTER_ROOT:-$(cd "$ROOT/.." && pwd)/TPCC-Tester}"
RMDB_BIN="${RMDB_BIN:-$RMDB_ROOT/build/bin/rmdb}"
TESTER_BIN="${TESTER_BIN:-$TESTER_ROOT/target/release/tpcc-tester}"
FLAME_ROOT="${FLAME_ROOT:-$(cd "$ROOT/.." && pwd)/FlameGraph}"

HOST="${HOST:-127.0.0.1}"
PORT="${PORT:-8765}"
SCALE=1
THREADS=4
TXNS=100
FREQ=99
DB_NAME="tpcc_bench"
WORK_DIR="$ROOT/tpcc_bench_run"
FRESH=0
CALL_GRAPH="dwarf" # dwarf | fp

usage() {
  cat <<EOF
用法: $0 [选项]

只对 benchmark 阶段采样（不采样 LOAD/init）。

  -t, --threads N       默认 4
  -n, --transactions N  默认 100
  -s, --scale N         默认 1
  --freq HZ             perf 采样频率，默认 99
  --fresh               压测前删库并完整 init（不采样 init）
  --fp                  用 frame-pointer 调用栈（默认 dwarf）
  -h, --help
EOF
}

while [[ $# -gt 0 ]]; do
  case "$1" in
    -t|--threads) THREADS="$2"; shift 2 ;;
    -n|--transactions) TXNS="$2"; shift 2 ;;
    -s|--scale) SCALE="$2"; shift 2 ;;
    --freq) FREQ="$2"; shift 2 ;;
    --fresh) FRESH=1; shift ;;
    --fp) CALL_GRAPH="fp"; shift ;;
    -h|--help) usage; exit 0 ;;
    *) echo "未知参数: $1"; usage; exit 1 ;;
  esac
done

CSV_DIR="$WORK_DIR/csv_s${SCALE}"
LOG_DIR="$WORK_DIR/logs"
FLAME_DIR="$WORK_DIR/flame"
RMDB_PID=""
PERF_PID=""

die() { echo "ERROR: $*" >&2; exit 1; }

cleanup() {
  if [[ -n "${PERF_PID}" ]] && kill -0 "$PERF_PID" 2>/dev/null; then
    kill -INT "$PERF_PID" 2>/dev/null || true
    wait "$PERF_PID" 2>/dev/null || true
  fi
  if [[ -n "${RMDB_PID}" ]] && kill -0 "$RMDB_PID" 2>/dev/null; then
    echo "[cleanup] 停止 rmdb pid=$RMDB_PID"
    kill -INT "$RMDB_PID" 2>/dev/null || true
    wait "$RMDB_PID" 2>/dev/null || true
  fi
  if command -v fuser >/dev/null 2>&1; then
    fuser -k -INT "${PORT}/tcp" 2>/dev/null || true
  fi
}
trap cleanup EXIT

port_open() { (echo >/dev/tcp/"$HOST"/"$PORT") >/dev/null 2>&1; }

wait_port() {
  local i
  for i in $(seq 1 80); do
    if port_open; then
      echo "[rmdb] 端口 $HOST:$PORT 就绪"
      return 0
    fi
    if [[ -n "$RMDB_PID" ]] && ! kill -0 "$RMDB_PID" 2>/dev/null; then
      tail -40 "$LOG_DIR/rmdb.log" 2>/dev/null || true
      die "rmdb 已退出，见 $LOG_DIR/rmdb.log"
    fi
    sleep 0.25
  done
  die "等待端口超时"
}

command -v perf >/dev/null || die "需要 perf（已装 /usr/local/bin/perf 亦可）"
[[ -x "$RMDB_BIN" ]] || die "找不到 rmdb: $RMDB_BIN"
[[ -x "$TESTER_BIN" ]] || die "找不到 tpcc-tester: $TESTER_BIN"
[[ -x "$FLAME_ROOT/stackcollapse-perf.pl" ]] || die "找不到 FlameGraph: $FLAME_ROOT"
[[ -x "$FLAME_ROOT/flamegraph.pl" ]] || die "找不到 flamegraph.pl: $FLAME_ROOT"

# 尽量允许采样（WSL 可能只读，失败也继续）
if [[ -w /proc/sys/kernel/perf_event_paranoid ]]; then
  echo 1 > /proc/sys/kernel/perf_event_paranoid 2>/dev/null || true
fi

if [[ "$FRESH" -eq 1 ]]; then
  echo "[fresh] 清理 $WORK_DIR"
  cleanup
  rm -rf "$WORK_DIR"
fi

mkdir -p "$WORK_DIR" "$CSV_DIR" "$LOG_DIR" "$FLAME_DIR"

if port_open; then
  echo "[rmdb] 释放端口 $PORT"
  fuser -k -INT "${PORT}/tcp" 2>/dev/null || true
  sleep 0.5
fi

if [[ "$FRESH" -eq 1 ]]; then
  rm -rf "$WORK_DIR/$DB_NAME"
fi

if [[ ! -d "$WORK_DIR/$DB_NAME" ]]; then
  echo "[init] 库不存在，先做一次 init（不采样）..."
  (
    cd "$WORK_DIR"
    exec "$RMDB_BIN" "$DB_NAME"
  ) >"$LOG_DIR/rmdb.log" 2>&1 &
  RMDB_PID=$!
  wait_port
  (cd "$TESTER_ROOT" && "$TESTER_BIN" --init --csv-path "$CSV_DIR" -s "$SCALE" \
    --host "$HOST" --port "$PORT") 2>&1 | tee "$LOG_DIR/init.log"
  kill -INT "$RMDB_PID" 2>/dev/null || true
  wait "$RMDB_PID" 2>/dev/null || true
  RMDB_PID=""
  sleep 0.5
fi

echo "========================================"
echo "  TPC-C 压测火焰图（仅 benchmark）"
echo "  threads=$THREADS  txns=$TXNS  freq=$FREQ  call-graph=$CALL_GRAPH"
echo "========================================"

(
  cd "$WORK_DIR"
  exec "$RMDB_BIN" "$DB_NAME"
) >"$LOG_DIR/rmdb.log" 2>&1 &
RMDB_PID=$!
echo "[rmdb] pid=$RMDB_PID"
wait_port

PERF_DATA="$FLAME_DIR/perf.data"
rm -f "$PERF_DATA"

CG_ARGS=()
if [[ "$CALL_GRAPH" == "dwarf" ]]; then
  CG_ARGS=(--call-graph dwarf,65528)
else
  CG_ARGS=(-g)
fi

echo "[perf] 开始采样 rmdb pid=$RMDB_PID ..."
# 只 attach rmdb（含其线程），无 command；压测结束后 SIGINT 结束采样
# shellcheck disable=SC2086
perf record -F "$FREQ" "${CG_ARGS[@]}" --pid "$RMDB_PID" -o "$PERF_DATA" \
  >"$FLAME_DIR/perf_record.log" 2>&1 &
PERF_PID=$!
sleep 0.5
if ! kill -0 "$PERF_PID" 2>/dev/null; then
  cat "$FLAME_DIR/perf_record.log" 2>/dev/null || true
  die "perf record 启动失败，见 $FLAME_DIR/perf_record.log"
fi

echo "[bench] 压测开始（采样中）..."
set +e
(cd "$TESTER_ROOT" && "$TESTER_BIN" --benchmark \
  --threads "$THREADS" \
  --transactions "$TXNS" \
  -s "$SCALE" \
  --host "$HOST" --port "$PORT") 2>&1 | tr -d '\000' | tee "$LOG_DIR/benchmark.log"
BENCH_RC=${PIPESTATUS[0]}
set -e

echo "[perf] 停止采样..."
kill -INT "$PERF_PID" 2>/dev/null || true
wait "$PERF_PID" 2>/dev/null || true
PERF_PID=""

if [[ ! -s "$PERF_DATA" ]]; then
  cat "$FLAME_DIR/perf_record.log" 2>/dev/null || true
  die "perf.data 为空，采样失败"
fi

echo "[flame] 生成折叠栈与 SVG..."
FOLDED="$FLAME_DIR/tpcc_bench.folded"
SVG="$FLAME_DIR/tpcc_bench.svg"

# 过滤掉 idle / 纯内核噪声一点可选；这里保留 rmdb 用户态为主
perf script -i "$PERF_DATA" --no-inline 2>"$FLAME_DIR/perf_script.err" \
  | "$FLAME_ROOT/stackcollapse-perf.pl" \
  >"$FOLDED" || true

if [[ ! -s "$FOLDED" ]]; then
  echo "[flame] --no-inline 失败，重试默认 perf script..."
  perf script -i "$PERF_DATA" 2>"$FLAME_DIR/perf_script.err" \
    | "$FLAME_ROOT/stackcollapse-perf.pl" \
    >"$FOLDED"
fi

[[ -s "$FOLDED" ]] || die "folded 为空，看 $FLAME_DIR/perf_script.err"

"$FLAME_ROOT/flamegraph.pl" \
  --title "rmdb TPC-C bench t=${THREADS} n=${TXNS} (query phase only)" \
  --subtitle "scale=${SCALE} freq=${FREQ}Hz call-graph=${CALL_GRAPH}" \
  --width 1600 \
  "$FOLDED" >"$SVG"

echo ""
echo "========================================"
echo "  火焰图已生成"
echo "  SVG:    $SVG"
echo "  folded: $FOLDED"
echo "  perf:   $PERF_DATA"
echo "========================================"
echo "如何看: 浏览器打开 SVG；横轴=时间占比，纵轴=调用栈；点击框可 zoom。"
echo ""
# 打印一点 top 栈摘要，方便终端扫一眼
echo "--- 采样占比 Top 25（按叶子合并前的折叠行）---"
sort -t' ' -k2 -nr "$FOLDED" | head -25 || true
echo ""
grep -E 'tpmC:|Throughput:|Successful:|Failed' "$LOG_DIR/benchmark.log" 2>/dev/null || true

if [[ "$BENCH_RC" -ne 0 ]]; then
  echo "WARN: benchmark 退出码 $BENCH_RC（火焰图仍已写出）"
fi
