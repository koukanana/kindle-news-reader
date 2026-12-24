#!/bin/sh
# 新闻 · Kindle 前台启动脚本（由 documents/新闻.sh 脚本入口调用）
ROOT=/mnt/us/newsreader
DATA=$ROOT/data
BIN=$ROOT/bin/newsreader-native
LOG=$DATA/run.log
mkdir -p "$DATA"
export NEWSREADER_HOME="$DATA"
export NEWSREADER_APPDIR="$ROOT"
export NEWSREADER_FONTS="$ROOT/fonts/noto"
if [ -z "$NEWSREADER_FBINK" ] && [ -x /mnt/us/koreader/fbink ]; then
  export NEWSREADER_FBINK=/mnt/us/koreader/fbink
fi
# 默认不逐帧截图（写 PNG 会给每次操作增加约 150ms）；排障时手动指定：
#   NEWSREADER_SHOT_DIR=/mnt/us/newsreader/data/shots NEWSREADER_SHOT_MAX=20 sh /mnt/us/newsreader/start.sh
echo "---- $(date) start (pid $$) ----" >> "$LOG"
"$BIN" >> "$LOG" 2>&1
RC=$?
echo "---- $(date) exit rc=$RC ----" >> "$LOG"
exit $RC
