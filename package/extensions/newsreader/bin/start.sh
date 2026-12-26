#!/bin/sh
# 新闻 · 启动（KUAL 菜单调用；也可 SSH 手动执行：sh /mnt/us/extensions/newsreader/bin/start.sh）
# 如有旧实例在运行（例如刚升级了二进制，或旧进程被挂起没退干净），先结束后再启动新版本：
#   - 先确认 /proc/<pid>/cmdline 确实是本程序，避免 PID 被系统复用时误杀别的进程
#   - pid 文件过期（进程已不在）直接清理，不再空等 sleep
#   - 结束后用轮询确认退出（SIGTERM → 最多约 2 秒 → SIGKILL）
ROOT=/mnt/us/newsreader
DATA=$ROOT/data
BIN=$ROOT/bin/newsreader-native
LOG=$DATA/run.log
mkdir -p "$DATA"
echo "---- $(date) start.sh 入口 pid=$$ tz=$(date +%z 2>/dev/null) ----" >> "$LOG"
# 静态 musl 的 localtime 只认 POSIX TZ 字符串；用 date 的系统时区偏移导出（如 +0800 → UTC-8），
# 让目录页「更新时间」显示设备本地时间而不是 UTC
Z=$(date +%z 2>/dev/null)
case "$Z" in
  [+-][0-9][0-9][0-9][0-9])
    case "$Z" in +*) TZS=- ;; *) TZS=+ ;; esac
    TZH=${Z#?}; TZH=${TZH%??}; TZH=${TZH#0}
    TZM=${Z#???}
    if [ "$TZM" = "00" ]; then TZ="UTC$TZS$TZH"; else TZ="UTC$TZS$TZH:$TZM"; fi
    export TZ
    ;;
esac
# 进程校验：NEWSREADER_PROC 默认 /proc（测试可指向临时目录）；确认该 pid 的 cmdline 确为本程序，
# 避免系统复用 PID 时把别的进程（甚至刚启动的脚本自己）当旧实例误杀
PROCDIR=${NEWSREADER_PROC:-/proc}
is_our_pid() {
  [ -r "$PROCDIR/$1/cmdline" ] && grep -q "newsreader-native" "$PROCDIR/$1/cmdline" 2>/dev/null
}
if [ -f "$DATA/pid" ]; then
  OLD=$(cat "$DATA/pid" 2>/dev/null)
  case "$OLD" in ''|*[!0-9]*) OLD= ;; esac
  if [ -n "$OLD" ] && [ "$OLD" != "$$" ] && kill -0 "$OLD" 2>/dev/null && is_our_pid "$OLD"; then
    echo "$(date) 结束旧实例（pid $OLD）后重新启动" >> "$LOG"
    kill "$OLD" 2>/dev/null
    kill -CONT "$OLD" 2>/dev/null
    i=0
    while kill -0 "$OLD" 2>/dev/null && [ "$i" -lt 10 ]; do
      sleep 0.2 2>/dev/null || sleep 1
      i=$((i + 1))
    done
    if kill -0 "$OLD" 2>/dev/null; then
      kill -9 "$OLD" 2>/dev/null
      echo "$(date) 旧实例 pid $OLD 未响应 SIGTERM，已强杀" >> "$LOG"
    fi
  fi
  rm -f "$DATA/pid"
fi
if [ ! -x "$BIN" ]; then
  echo "$(date) 找不到可执行文件 $BIN（请先交叉编译，见 README）" >> "$LOG"
  exit 1
fi
export NEWSREADER_HOME="$DATA"
export NEWSREADER_APPDIR="$ROOT"
export NEWSREADER_FONTS="$ROOT/fonts/noto"
# FBInk 优先用应用自带的 /mnt/us/newsreader/bin/fbink（v1.1.12 起随包分发），
# 老版本升级未带 fbink 时再回退到 KOReader 自带路径
if [ -z "$NEWSREADER_FBINK" ]; then
  for f in /mnt/us/newsreader/bin/fbink /mnt/us/koreader/fbink; do
    if [ -x "$f" ]; then export NEWSREADER_FBINK="$f"; break; fi
  done
fi
echo "---- $(date) start ----" >> "$LOG"
"$BIN" >> "$LOG" 2>&1 &
echo $! > "$DATA/pid"
exit 0
