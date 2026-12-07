#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"

BUILD_DIR="$PROJECT_ROOT/build"
BIN="$BUILD_DIR/H2"
BIN_DATA="$PROJECT_ROOT/fibonacci.bin"

SCORE=0

echo "============================================================"
echo " H2 Evaluation (0 - 100)"
echo "============================================================"

# 1. Compilation (5 pts)
COMPILED=0
if [[ -f "$PROJECT_ROOT/CMakeLists.txt" ]] && command -v cmake >/dev/null 2>&1; then
    if cmake -S "$PROJECT_ROOT" -B "$BUILD_DIR" >/dev/null 2>&1 && \
       cmake --build "$BUILD_DIR" >/dev/null 2>&1; then
        COMPILED=1
    fi
elif [[ -f "$PROJECT_ROOT/Makefile" ]] && command -v make >/dev/null 2>&1; then
    if make -C "$PROJECT_ROOT" >/dev/null 2>&1; then
        COMPILED=1
    fi
elif command -v gcc >/dev/null 2>&1; then
    mkdir -p "$BUILD_DIR"
    if [[ -f "$PROJECT_ROOT/src/main.c" ]]; then
        gcc -std=c11 -Wall -Wextra "$PROJECT_ROOT/src/main.c" -o "$BIN" >/dev/null 2>&1 && COMPILED=1
    elif [[ -f "$PROJECT_ROOT/main.c" ]]; then
        gcc -std=c11 -Wall -Wextra "$PROJECT_ROOT/main.c" -o "$BIN" >/dev/null 2>&1 && COMPILED=1
    fi
fi

if [[ ! -x "$BIN" && -d "$BUILD_DIR" ]]; then
    FOUND_BIN=$(find "$BUILD_DIR" -maxdepth 1 -type f -executable | head -n 1 || true)
    if [[ -n "$FOUND_BIN" ]]; then
        BIN="$FOUND_BIN"
    fi
fi

if [[ "$COMPILED" -eq 1 && -x "$BIN" ]]; then
    SCORE=$((SCORE + 5))
    echo "[+5/5] Compilation succeeded."
elif [[ -x "$BIN" ]]; then
    SCORE=$((SCORE + 5))
    echo "[+5/5] Executable binary detected."
else
    echo "[+0/5] Compilation failed or binary missing."
    echo "============================================================"
    echo " FINAL SCORE: $SCORE / 100"
    echo "============================================================"
    exit 0
fi

fib_expected() {
    python3 -c '
import sys
k = int(sys.argv[1])
a, b = 0, 1
for _ in range(k):
    a, b = b, a + b
print(a)
' "$1"
}

TERMS=45
QUERY_IDX=$((RANDOM % TERMS))
EXPECTED_VAL=$(fib_expected "$QUERY_IDX")
EXPECTED_BYTES=$((TERMS * 8))

rm -f "$BIN_DATA" "$BUILD_DIR/fibonacci.bin"

OUT_LOG=$(mktemp)
trap 'rm -f "$OUT_LOG"' EXIT

# 2. Generation of fibonacci.bin (30 pts) + 3. Exact binary size (15 pts)
set +e
(cd "$PROJECT_ROOT" && printf "%s\n" "$QUERY_IDX" | "$BIN" "$TERMS" >"$OUT_LOG" 2>&1)
RC=$?
set -e

ACTUAL_BIN_FILE=""
if [[ -f "$PROJECT_ROOT/fibonacci.bin" ]]; then
    ACTUAL_BIN_FILE="$PROJECT_ROOT/fibonacci.bin"
elif [[ -f "$BUILD_DIR/fibonacci.bin" ]]; then
    ACTUAL_BIN_FILE="$BUILD_DIR/fibonacci.bin"
fi

if [[ -n "$ACTUAL_BIN_FILE" && -s "$ACTUAL_BIN_FILE" ]]; then
    SCORE=$((SCORE + 30))
    echo "[+30/30] fibonacci.bin generated and non-empty."
    ACTUAL_SIZE=$(stat -c%s "$ACTUAL_BIN_FILE" 2>/dev/null || stat -f%z "$ACTUAL_BIN_FILE")
    if [[ "$ACTUAL_SIZE" -eq "$EXPECTED_BYTES" ]]; then
        SCORE=$((SCORE + 15))
        echo "[+15/15] Exact binary size verified (${ACTUAL_SIZE} bytes for ${TERMS} uint64_t terms)."
    else
        echo "[+0/15] Binary size mismatch: got ${ACTUAL_SIZE} bytes, expected ${EXPECTED_BYTES}."
    fi
else
    echo "[+0/30] fibonacci.bin was not generated or is empty."
    echo "[+0/15] Skipped binary size check."
fi

# 4. Correct queried Fibonacci term (20 pts)
if [[ "$RC" -eq 0 ]] && grep -qE "(^|[^0-9])${EXPECTED_VAL}([^0-9]|$)" "$OUT_LOG"; then
    SCORE=$((SCORE + 20))
    echo "[+20/20] Queried term F(${QUERY_IDX}) = ${EXPECTED_VAL} matches."
else
    echo "[+0/20] Queried term F(${QUERY_IDX}) did not match expected value ${EXPECTED_VAL}."
fi

# 5. Random access via lseek / read syscalls (30 pts)
LSEEK_PTS=0
if command -v strace >/dev/null 2>&1; then
    TRACE_LOG=$(mktemp)
    set +e
    (cd "$PROJECT_ROOT" && printf "%s\n" "$QUERY_IDX" | strace -f -e trace=lseek,read "$BIN" "$TERMS" >/dev/null 2>"$TRACE_LOG")
    TRC_RC=$?
    set -e
    EXPECTED_OFFSET=$((QUERY_IDX * 8))
    if [[ "$TRC_RC" -eq 0 ]] && grep -qE "lseek\([^,]+,[[:space:]]*${EXPECTED_OFFSET},[[:space:]]*SEEK_SET" "$TRACE_LOG" && \
       grep -qE '^read\([^,]+,[^,]+,[[:space:]]*8\)' "$TRACE_LOG"; then
        LSEEK_PTS=30
    fi
    rm -f "$TRACE_LOG"
fi

SCORE=$((SCORE + LSEEK_PTS))
if [[ "$LSEEK_PTS" -eq 30 ]]; then
    echo "[+30/30] Random access verified via lseek(SEEK_SET) and 8-byte read()."
else
    echo "[+0/30] Could not verify lseek(SEEK_SET) + 8-byte read() via strace."
fi

if [[ "$SCORE" -gt 100 ]]; then
    SCORE=100
fi

echo "============================================================"
echo " FINAL SCORE: $SCORE / 100"
echo "============================================================"