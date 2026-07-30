#!/usr/bin/env bash
# 一键用民间 TPCC-Tester 测本仓库 rmdb 的 tpmC / TPS
#
# 默认布局:
#   NTMP/rmdb2025/run_tpcc_tpmc.sh   <-- 本脚本（仓库根）
#   NTMP/rmdb2025/build/bin/rmdb
#   NTMP/TPCC-Tester/                <-- 与 rmdb2025 同级
#
# 用法:
#   # 第一次（建库 + LOAD + check + 压测）
#   ./run_tpcc_tpmc.sh --fresh
#
#   # 之后日常只压测（默认 threads=4, txn=100, scale=1）
#   ./run_tpcc_tpmc.sh --no-init
#
#   ./run_tpcc_tpmc.sh -t 1 --no-init
#   ./run_tpcc_tpmc.sh --check-only --no-init
#
set -euo pipefail

ROOT="$(cd "$(dirname "$0")" && pwd)"
RMDB_ROOT="${RMDB_ROOT:-$ROOT}"
# Tester 默认在 rmdb2025 的上一级同级目录
TESTER_ROOT="${TESTER_ROOT:-$(cd "$ROOT/.." && pwd)/TPCC-Tester}"
RMDB_BIN="${RMDB_BIN:-$RMDB_ROOT/build/bin/rmdb}"
TESTER_BIN="${TESTER_BIN:-$TESTER_ROOT/target/release/tpcc-tester}"

HOST="${HOST:-127.0.0.1}"
PORT="${PORT:-8765}"
SCALE=1
THREADS=4
TXNS=100
DB_NAME="tpcc_bench"
WORK_DIR="$ROOT/tpcc_bench_run"
CSV_DIR=""
DO_INIT=1
DO_CHECK=1
DO_BENCH=1
FRESH=0
SKIP_BUILD=0

usage() {
  cat <<EOF
用法: $0 [选项]

建议流程:
  第一次:  ./run_tpcc_tpmc.sh --fresh
  之后:    ./run_tpcc_tpmc.sh --no-init

选项:
  -s, --scale N         warehouse / scale factor (默认: 1)
  -t, --threads N       并发线程数 (默认: 4)
  -n, --transactions N  每线程事务数 (默认: 100)
  --db NAME             rmdb 数据库名 (默认: tpcc_bench)
  --work DIR            工作目录 (默认: <rmdb2025>/tpcc_bench_run)
  --host HOST           (默认: 127.0.0.1)
  --port PORT           (默认: 8765)
  --no-init             跳过建表/LOAD（日常压测用这个）
  --no-check            跳过一致性检查
  --check-only          只检查，不压测
  --fresh               删除旧库与工作目录后全量重跑（含 init）
  --skip-build          不尝试 cargo build / cmake
  -h, --help            帮助

环境变量: RMDB_ROOT TESTER_ROOT RMDB_BIN TESTER_BIN HOST PORT

说明:
  tpmC ≈ (成功 NewOrder 数) * 60 / 总秒数
  事务数 N 变大主要让结果更稳、耗时更长；稳态下 tpmC 应接近，
  但数据膨胀、缓存变热/变冷、冲突变多都会让数字有偏移。对比请固定 N。
EOF
}

while [[ $# -gt 0 ]]; do
  case "$1" in
    -s|--scale) SCALE="$2"; shift 2 ;;
    -t|--threads) THREADS="$2"; shift 2 ;;
    -n|--transactions) TXNS="$2"; shift 2 ;;
    --db) DB_NAME="$2"; shift 2 ;;
    --work) WORK_DIR="$2"; shift 2 ;;
    --host) HOST="$2"; shift 2 ;;
    --port) PORT="$2"; shift 2 ;;
    --no-init) DO_INIT=0; shift ;;
    --no-check) DO_CHECK=0; shift ;;
    --check-only) DO_BENCH=0; DO_CHECK=1; shift ;;
    --fresh) FRESH=1; DO_INIT=1; shift ;;
    --skip-build) SKIP_BUILD=1; shift ;;
    -h|--help) usage; exit 0 ;;
    *) echo "未知参数: $1"; usage; exit 1 ;;
  esac
done

CSV_DIR="${CSV_DIR:-$WORK_DIR/csv_s${SCALE}}"
LOG_DIR="$WORK_DIR/logs"
RMDB_PID=""

cleanup() {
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

die() { echo "ERROR: $*" >&2; exit 1; }
need_file() { [[ -f "$1" ]] || die "找不到: $1"; }
need_dir()  { [[ -d "$1" ]] || die "找不到目录: $1"; }

port_open() {
  (echo >/dev/tcp/"$HOST"/"$PORT") >/dev/null 2>&1
}

wait_port() {
  local i
  for i in $(seq 1 80); do
    if port_open; then
      echo "[rmdb] 端口 $HOST:$PORT 就绪"
      return 0
    fi
    if [[ -n "$RMDB_PID" ]] && ! kill -0 "$RMDB_PID" 2>/dev/null; then
      echo "----- rmdb 日志尾部 -----"
      tail -40 "$LOG_DIR/rmdb.log" 2>/dev/null || true
      die "rmdb 进程已退出，见 $LOG_DIR/rmdb.log"
    fi
    sleep 0.25
  done
  die "等待 rmdb 监听 $PORT 超时"
}

echo "========================================"
echo "  RMDB TPC-C tpmC 一键测试"
echo "========================================"
echo "  rmdb:    $RMDB_BIN"
echo "  tester:  $TESTER_BIN"
echo "  scale:   $SCALE"
echo "  threads: $THREADS"
echo "  txns:    $TXNS / thread"
echo "  db:      $DB_NAME"
echo "  work:    $WORK_DIR"
echo "  init:    $DO_INIT   check: $DO_CHECK   bench: $DO_BENCH"
echo "========================================"

need_dir "$RMDB_ROOT"
need_dir "$TESTER_ROOT"

if [[ "$FRESH" -eq 1 ]]; then
  echo "[fresh] 清理 $WORK_DIR"
  cleanup
  rm -rf "$WORK_DIR"
fi

mkdir -p "$WORK_DIR" "$CSV_DIR" "$LOG_DIR"

if [[ "$SKIP_BUILD" -eq 0 ]]; then
  if [[ ! -x "$TESTER_BIN" ]]; then
    echo "[build] 编译 TPCC-Tester ..."
    # shellcheck source=/dev/null
    [[ -f "$HOME/.cargo/env" ]] && source "$HOME/.cargo/env"
    command -v cargo >/dev/null || die "未安装 cargo，请先安装 Rust"
    (cd "$TESTER_ROOT" && cargo build --release) || die "cargo build 失败"
  fi
fi
need_file "$TESTER_BIN"

if [[ ! -x "$RMDB_BIN" ]]; then
  [[ "$SKIP_BUILD" -eq 1 ]] && die "rmdb 二进制不存在: $RMDB_BIN"
  echo "[build] 编译 rmdb ..."
  mkdir -p "$RMDB_ROOT/build"
  (cd "$RMDB_ROOT/build" && cmake .. && cmake --build . -j"$(nproc)" --target rmdb) \
    || die "rmdb 编译失败"
fi
need_file "$RMDB_BIN"

if port_open; then
  echo "[rmdb] 端口 $PORT 已被占用，先释放"
  if command -v fuser >/dev/null 2>&1; then
    fuser -k -INT "${PORT}/tcp" 2>/dev/null || true
    sleep 0.5
  else
    die "端口 $PORT 占用且无 fuser，请手动结束进程"
  fi
fi

if [[ "$FRESH" -eq 1 ]]; then
  rm -rf "$WORK_DIR/$DB_NAME"
fi

# bulk LOAD 只能灌空表。对已有库再次 --init 会踩 load_record page_no 断言/失败。
if [[ "$DO_INIT" -eq 1 ]] && [[ -d "$WORK_DIR/$DB_NAME" ]] && [[ "$FRESH" -eq 0 ]]; then
  die "数据库目录已存在: $WORK_DIR/$DB_NAME
  重新建表/LOAD 请加:  ./run_tpcc_tpmc.sh --fresh
  日常只压测请加:    ./run_tpcc_tpmc.sh --no-init"
fi

echo "[rmdb] 启动: $RMDB_BIN $DB_NAME (cwd=$WORK_DIR)"
(
  cd "$WORK_DIR"
  exec "$RMDB_BIN" "$DB_NAME"
) >"$LOG_DIR/rmdb.log" 2>&1 &
RMDB_PID=$!
echo "[rmdb] pid=$RMDB_PID  log=$LOG_DIR/rmdb.log"
wait_port

run_tester() {
  (cd "$TESTER_ROOT" && "$TESTER_BIN" "$@")
}

if [[ "$DO_INIT" -eq 1 ]]; then
  echo "[init] scale=$SCALE csv=$CSV_DIR"
  run_tester --init --csv-path "$CSV_DIR" -s "$SCALE" \
    --host "$HOST" --port "$PORT" \
    2>&1 | tee "$LOG_DIR/init.log"
  echo "[init] 完成"
else
  echo "[init] 跳过 (--no-init) —— 复用已有库数据"
fi

if [[ "$DO_CHECK" -eq 1 ]]; then
  echo "[check] 一致性检查 ..."
  run_tester --check -s "$SCALE" --host "$HOST" --port "$PORT" \
    2>&1 | tee "$LOG_DIR/check.log"
  echo "[check] 完成"
fi

if [[ "$DO_BENCH" -eq 1 ]]; then
  echo "[bench] threads=$THREADS transactions=$TXNS scale=$SCALE ..."
  run_tester --benchmark \
    --threads "$THREADS" \
    --transactions "$TXNS" \
    -s "$SCALE" \
    --host "$HOST" --port "$PORT" \
    2>&1 | tr -d '\000' | tee "$LOG_DIR/benchmark.log"

  echo ""
  echo "========================================"
  echo "  结果摘要 (见 $LOG_DIR/benchmark.log)"
  echo "========================================"
  grep -E 'Configuration:|Scale Factor:|Successful:|Failed|Success Rate:|Total Duration:|Average Response:|Throughput:|tpmC:' \
    "$LOG_DIR/benchmark.log" || true
  echo "========================================"
  TPMC=$(grep -E '^\s*tpmC:' "$LOG_DIR/benchmark.log" | tail -1 | awk '{print $2}')
  TPS=$(grep -E '^\s*Throughput:' "$LOG_DIR/benchmark.log" | tail -1 | awk '{print $2}')
  if [[ -n "${TPMC:-}" ]]; then
    echo ""
    echo "  >>> 本次 tpmC = ${TPMC}"
    [[ -n "${TPS:-}" ]] && echo "  >>> 本次 TPS  = ${TPS}"
    echo ""
  fi
fi

echo "日志目录: $LOG_DIR"
echo "完成。"
