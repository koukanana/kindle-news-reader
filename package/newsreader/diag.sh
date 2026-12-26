#!/bin/sh
# 新闻 · 设备诊断（只读）：把系统/输入/网络/探针信息写到 data/diag.log
ROOT=/mnt/us/newsreader
DATA=$ROOT/data
LOG=$DATA/diag.log
mkdir -p "$DATA"
{
  echo "==== diag $(date) ===="
  echo "-- PATH=$PATH"
  echo "-- id: $(id 2>&1)"
  echo "-- uname: $(uname -a 2>&1)"
  echo "-- which --"
  for c in curl wget openssl busybox ping nc python3 fbink lipc-set-prop kpm; do
    printf "%s=%s\n" "$c" "$(command -v "$c" 2>&1)"
  done
  echo "-- ls /usr/bin --"; ls /usr/bin 2>&1 | tr '\n' ' '; echo
  echo "-- ls /usr/sbin --"; ls /usr/sbin 2>&1 | tr '\n' ' '; echo
  echo "-- ls /bin --"; ls /bin 2>&1 | tr '\n' ' '; echo
  echo "-- ls /lib --"; ls /lib 2>&1 | tr '\n' ' '; echo
  echo "-- /etc/resolv.conf --"; cat /etc/resolv.conf 2>&1
  echo "-- /proc/net/route --"; cat /proc/net/route 2>&1
  echo "-- /proc/net/wireless --"; cat /proc/net/wireless 2>&1
  echo "-- /proc/net/dev --"; cat /proc/net/dev 2>&1
  echo "-- /sys/class/net --"; ls /sys/class/net 2>&1
  echo "-- fbink help --"
  FB="$ROOT/bin/fbink"; [ -x "$FB" ] || FB=/mnt/us/koreader/fbink
  "$FB" -h 2>&1 | head -30
  echo "-- nr-probe --"
  "$ROOT/bin/nr-probe" 2>&1
  echo "-- ls -la \$ROOT --"; ls -la "$ROOT" "$ROOT/bin" 2>&1
  echo "==== diag done ===="
} > "$LOG" 2>&1
exit 0
