#!/bin/sh
# 新闻 · 停止（KUAL 菜单调用）
ROOT=/mnt/us/newsreader
DATA=$ROOT/data
if [ -f "$DATA/pid" ]; then
  PID=$(cat "$DATA/pid" 2>/dev/null)
  if [ -n "$PID" ] && kill -0 "$PID" 2>/dev/null; then
    kill "$PID" 2>/dev/null
    sleep 1
  fi
  rm -f "$DATA/pid"
fi
exit 0
