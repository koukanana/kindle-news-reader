#!/bin/sh
# 启动/停止脚本的旧实例处理测试：在临时目录运行替换了 ROOT 路径的脚本副本 + 假二进制
# 覆盖：过期 pid / 无关进程占用旧 PID 不误杀、真旧实例先结束再启动、停止脚本只杀本程序、
#       前台（书库入口）与后台（KUAL 入口）两条路线
# 用 NEWSREADER_PROC 指向临时伪 /proc（真实设备上用内核 /proc），macOS 宿主机也能模拟
set -u
REPO=$(cd "$(dirname "$0")/.." && pwd)
TMP=$(mktemp -d "${TMPDIR:-/tmp}/nr-scripts.XXXXXX") || exit 1
trap 'rm -rf "$TMP"' EXIT INT TERM
ROOT=$TMP/newsreader
BIN=$ROOT/bin/newsreader-native
PIDF=$ROOT/data/pid
LOG=$ROOT/data/run.log
PROCDIR=$TMP/proc
mkdir -p "$ROOT/bin" "$ROOT/data" "$PROCDIR"
export NEWSREADER_PROC="$PROCDIR"
pass=0
fail=0
check() {
  if [ "$2" = "$3" ]; then
    pass=$((pass + 1))
    printf '  ok   %s\n' "$1"
  else
    fail=$((fail + 1))
    printf '  FAIL %s（得到 %s，期望 %s）\n' "$1" "$2" "$3"
  fi
}
# 写入伪 /proc/<pid>/cmdline（真实环境由内核提供；这里只模拟 grep 判定依据）
proc_set() {
  mkdir -p "$PROCDIR/$1"
  printf '%s' "$2" > "$PROCDIR/$1/cmdline"
}
started() { grep -c "FAKE-STARTED" "$LOG" 2>/dev/null || true; }
wait_started() { # 期望次数；最多等 3 秒
  n=0
  while [ "$n" -lt 30 ]; do
    [ "$(started)" = "$1" ] && return 0
    sleep 0.1
    n=$((n + 1))
  done
  return 1
}
alive() { kill -0 "$1" 2>/dev/null && echo yes || echo no; }

# 假二进制：记录启动；带 stay 参数时驻留并在收到 SIGTERM 时结束子进程，模拟旧实例
cat > "$BIN" <<'EOF'
#!/bin/sh
echo "FAKE-STARTED pid=$$"
echo "FAKE-TZ=${TZ:-unset}"
echo "FAKE-FBINK=${NEWSREADER_FBINK:-unset}"
if [ "${1:-}" = "stay" ]; then
  sleep 300 &
  child=$!
  trap 'kill "$child" 2>/dev/null; exit 0' TERM INT
  wait "$child"
fi
EOF
chmod +x "$BIN"

sed "s|/mnt/us/newsreader|$ROOT|g; s|/mnt/us/koreader|$ROOT/no-koreader|g" \
  "$REPO/package/newsreader/start.sh" > "$ROOT/start_front.sh"
sed "s|/mnt/us/newsreader|$ROOT|g; s|/mnt/us/koreader|$ROOT/no-koreader|g" \
  "$REPO/package/extensions/newsreader/bin/start.sh" > "$ROOT/start_kual.sh"
sed "s|/mnt/us/newsreader|$ROOT|g; s|/mnt/us/koreader|$ROOT/no-koreader|g" \
  "$REPO/package/extensions/newsreader/bin/stop.sh" > "$ROOT/stop.sh"
chmod +x "$ROOT/start_front.sh" "$ROOT/start_kual.sh" "$ROOT/stop.sh"

echo "== 书库入口（前台 start.sh）"
# 1. pid 文件指向一个无关的存活进程（模拟 PID 被系统复用）：绝不能杀它，直接启动
sleep 300 &
OTHER=$!
proc_set "$OTHER" "sleep 300"
echo "$OTHER" > "$PIDF"
sh "$ROOT/start_front.sh"
check "无关进程（PID 复用）不被误杀" "$(alive "$OTHER")" "yes"
NEWPID=$(cat "$PIDF" 2>/dev/null || echo none)
check "无关 pid 不再留在 pid 文件" "$([ "$NEWPID" != "$OTHER" ] && echo yes || echo no)" "yes"
check "无关 pid 时仍正常启动" "$(started)" "1"
check "启动脚本导出 POSIX 时区给程序（TZ=UTC±N）" "$(grep -c "FAKE-TZ=UTC[-+][0-9]" "$LOG" 2>/dev/null || true)" "1"
kill "$OTHER" 2>/dev/null

# 2. pid 文件指向仍在运行的本程序：先结束旧实例再启动
"$BIN" stay >/dev/null 2>&1 &
OLD=$!
sleep 0.2
proc_set "$OLD" "$BIN stay"
echo "$OLD" > "$PIDF"
sh "$ROOT/start_front.sh"
check "真旧实例被结束" "$(alive "$OLD")" "no"
check "结束后启动新实例" "$(started)" "2"

echo "== KUAL 入口（后台 start.sh）"
# 3. 无关进程不被误杀
sleep 300 &
OTHER2=$!
proc_set "$OTHER2" "sleep 300"
echo "$OTHER2" > "$PIDF"
sh "$ROOT/start_kual.sh"
wait_started 3
check "无关进程不被误杀（KUAL）" "$(alive "$OTHER2")" "yes"
check "后台路线启动新实例" "$(started)" "3"
kill "$OTHER2" 2>/dev/null

# 4. 真旧实例被结束后再启动
"$BIN" stay >/dev/null 2>&1 &
OLD2=$!
sleep 0.2
proc_set "$OLD2" "$BIN stay"
echo "$OLD2" > "$PIDF"
sh "$ROOT/start_kual.sh"
wait_started 4
check "真旧实例被结束（KUAL）" "$(alive "$OLD2")" "no"
check "后台路线重启成功" "$(started)" "4"

echo "== 停止脚本（stop.sh）"
# 5. 无关进程不被误杀
sleep 300 &
OTHER3=$!
proc_set "$OTHER3" "sleep 300"
echo "$OTHER3" > "$PIDF"
sh "$ROOT/stop.sh"
check "停止脚本不误杀无关进程" "$(alive "$OTHER3")" "yes"
check "停止脚本清理 pid 文件" "$([ -f "$PIDF" ] && echo yes || echo no)" "no"
kill "$OTHER3" 2>/dev/null

# 6. 真实例被结束
"$BIN" stay >/dev/null 2>&1 &
OLD3=$!
sleep 0.2
proc_set "$OLD3" "$BIN stay"
echo "$OLD3" > "$PIDF"
sh "$ROOT/stop.sh"
check "停止脚本结束本程序" "$(alive "$OLD3")" "no"

echo "== 时区分钟解析（设备 date +%z 可能返回 +0759 这类带分钟偏移）"
FAKEBIN=$TMP/fakebin
mkdir -p "$FAKEBIN"
cat > "$FAKEBIN/date" <<'EOF'
#!/bin/sh
if [ "${1:-}" = "+%z" ]; then echo "+0759"; exit 0; fi
exec /bin/date "$@"
EOF
chmod +x "$FAKEBIN/date"
PATH="$FAKEBIN:$PATH" sh "$ROOT/start_kual.sh"
wait_started 5
check "带分钟偏移导出为 POSIX TZ（+0759 → UTC-7:59）" "$(grep -c 'FAKE-TZ=UTC-7:59' "$LOG" 2>/dev/null || true)" "1"

echo "== FBInk 查找优先级（应用自带 > KOReader 自带 > NEWSREADER_FBINK）"
FB_BUNDLED=$ROOT/bin/fbink
FB_KOREADER=$ROOT/no-koreader/fbink
mkdir -p "$ROOT/no-koreader"
: > "$FB_BUNDLED"; chmod +x "$FB_BUNDLED"
: > "$FB_KOREADER"; chmod +x "$FB_KOREADER"
sh "$ROOT/start_front.sh"
wait_started 6
check "优先使用应用自带 fbink" "$(grep -c "FAKE-FBINK=$FB_BUNDLED" "$LOG" 2>/dev/null || true)" "1"
rm -f "$FB_BUNDLED"
sh "$ROOT/start_kual.sh"
wait_started 7
check "自带缺失时回退到 KOReader fbink" "$(grep -c "FAKE-FBINK=$FB_KOREADER" "$LOG" 2>/dev/null || true)" "1"
NEWSREADER_FBINK=/tmp/custom-fbink sh "$ROOT/start_front.sh"
wait_started 8
check "NEWSREADER_FBINK 显式指定最优先" "$(grep -c "FAKE-FBINK=/tmp/custom-fbink" "$LOG" 2>/dev/null || true)" "1"
rm -f "$FB_KOREADER"

printf 'scripts: %d passed, %d failed\n' "$pass" "$fail"
[ "$fail" -eq 0 ]
