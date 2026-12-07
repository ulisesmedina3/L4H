#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"

BUILD_DIR="$PROJECT_ROOT/build"
BIN="$BUILD_DIR/H3"
INPUT_FILE="$PROJECT_ROOT/pistas.txt"

SCORE=0

echo "============================================================"
echo " Evaluacion H3 (0 - 100)"
echo "============================================================"

# 1. Compilacion (5 pts)
if [[ -f "$PROJECT_ROOT/CMakeLists.txt" ]] && command -v cmake >/dev/null 2>&1; then
    if cmake -S "$PROJECT_ROOT" -B "$BUILD_DIR" >/dev/null 2>&1 && \
       cmake --build "$BUILD_DIR" >/dev/null 2>&1 && \
       [[ -x "$BIN" ]]; then
        SCORE=$((SCORE + 5))
        echo "[+5] Compilacion exitosa."
    else
        echo "[ +0] Fallo la compilacion."
        echo "============================================================"
        echo " PUNTUACION FINAL: $SCORE / 100"
        echo "============================================================"
        exit 0
    fi
elif [[ -x "$BIN" ]]; then
    SCORE=$((SCORE + 5))
    echo "[+5] Binario existente y ejecutable detectado."
else
    echo "[ +0] No se pudo compilar ni encontrar el binario."
    echo "============================================================"
    echo " PUNTUACION FINAL: $SCORE / 100"
    echo "============================================================"
    exit 0
fi

if [[ ! -f "$INPUT_FILE" ]]; then
    echo "[ +0] Archivo de pistas no encontrado en: $INPUT_FILE"
    echo "============================================================"
    echo " PUNTUACION FINAL: $SCORE / 100"
    echo "============================================================"
    exit 0
fi

# 2. mmap y mlock funcionen (40 pts)
MMAP_OK=0
MLOCK_OK=0

if command -v strace >/dev/null 2>&1; then
    MEM_LOG=$(mktemp)
    if strace -f -e trace=mmap,mlock "$BIN" "$INPUT_FILE" >/dev/null 2>"$MEM_LOG"; then
        if grep -qE 'mmap\(.*=\s*0x[0-9a-fA-F]+' "$MEM_LOG"; then
            MMAP_OK=1
        fi
        if grep -qE 'mlock\(.*=\s*0\b' "$MEM_LOG"; then
            MLOCK_OK=1
        fi
    fi
    rm -f "$MEM_LOG"
fi

if [[ "$MMAP_OK" -eq 1 && "$MLOCK_OK" -eq 1 ]]; then
    SCORE=$((SCORE + 40))
    echo "[+40] mmap() y mlock() ejecutados y aceptados por el kernel."
elif [[ "$MMAP_OK" -eq 1 ]]; then
    SCORE=$((SCORE + 20))
    echo "[+20] mmap() funciono, pero mlock() no retorno 0 (revisar 'ulimit -l')."
else
    echo "[ +0] mmap() y/o mlock() no funcionaron."
fi

# 3. Creacion real de hilos en el kernel (30 pts)
THREADS_CREATED=0

if command -v strace >/dev/null 2>&1; then
    THR_LOG=$(mktemp)
    if strace -f -e trace=clone,clone3 "$BIN" "$INPUT_FILE" >/dev/null 2>"$THR_LOG"; then
        # Cada hilo nuevo en strace -f genera un evento de clonacion con PID/TID distinto
        CLONE_EVENTS=$(grep -cE 'clone3?\(' "$THR_LOG" || true)
        if [[ "$CLONE_EVENTS" -ge 1 ]]; then
            THREADS_CREATED=1
        fi
    fi
    rm -f "$THR_LOG"
fi

# Respaldo via /proc/<pid>/task por si strace no esta disponible o filtra syscalls
if [[ "$THREADS_CREATED" -eq 0 ]]; then
    "$BIN" "$INPUT_FILE" >/dev/null 2>&1 &
    PID=$!
    MAX_TIDS=1
    for _ in $(seq 1 300); do
        if ! kill -0 "$PID" 2>/dev/null; then
            break
        fi
        if [[ -d "/proc/$PID/task" ]]; then
            T_COUNT=$(ls -1 "/proc/$PID/task" 2>/dev/null | wc -l || echo 1)
            if [[ "$T_COUNT" -gt "$MAX_TIDS" ]]; then
                MAX_TIDS="$T_COUNT"
            fi
        fi
    done
    wait "$PID" 2>/dev/null || true
    if [[ "$MAX_TIDS" -gt 1 ]]; then
        THREADS_CREATED=1
    fi
fi

if [[ "$THREADS_CREATED" -eq 1 ]]; then
    SCORE=$((SCORE + 30))
    echo "[+30] Se crearon hilos reales en el sistema operativo."
else
    echo "[ +0] No se detecto creacion de hilos adicionales en runtime."
fi

# 4. Mensaje encontrado e impreso (25 pts)
OUT_LOG=$(mktemp)
if "$BIN" "$INPUT_FILE" >"$OUT_LOG" 2>&1; then
    # Normalizamos guion bajo a guion y comparamos sin distinguir mayusculas
    NORMALIZED_OUT=$(tr '_' '-' < "$OUT_LOG" | tr '[:upper:]' '[:lower:]')
    if echo "$NORMALIZED_OUT" | grep -qF "mmap-os!"; then
        SCORE=$((SCORE + 25))
        echo "[+25] Mensaje objetivo encontrado e impreso correctamente."
    else
        echo "[ +0] No se encontro el mensaje esperado en la salida."
    fi
else
    echo "[ +0] El programa fallo al ejecutarse."
fi
rm -f "$OUT_LOG"

echo "============================================================"
echo " PUNTUACION FINAL: $SCORE / 100"
echo "============================================================"