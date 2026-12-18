#!/usr/bin/env bash
set -euo pipefail

# =====================================================================
#  IT4062 - Online Chess
#  Automated Unit Test & Aggregated Code Coverage Runner (gcov / lcov)
#  Verifies that overall line coverage across all core modules >= 90%.
# =====================================================================

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
cd "$ROOT_DIR"

CC="${CC:-gcc}"
CFLAGS="${CFLAGS:--std=gnu11 -Wall -Wextra -g}"
COV_FLAGS="--coverage -O0"
INCLUDES="-Isrc -Itests/unity"
LDLIBS="${LDLIBS:--lsqlite3 -lm}"
THRESHOLD="${COVERAGE_THRESHOLD:-90}"

COV_DIR="build/cov"
rm -rf "$COV_DIR" coverage.info coverage_html
mkdir -p "$COV_DIR/obj" "$COV_DIR/bin" "$COV_DIR/gcov"

LIB_SRCS=(
    src/common/protocol.c
    src/chess/chess.c
    src/server/storage.c
    src/server/account.c
    src/server/lobby.c
    src/server/match.c
    src/server/network.c
    src/client/cli.c
)

echo "=== [1/4] Compiling core modules with coverage instrumentation ==="
OBJ_FILES=()
for src in "${LIB_SRCS[@]}"; do
    base="$(basename "$src" .c)"
    obj="$COV_DIR/obj/${base}.o"
    echo "  CC  $src"
    $CC $CFLAGS $COV_FLAGS $INCLUDES -c "$src" -o "$obj"
    OBJ_FILES+=("$obj")
done

# Compile Unity once without coverage
$CC $CFLAGS $INCLUDES -c tests/unity/unity.c -o "$COV_DIR/obj/unity.o"

echo "=== [2/4] Compiling and running all unit test suites ==="
TEST_COUNT=0
for test_src in $(ls tests/unit/test_*.c | sort); do
    tname="$(basename "$test_src" .c)"
    tbin="$COV_DIR/bin/$tname"
    echo "  LINK $tname"
    $CC $CFLAGS $COV_FLAGS $INCLUDES "$test_src" "$COV_DIR/obj/unity.o" "${OBJ_FILES[@]}" -o "$tbin" $LDLIBS
    echo "--- Running $tname ---"
    "$tbin"
    TEST_COUNT=$((TEST_COUNT + 1))
done

echo ""
echo "=== [3/4] Collecting aggregated gcov line coverage ==="
printf "%-28s %10s %10s %10s\n" "Module" "Executed" "Total" "Coverage"
printf "%-28s %10s %10s %10s\n" "----------------------------" "----------" "----------" "----------"

TOTAL_EXEC=0
TOTAL_LINES=0

for src in "${LIB_SRCS[@]}"; do
    base="$(basename "$src" .c)"
    obj="$COV_DIR/obj/${base}.o"
    out="$(cd "$COV_DIR/gcov" && gcov -b "$ROOT_DIR/$obj" 2>/dev/null | awk -v f="$src" '
        $0 ~ "File .*" f { found=1; next }
        found && /^Lines executed:/ { print; exit }
    ')"
    if [ -z "$out" ]; then
        echo "  WARN: could not parse gcov output for $src"
        continue
    fi
    pct="$(echo "$out" | sed -E 's/Lines executed:([0-9.]+)% of ([0-9]+)/\1/')"
    lines="$(echo "$out" | sed -E 's/Lines executed:([0-9.]+)% of ([0-9]+)/\2/')"
    exec_lines="$(awk -v p="$pct" -v l="$lines" 'BEGIN { printf "%d", (p * l / 100.0) + 0.5 }')"
    printf "%-28s %10d %10d %9s%%\n" "$src" "$exec_lines" "$lines" "$pct"
    TOTAL_EXEC=$((TOTAL_EXEC + exec_lines))
    TOTAL_LINES=$((TOTAL_LINES + lines))
done

OVERALL_PCT="$(awk -v e="$TOTAL_EXEC" -v t="$TOTAL_LINES" 'BEGIN { if (t > 0) printf "%.2f", (100.0 * e / t); else printf "0.00" }')"
printf "%-28s %10s %10s %10s\n" "----------------------------" "----------" "----------" "----------"
printf "%-28s %10d %10d %9s%%\n" "OVERALL ($TEST_COUNT suites)" "$TOTAL_EXEC" "$TOTAL_LINES" "$OVERALL_PCT"

# Generate optional HTML report if lcov + genhtml are installed
if command -v lcov >/dev/null 2>&1 && command -v genhtml >/dev/null 2>&1; then
    echo ""
    echo "=== Generating lcov HTML report (coverage_html/) ==="
    lcov --capture --directory "$COV_DIR/obj" --output-file coverage.info >/dev/null 2>&1 || true
    genhtml coverage.info --output-directory coverage_html >/dev/null 2>&1 || true
fi

echo ""
echo "=== [4/4] Checking coverage threshold (>= ${THRESHOLD}%) ==="
PASS="$(awk -v p="$OVERALL_PCT" -v th="$THRESHOLD" 'BEGIN { print (p + 0.0 >= th + 0.0) ? 1 : 0 }')"
if [ "$PASS" -eq 1 ]; then
    echo "PASS: Overall line coverage ${OVERALL_PCT}% >= ${THRESHOLD}%"
    exit 0
else
    echo "FAIL: Overall line coverage ${OVERALL_PCT}% < ${THRESHOLD}%"
    exit 1
fi
