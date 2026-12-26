# 新闻 · 原生 Kindle 应用
#
# 宿主机（macOS / Linux）：
#   make test          解析/存储单元测试 + 启动/停止脚本测试 + 界面预览冒烟测试（输出 PNG 到 preview/）
#   make preview       仅生成预览截图
#   make test-san      ASan/UBSan 版本测试
#   make live-check    联网冒烟：用原生 HTTPS 客户端走真实接口（QQ 热榜/头条热榜/频道/正文/话题）
#   make http-test     联网冒烟（等价 live-check，需先构建宿主机 mbedtls）
# Kindle 交叉编译：
#   make kindle [ZIG=/path/to/zig]        用 zig 交叉编译为 ARM 静态程序（推荐，自带 mbedtls 原生 HTTPS）
#                                        默认目标 arm-linux-musleabi（软浮点，PW3 等 FW < 5.16.3）
#   make kindle-hf [ZIG=...]              硬浮点目标 arm-linux-musleabihf（FW >= 5.16.3）
#   make kindle-gcc CROSS_COMPILE=arm-linux-gnueabi-   旧 koxtoolchain 路线（无内置 HTTPS，需设备上有 curl）
#   make probe [ZIG=...]                  编译设备诊断探针 build/nr-probe
#   make package                          打包到 dist/newsreader-kindle/
#   make clean

HOST_CC ?= cc
HOST_CFLAGS ?= -std=c11 -O1 -g -Wall -Wextra
HOST_SAN ?=
HOST_LDLIBS ?= -lm

# ---- zig 交叉编译（默认工具链）----
ZIG ?= zig
ZIG_TARGET ?= arm-linux-musleabi
ZIG_CPU ?= cortex_a9
ZIG_FLAGS := -target $(ZIG_TARGET) -mcpu=$(ZIG_CPU) -Os -static -std=gnu11 -Wall -Wextra -Isrc -Ivendor/mbedtls/include
KINDLE_LDFLAGS ?= -static
KINDLE_LIBS ?= -lm

# ---- 旧 koxtoolchain GCC 路线 ----
CROSS_COMPILE ?=
KINDLE_GCC := $(CROSS_COMPILE)gcc
KINDLE_CFLAGS ?= -std=gnu11 -O2 -g -Wall -Wextra -march=armv7-a -mtune=cortex-a9
KINDLE_DEFS ?=

# 可移植核心（宿主机可编译、可测试）
PORTABLE_SRC := src/util.c src/json.c src/sources.c src/text.c src/canvas.c src/font.c \
                src/ui.c src/store.c src/net.c src/app.c
# Kindle 平台层
PLATFORM_SRC := $(PORTABLE_SRC) src/fb.c src/input.c src/main.c
NATIVE_HTTP_SRC := src/http_native.c src/ca_bundle.c
HEADERS := $(wildcard src/*.h) vendor/stb_truetype.h

MBEDTLS_SRC := $(wildcard vendor/mbedtls/library/*.c)
MBEDTLS_HOST_OBJ := $(patsubst vendor/mbedtls/library/%.c,build/mbedtls-host/%.o,$(MBEDTLS_SRC))
MBEDTLS_ARM_OBJ := $(patsubst vendor/mbedtls/library/%.c,build/mbedtls-arm/%.o,$(MBEDTLS_SRC))

DIST := dist/newsreader-kindle

.PHONY: all test test-san test-scripts preview live-check syntax-check kindle kindle-hf kindle-gcc probe package clean

all: test

build:
	@mkdir -p build

build/test_core: tests/test_core.c $(PORTABLE_SRC) $(HEADERS) | build
	$(HOST_CC) $(HOST_CFLAGS) $(HOST_SAN) -Isrc tests/test_core.c $(PORTABLE_SRC) $(HOST_LDLIBS) -o $@

build/preview: tests/preview.c $(PORTABLE_SRC) $(HEADERS) | build
	$(HOST_CC) $(HOST_CFLAGS) $(HOST_SAN) -Isrc tests/preview.c $(PORTABLE_SRC) $(HOST_LDLIBS) -o $@

test: build/test_core build/preview
	@mkdir -p preview
	./build/test_core
	sh tests/test_scripts.sh
	./build/preview tests/fixtures fonts/noto preview

# 启动/停止脚本行为测试（旧实例、过期 pid、PID 复用误杀防护；纯 sh，可在宿主机运行）
test-scripts:
	sh tests/test_scripts.sh

test-san:
	$(MAKE) test HOST_SAN="-fsanitize=address,undefined -fno-omit-frame-pointer"

preview: build/preview
	@mkdir -p preview
	rm -f preview/*.png
	./build/preview tests/fixtures fonts/noto preview

# 平台层宿主机语法检查（用 tests/stub 里的最小 Linux 头文件桩）
syntax-check:
	$(HOST_CC) -std=c11 -Wall -Wextra -Wshadow -fsyntax-only -Itests/stub -Isrc src/fb.c src/input.c src/main.c

# ---------------- 原生 HTTPS（mbedtls）宿主机测试 ----------------

build/mbedtls-host/%.o: vendor/mbedtls/library/%.c
	@mkdir -p build/mbedtls-host
	$(HOST_CC) -O1 -w -Ivendor/mbedtls/include -Ivendor/mbedtls/library -c $< -o $@

build/host/libmbedtls.a: $(MBEDTLS_HOST_OBJ)
	@mkdir -p build/host
	ar rcs $@ $^

build/live_check: tools/live_check.c src/util.c src/json.c src/sources.c src/text.c src/net.c \
                  src/http_native.c src/ca_bundle.c $(HEADERS) build/host/libmbedtls.a
	$(HOST_CC) -std=c11 -O1 -g -Wall -Wextra -DUSE_NATIVE_HTTP -Isrc -Ivendor/mbedtls/include \
	  tools/live_check.c src/util.c src/json.c src/sources.c src/text.c src/net.c src/http_native.c \
	  src/ca_bundle.c build/host/libmbedtls.a -lm -o $@

live-check: build/live_check
	./build/live_check

http-test: live-check

# ---------------- Kindle 交叉编译 ----------------

build/mbedtls-arm/%.o: vendor/mbedtls/library/%.c
	@mkdir -p build/mbedtls-arm
	$(ZIG) cc $(ZIG_FLAGS) -c $< -o $@

# 用 zig 构建 ARM 静态可执行文件（含原生 HTTPS）
build/newsreader-native: $(PLATFORM_SRC) $(NATIVE_HTTP_SRC) $(HEADERS) $(MBEDTLS_ARM_OBJ)
	@mkdir -p build
	$(ZIG) cc $(ZIG_FLAGS) -DUSE_NATIVE_HTTP $(PLATFORM_SRC) $(NATIVE_HTTP_SRC) $(MBEDTLS_ARM_OBJ) \
	  $(KINDLE_LDFLAGS) $(KINDLE_LIBS) -o $@

kindle:
	@command -v "$(ZIG)" >/dev/null 2>&1 || { echo "找不到 zig，请安装 zig（brew install zig）或用 ZIG=/path/to/zig 指定"; exit 2; }
	$(MAKE) build/newsreader-native ZIG="$(ZIG)" ZIG_TARGET="$(ZIG_TARGET)" ZIG_CPU="$(ZIG_CPU)"
	@echo "已生成 build/newsreader-native（$(ZIG_TARGET)）"

kindle-hf:
	$(MAKE) kindle ZIG="$(ZIG)" ZIG_TARGET=arm-linux-musleabihf ZIG_CPU="$(ZIG_CPU)"

# 旧路线：koxtoolchain GCC（静态，无内置 HTTPS，网络层走设备上的 curl 命令）
build/newsreader-native-gcc: $(PLATFORM_SRC) $(HEADERS)
	@if [ -z "$(CROSS_COMPILE)" ]; then \
	  echo "请指定交叉工具链，例如：make kindle-gcc CROSS_COMPILE=arm-linux-gnueabi-"; exit 2; \
	fi
	@mkdir -p build
	$(KINDLE_GCC) $(KINDLE_CFLAGS) -Isrc $(KINDLE_DEFS) $(PLATFORM_SRC) $(KINDLE_LDFLAGS) $(KINDLE_LIBS) -o $@
	@echo "已生成 $@"

kindle-gcc:
	$(MAKE) build/newsreader-native-gcc CROSS_COMPILE="$(CROSS_COMPILE)" KINDLE_DEFS="$(KINDLE_DEFS)" KINDLE_LIBS="$(KINDLE_LIBS)" KINDLE_LDFLAGS="$(KINDLE_LDFLAGS)"

# 设备诊断探针（静态 ARM）
probe:
	@mkdir -p build
	$(ZIG) cc -target $(ZIG_TARGET) -mcpu=$(ZIG_CPU) -Os -static -std=gnu11 -Wall -Wextra tools/probe.c -o build/nr-probe
	@echo "已生成 build/nr-probe"

BIN ?= build/newsreader-native

package:
	@test -x "$(BIN)" || { echo "缺少 $(BIN)：先运行 make kindle（zig）或 make kindle-gcc CROSS_COMPILE=..."; exit 2; }
	rm -rf $(DIST)
	mkdir -p $(DIST)/newsreader/bin $(DIST)/newsreader/fonts/noto $(DIST)/newsreader/data \
	         $(DIST)/extensions/newsreader/bin $(DIST)/documents
	cp "$(BIN)" $(DIST)/newsreader/bin/newsreader-native
	cp vendor/fbink/fbink $(DIST)/newsreader/bin/fbink
	cp fonts/noto/NotoSansSC-Regular.otf fonts/noto/NotoSansSC-Bold.otf fonts/noto/LICENSE \
	   $(DIST)/newsreader/fonts/noto/
	cp package/newsreader/start.sh package/newsreader/diag.sh package/newsreader/icon.png $(DIST)/newsreader/
	cp package/extensions/newsreader/menu.json $(DIST)/extensions/newsreader/
	cp package/extensions/newsreader/bin/start.sh package/extensions/newsreader/bin/stop.sh \
	   $(DIST)/extensions/newsreader/bin/
	cp package/documents/新闻.sh $(DIST)/documents/
	@if [ -f build/nr-probe ]; then cp build/nr-probe $(DIST)/newsreader/bin/nr-probe; fi
	chmod 755 $(DIST)/newsreader/bin/newsreader-native $(DIST)/newsreader/bin/fbink $(DIST)/newsreader/start.sh \
	          $(DIST)/newsreader/diag.sh $(DIST)/extensions/newsreader/bin/*.sh
	@echo "打包完成：$(DIST)"
	@echo "把 $(DIST)/ 下的 newsreader、extensions、documents/新闻.sh 拷到 Kindle USB 根目录（/mnt/us）"

clean:
	rm -rf build $(DIST) preview/*.png
