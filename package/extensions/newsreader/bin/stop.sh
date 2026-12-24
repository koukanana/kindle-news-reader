#!/bin/sh
# 新闻 · 停止（KUAL 菜单调用）
# 只结束 /proc/<pid>/cmdline 确为本程序的进程（避免 PID 复用时误杀别的进程），并等待其真正退出
ROOT=/mnt/us/newsreader
DATA=$ROOT/data
# 进程校验：NEWSREADER_PROC 默认 /proc（测试可指向临时目录）；确认该 pid 的 cmdline 确为本程序，
# 避免系统复用 PID 时把别的进程（甚至刚启动的脚本自己）当旧实例误杀
PROCDIR=${NEWSREADER_PROC:-/proc}
is_our_pid() {
  [ -r "$PROCDIR/$1/cmdline" ] && grep -q "newsreader-native" "$PROCDIR/$1/cmdline" 2>/dev/null
}
if [ -f "$DATA/pid" ]; then
  PID=$(cat "$DATA/pid" 2>/dev/null)
  case "$PID" in ''|*[!0-9]*) PID= ;; esac
  if [ -n "$PID" ] && kill -0 "$PID" 2>/dev/null && is_our_pid "$PID"; then
    kill "$PID" 2>/dev/null
    kill -CONT "$PID" 2>/dev/null
    i=0
    while kill -0 "$PID" 2>/dev/null && [ "$i" -lt 10 ]; do
      sleep 0.2 2>/dev/null || sleep 1
      i=$((i + 1))
    done
    kill -0 "$PID" 2>/dev/null && kill -9 "$PID" 2>/dev/null
  fi
  rm -f "$DATA/pid"
fi
exit 0
