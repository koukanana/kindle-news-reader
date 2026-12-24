#!/bin/sh
# 一键部署到已挂载的 Kindle USB 分区（默认 /Volumes/Kindle，或 KINDLE_VOL=/Volumes/xxx）
# 只新增/覆盖 newsreader/、extensions/newsreader/ 与 documents/新闻.sh，不触碰其它文件
set -e
cd "$(dirname "$0")/.."
VOL=${KINDLE_VOL:-/Volumes/Kindle}
[ -d "$VOL" ] || { echo "未找到 Kindle 挂载点：$VOL（请先用 USB 连接并解锁 Kindle）"; exit 1; }
[ -f dist/newsreader-kindle/newsreader/bin/newsreader-native ] || make package
mkdir -p "$VOL/newsreader" "$VOL/extensions" "$VOL/documents"
cp -R dist/newsreader-kindle/newsreader/. "$VOL/newsreader/"
cp -R dist/newsreader-kindle/extensions/newsreader "$VOL/extensions/"
cp dist/newsreader-kindle/documents/新闻.sh "$VOL/documents/"
# 移除旧版遗留的书库图标（只清这些已知路径）：
#   热闻诊断.sh   —— 旧版误生成的第二个图标
#   今日热闻.sh   —— 改名为《新闻》前的旧入口
rm -f "$VOL/documents/热闻诊断.sh" "$VOL/documents/今日热闻.sh"
rm -rf "$VOL/documents/热闻诊断.sh.sdr" "$VOL/documents/今日热闻.sh.sdr"
chmod 755 "$VOL/newsreader/bin/newsreader-native" "$VOL/newsreader/start.sh" "$VOL/newsreader/diag.sh" \
          "$VOL/documents/新闻.sh" 2>/dev/null || true
if [ -f build/nr-probe ]; then
  cp build/nr-probe "$VOL/newsreader/bin/nr-probe"
  chmod 755 "$VOL/newsreader/bin/nr-probe" 2>/dev/null || true
fi
sync
echo "已部署到 $VOL："
ls -la "$VOL/newsreader" "$VOL/newsreader/bin" "$VOL/documents" | grep -E "newsreader|新闻|total" | head -20
