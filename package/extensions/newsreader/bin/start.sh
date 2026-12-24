#!/bin/sh
# 新闻 · 启动（KUAL 菜单调用；也可 SSH 手动执行：sh /mnt/us/extensions/newsreader/bin/start.sh）
# 如果已有旧实例在运行（例如刚升级了二进制），先结束后再启动新版本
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
if [ ! -x "$BIN" ]; then
  echo "$(date) 找不到可执行文件 $BIN（请先交叉编译，见 README）" >> "$LOG"
  exit 1
fi
export NEWSREADER_HOME="$DATA"
export NEWSREADER_APPDIR="$ROOT"
export NEWSREADER_FONTS="$ROOT/fonts/noto"
if [ -z "$NEWSREADER_FBINK" ] && [ -x /mnt/us/koreader/fbink ]; then
  export NEWSREADER_FBINK=/mnt/us/koreader/fbink
fi
echo "---- $(date) start ----" >> "$LOG"
"$BIN" >> "$LOG" 2>&1 &
echo $! > "$DATA/pid"
exit 0
