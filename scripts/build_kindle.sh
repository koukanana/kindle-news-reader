#!/bin/sh
# 一键交叉编译 Kindle 原生版：自动探测常见 ARM 交叉工具链前缀
# 用法：./scripts/build_kindle.sh            （自动探测）
#       CROSS_COMPILE=arm-linux-gnueabi- ./scripts/build_kindle.sh
set -e
cd "$(dirname "$0")/.."

if [ -n "$CROSS_COMPILE" ]; then
  echo "使用指定工具链：${CROSS_COMPILE}gcc"
  make kindle CROSS_COMPILE="$CROSS_COMPILE"
  exit 0
fi

for p in \
  arm-kindlehf-linux-gnueabihf- \
  arm-kindlepw2-linux-gnueabi- \
  arm-kindle5-linux-gnueabi- \
  arm-kindle-linux-gnueabi- \
  arm-linux-gnueabihf- \
  arm-linux-gnueabi-
do
  if command -v "${p}gcc" >/dev/null 2>&1; then
    echo "探测到工具链：${p}gcc"
    make kindle CROSS_COMPILE="$p"
    echo "完成：build/newsreader-native（接着可运行 make package 打包）"
    exit 0
  fi
done

cat <<'EOF'
未找到 ARM 交叉工具链。
推荐用 koreader/koxtoolchain 生成（Linux 或 macOS + Docker 均可）：
  git clone https://github.com/koreader/koxtoolchain.git
  cd koxtoolchain
  ./gen.sh kindlepw2          # FW < 5.16.3（软浮点）；FW >= 5.16.3 改用 ./gen.sh kindlehf
  export PATH="$PWD/x-tools/<生成的目录>/bin:$PATH"   # 可用 ls x-tools 查看目录名
  cd - >/dev/null
  ./scripts/build_kindle.sh   # 或 make kindle CROSS_COMPILE=<前缀>
生成后可执行 make package，把 dist/newsreader-kindle/ 下的 newsreader 与 extensions 拷到 Kindle USB 根目录。
EOF
exit 1
