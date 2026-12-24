#!/bin/sh
# 新闻 · Kindle 前台启动脚本（由 documents/新闻.sh 书库入口调用；也支持 SSH 手动执行）
# 启动前先结束仍在运行的旧实例：升级二进制后必须重启新进程才会生效，也避免两个进程同时画屏
ROOT=/mnt/us/newsreader
DATA=$ROOT/data
BIN=$ROOT/bin/newsreader-native
LOG=$DATA/run.log
mkdir -p "$DATA"
if [ -f "$DATA/pid" ]; then
  OLD=$(cat "$DATA/pid" 2>/dev/null)
  if [ -n "$OLD" ] && kill -0 "$OLD" 2>/dev/null; then
    echo "$(date) 结束旧实例（pid $OLD）后重新启动" >> "$LOG"
    kill "$OLD" 2>/dev/null
    sleep 1
    kill -0 "$OLD" 2>/dev/null && kill -9 "$OLD" 2>/dev/null
  fi
  rm -f "$DATA/pid"
fi
export NEWSREADER_HOME="$DATA"
export NEWSREADER_APPDIR="$ROOT"
export NEWSREADER_FONTS="$ROOT/fonts/noto"
if [ -z "$NEWSREADER_FBINK" ] && [ -x /mnt/us/koreader/fbink ]; then
  export NEWSREADER_FBINK=/mnt/us/koreader/fbink
fi
# 默认不逐帧截图（写 PNG 会给每次操作增加约 150ms）；排障时手动指定：
#   NEWSREADER_SHOT_DIR=/mnt/us/newsreader/data/shots NEWSREADER_SHOT_MAX=20 sh /mnt/us/newsreader/start.sh
echo $$ > "$DATA/pid"
echo "---- $(date) start (pid $$) ----" >> "$LOG"
exec "$BIN" >> "$LOG" 2>&1
