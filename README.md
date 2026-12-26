# 新闻 · Kindle 原生新闻阅读器

**简体中文** · [English](README.en.md) · [日本語](README.ja.md)

> kindle-news-reader v1.1.12 —— 越狱 Kindle 上的纯 C 新闻客户端。不跑 KOReader、不跑 Android、不用 WebView，直接运行在 Kindle 的 Linux 用户态：自己写帧缓冲、自己排字分页、自己读触摸和按键，内置 HTTPS 与离线存储。

把腾讯新闻、今日头条的**热榜、板块（共 51 个）与正文**搬进 Kindle 墨水屏，交互节奏参照微信读书 Kindle 版：**书架 → 板块 → 目录 → 阅读页**，点按、左右滑、物理翻页键都能用。

v1.1 新增：**字体选择**（内置思源黑体 + Kindle 系统字体库 + 字体文件夹，可切换、记住、缺字自动回退）、**刷新机制**（每次进热榜/板块都重新请求、启动即清空旧列表）、**待机唤醒**（唤醒后回到书架并整屏刷新，不再白屏）；v1.1.1 起菜单「上一篇 / 下一篇」直接**切换文章**（翻页用点正文、左右滑或物理翻页键）；v1.1.6 修复目录页更新时间显示成 UTC（19 点）的问题，改为设备本地时间并支持点右上角直接刷新；v1.1.7 热榜条目改用与腾讯热点榜一致的 hotEvent.title 词条标题（此前误用文章长标题，逐条核对会对不上），目录页停留超过 10 分钟自动静默刷新，并修正带分钟偏移的时区解析；v1.1.8 新增阅读**字体粗细**（细 / 常规 / 中粗 / 粗 / 特粗 五档），并把**字体、字号、粗细**合并进同一个「字体设置」面板（三个标签页），三项设置即时生效、统一持久化；v1.1.9 去掉应用内跳转/翻页/弹层的整屏带闪刷新；v1.1.10 改用 PW4 的 REAGL 无闪整屏重绘（GC16 即使不带 -f 仍会闪屏）并取消启动首帧整屏带闪，仅待机唤醒保留整屏带闪刷新；v1.1.11 修复 PW4 vDSO `CLOCK_BOOTTIME` 周期跳变约 4295ms 被误判为待机唤醒导致浏览目录时自动闪回书架并整屏闪刷的问题（改走 `clock_gettime` 系统调用并用 REALTIME 交叉校验）；v1.1.12 **内置 FBInk**（`newsreader/bin/fbink`），不再需要安装 KOReader 才能刷新屏幕，把「忽略可疑时钟跳变」日志限频为 60 秒最多一行（此前每轮询周期写一行，会持续刷大 `run.log`）；并将「加载中」遮罩改为**局部区域刷新**——只经 FBInk 刷新居中的加载提示框（460×150 设计单位，连同上一帧消失的 toast 区域），屏幕其余像素保持不动、不再整屏重绘；若加载的同时底层页面也变了（如目录页点刷新、切到字体标签扫描字库、菜单打开着点「下一篇」），逐像素校验会发现遮罩区域外有变化，自动退回整屏无闪刷新。

<p align="center">
  <img src="docs/screenshots/home.png" width="200" alt="书架">
  <img src="docs/screenshots/channels.png" width="200" alt="板块">
  <img src="docs/screenshots/list.png" width="200" alt="目录">
  <img src="docs/screenshots/reader.png" width="200" alt="阅读页">
</p>
<p align="center">
  <img src="docs/screenshots/reader_menu.png" width="200" alt="阅读菜单">
  <img src="docs/screenshots/font_picker.png" width="200" alt="字体设置：字号">
  <img src="docs/screenshots/font_weight.png" width="200" alt="字体设置：粗细">
  <img src="docs/screenshots/fontface.png" width="200" alt="字体设置：字体">
</p>

> 说明：以上截图由本地测试夹具驱动预览生成，仅用于展示界面样式与排版；图中榜单标题、来源、时间均为**测试夹具数据（非线上实时榜单）**，真机内容以设备实际联网请求为准。

<p align="center"><sub>书架（线框风格 + 黑边徽标）· 板块（描边切换按钮与格子）· 目录（每页 10 条）· 阅读页（纯黑正文 + 页脚页码）· ⋯ 菜单（含「字体设置」）· 字体设置：字号（60%–150%）/ 粗细（细–特粗）/ 字体（内置 / 字体文件夹 / Kindle 系统）</sub></p>

## 功能

- **书架**：应用名《新闻》，书库封面为 600×900 的 Kindle 标准封面（`tools/make_cover.py` 生成：黑色圆角方块里一张折角报纸 logo + 标题「新闻」）。入口：腾讯新闻 · 热榜（50 条）/ 腾讯新闻 · 板块（26 个）/ 今日头条 · 热榜（50 条）/ 今日头条 · 板块（25 个）/ 离线文章。
- **51 个板块全部放出**：两来源顶部 Tab 切换，每页最多 12 个，底部 `‹ 上一页 · 1 / 3 · 下一页 ›`。
  - 腾讯新闻 26 个：要闻、国际、军事、财经、科技、AI、股票、理财、汽车、房产、教育、健康、体育、NBA、足球、电竞、娱乐、电影、电视剧、游戏、数码、科学、历史、育儿、北京、上海。
  - 今日头条 25 个：热点、财经、科技、体育、娱乐、军事、国际、健康、教育、历史、美食、旅游、育儿、游戏、美文、房产、三农、养生、媒体、股票、健身、星座、法律、时尚、家居。
- **目录**：每条显示 `序号 + 标题（单行省略）+ 来源 · 时间 · 热度`（微头条/话题带标记），**每页固定 10 条**，行高按屏幕高度均分；底部 `‹ 上一页 · 页码 · 下一页 ›`，还有下一页时末尾有「加载更多…」行。头条频道是文章/微头条混合流，整页无新内容时自动续翻去重。
- **阅读页**：标题 → 来源/时间/热度/讨论/阅读 → 分隔线 → 导读 → 段落（中文避头尾折行、英文按词折行）；顶栏只有 `‹ 目录` 和右上 `⋯`，**页码居中放在页脚**（`1 / 27`），正文排版自动为其留白。
- **阅读菜单（右上 `⋯`）**：上一篇 · 下一篇（**切换文章**，直接打开上一篇/下一篇文章并从第 1 页开始，与当前翻到第几页无关）· 保存离线（已保存时右侧显示「已保存」）· **字体设置**（右侧显示当前 `100% · 常规` 摘要）；点菜单外或返回键关闭。
- **统一「字体设置」面板（v1.1.8）**：`⋯` → 字体设置，打开整页面板，顶部三个标签 **字号 / 粗细 / 字体**，三项设置合在一个面板里，切换设置即时生效、可连续调整，不用反复进出菜单；`‹ 返回`、返回键或点面板外关闭。三个设置统一写入 `data/settings.txt`（`reader_font`、`reader_weight`、非内置时 `reader_font_path`），重启自动恢复；任何改动都会按“整行匹配 → 前 3 字 → 按比例”的锚点重排并尽量停在你正在读的那一行。
  - **字号标签**：列出 **60% / 70% / … / 150% 共 10 档**，右侧用该档实际 px 与当前粗细渲染示例「新闻正文 Aa 123」，当前档带黑色圆角描边和「当前」徽标。
  - **粗细标签**：提供 **细 / 常规 / 中粗 / 粗 / 特粗 五档**，每档用当前字号渲染示例；选择后正文、导读、元信息立即按该字重重排（标题至少保持粗体，选「特粗」时标题同步特粗）。渲染方式：细 = Regular 笔画收细；常规 = Regular；中粗 = Regular + 1px 描边；粗 = 同族 Bold 变体（字体没有 Bold 时用描边模拟）；特粗 = Bold 变体 + 加粗描边。
  - **字体标签（v1.1）**：分页列出可用字体，每项显示**显示名**（去扩展名与 Regular/Bold/Medium 等后缀）和**来源 · 文件名**，当前项带「当前」徽标；点选后立即加载、重排并留在面板内。扫描顺序：
  1. **内置**：随包的思源黑体（Noto Sans SC Regular/Bold）。
  2. **字体文件夹**：`/mnt/us/newsreader/fonts`、`/mnt/us/fonts`、`/mnt/us/koreader/fonts`、`/var/local/fonts`（以及 `NEWSREADER_FONT_DIRS` 追加的目录），最多递归 3 层。
  3. **Kindle 系统**：`/usr/java/lib/fonts`、`/usr/share/fonts`、`/usr/local/fonts`、`/opt/amazon/ebook/fonts`。

  收录 `.ttf/.otf/.ttc`（TTC 取第 0 个字体），自动跳过文件名带 bold/italic/oblique 的变体与损坏文件，并校验含中文字形「新」；同目录下同族 Regular + Bold 自动配对，供「粗」「特粗」使用，没有 Bold 时用 Regular 模拟。字体文件丢失或加载失败则回退内置字体。**缺字回退**：所选字体缺某个字（如 `‹`）时，该字自动用内置思源黑体渲染，不会出现方框。
- **刷新机制（v1.1 起，v1.1.2 / v1.1.5 / v1.1.6 / v1.1.7 加固）**：每次进入「热榜」或任一「板块」都会清空旧列表并重新请求第一页（内存与本地都没有列表缓存）；每次列表请求都带唯一的 `_t=<时间><序号>` 防缓存参数与 `Cache-Control: no-cache` / `Pragma: no-cache` 请求头，正文与话题请求也带 no-cache，绕开中间缓存，保证拿到最新内容。目录页右上角显示「**HH:MM:SS 更新 · N 条**」——这是**本机发起请求并解析成功那一刻**的设备本地时间（精确到秒），同一分钟内重进两次也能看出时间不同；点按这行更新时间可**立即重新请求当前列表**。v1.1.7 起**停留在目录页不离开也会自动刷新**：主循环每 500ms 检查一次，距上次请求成功超过 10 分钟（对应腾讯榜单「每 10 分钟更新一次」）即静默重新请求第一页并原地替换列表、更新时间，失败则保留旧列表不打断阅读。启动脚本按系统 `date +%z` 导出 POSIX `TZ`（如 +0800 → `UTC-8`；v1.1.7 修正带分钟偏移的解析，如设备 `%z` 返回 `+0759` → `UTC-7:59`），修复静态 musl 取不到时区而按 UTC 显示（凌晨 03 点显示成 19 点）的问题；程序内若仍检测到 UTC 则按北京时间兜底。`data/run.log` 每次请求都会记录「请求列表 GET/POST <完整 URL，含 _t>」、「…重新请求成功：N 条，更新于 HH:MM:SS，首条：…，第10条：…」和启动时的「时区 TZ=… 本机 … UTC …」，可以直接逐条对照设备显示与日志。注意腾讯热榜接口自身标注「每 10 分钟更新一次」，置顶第 1 条可能长时间不变，而第 10 条等靠后条目每 10 分钟可能变化，核对时建议以同一次请求日志里的「第10条」为准。应用启动、从待机唤醒时同样清空内存中的列表与阅读状态，离线文章保留不变。
- **升级自动重启与启动加固（v1.1.2 + v1.1.3）**：KUAL 启动 / 书库《新闻》入口在启动前会先结束仍在运行的旧实例，覆盖新二进制后再点启动即可运行新版本。v1.1.3 修复「退出后重进第一下没反应、第二下才进入」：结束旧实例前先确认 `/proc/<pid>/cmdline` 确实是本程序（避免系统复用 PID 时误杀别的进程或刚启动的脚本自己），只结束验证通过的旧实例并轮询等待真退出（`SIGTERM` → 最多约 2 秒 → `SIGKILL`），过期 pid 文件直接清理不再 `sleep 1`；程序启动时用 `flock` 保证单实例（两次点按不会出现两个进程同时读触摸、抢画屏），启动即写 `data/pid`、正常退出时自己清理；收到 `SIGTERM` 立即退出（`poll` 可被信号打断）。`data/run.log` 记录每次书库入口触发、start.sh 入口、启动/结束旧实例、首帧耗时与退出 pid，便于排查「第一下没反应」发生在系统启动器层还是应用层（v1.1.4）。
- **待机唤醒（v1.1，v1.1.11 修正误判）**：主循环用 `CLOCK_BOOTTIME` 与 `CLOCK_MONOTONIC` 的差值识别设备休眠（差值 > 2 秒视为待机唤醒）；v1.1.11 起在 Linux 上强制走 `clock_gettime` 系统调用绕开 vDSO（PW4 内核 4.1 的 vDSO `CLOCK_BOOTTIME` 会周期性跳变约 4295ms，原先被误判为"唤醒"导致浏览目录时自动闪回书架并整屏闪刷），并同时检查 `CLOCK_REALTIME` 与 `CLOCK_BOOTTIME` 多走的时长是否一致（±1 秒内），单个时钟异常跳变直接忽略；真唤醒后丢弃当前界面与阅读位置、回到书架并整屏带闪刷新（`GC16 -f`），解决唤醒后白屏。
- **纯黑文字 + 线框风格**：墨水屏上所有文字统一纯黑（灰度 0）；书架卡片、板块格子、板块切换按钮等一律白底 + 灰色圆角描边（200），不用大面积灰底块；首页「腾 / 头」徽标为黑边黑字方框；板块切换按钮与字体设置面板的三个标签均以「黑粗边 + 粗体」表示选中、「灰细边 + 常规」表示未选中；字体设置里选中的字号/粗细/字体行同样用黑色圆角描边标出（无灰底），「当前」小药丸也是黑边黑字。
- **翻页**：点正文 / 左滑 / 物理右方向键翻下一页；到本文末页自动进入下一篇（列表末尾且还有更多时自动加载下一页）。右滑 / 物理左方向键回翻，第 1 页再往前切换上一篇。
- **离线保存**：菜单点「保存离线」→ 写入 `data/offline/<来源_编号>.html`（自包含样式，电脑/KOReader 也能看）、同名 `.txt`（本应用重开用）和 `index.tsv`，之后在书架「离线文章」里离线阅读、连续翻篇。
- **触摸与按键**：evdev 单点 + MT 协议 B，支持左右滑手势与物理翻页/返回键。

### 操作对照

| 操作 | 触摸 / 按键 |
|---|---|
| 打开卡片 / 板块 / 目录条目 | 点按 |
| 板块、目录翻页 | 点底部上一页/下一页，或左/右滑，或物理左/右键 |
| 阅读翻页 | 点正文 / 左滑翻下一页，右滑回上一页；或物理左/右键 |
| 切换文章 | `⋯` → 上一篇 / 下一篇；或到本文末页再点正文/左滑进入下一篇，第 1 页再往前/右滑进入上一篇；或目录条目 |
| 打开阅读菜单 | 阅读页右上角 `⋯`；点菜单外或返回键关闭 |
| 字体设置 | `⋯` → 字体设置 → 顶部切「字号 / 粗细 / 字体」标签，点任一项立即生效并留在面板；`‹ 返回` 或返回键关闭 |
| 选择字号 / 粗细 | 字体设置面板 → 字号标签点 60%–150% 任一档；粗细标签点 细 / 常规 / 中粗 / 粗 / 特粗；可连续调整 |
| 选择字体 | 字体设置面板 → 字体标签点任一项立即应用；底部「上一页 / 下一页」翻页 |
| 刷新列表 | 重新进入热榜 / 板块即自动重新请求 |
| 待机唤醒 | 无需操作：自动回到书架并整屏刷新 |
| 返回上一层 | 左上 `‹ 目录` / `‹ 书架`，或物理返回键；在书架按返回键退出 |
| 关闭加载/错误弹层 | 点任意处或 OK/返回键 |

## 架构

```
触摸/按键 → evdev（input.c）→ 状态机 App（app.c）
                                ├─ 取数/解析（net.c → 内置 mbedtls HTTPS, sources.c, text.c, json.c）
                                ├─ 排版分页（font.c + stb_truetype, ui.c, 打开文章时一次性预排为 RPage 数组）
                                ├─ 离线存储（store.c → data/offline/*.html + *.txt + index.tsv）
                                └─ 渲染 → Canvas 8 位灰度（canvas.c）→ FBInk 刷新（fb.c）
```

- **直写 `/dev/fb0`**：mmap 帧缓冲，支持 8bpp 灰度以及 16/32bpp。
- **墨屏刷新走 FBInk CLI**：应用内所有跳转、启动首帧、翻页、设置面板、弹层用 **REAGL 无闪整屏重绘**（每 10 次交互插一次 REAGL 整屏重绘清残影）；**「加载中」遮罩用区域刷新**：`fbink -W <mode> -s top=<y>,left=<x>,width=<w>,height=<h>` 只刷居中提示框那一块（默认波形 `REAGL`，可用 `NEWSREADER_LOADING_MODE` 换 `DU` / `GL16` / `GC16` 等；Kindle 上 FBInk 不做区域旋转换算，坐标与帧缓冲像素一致）；只有**待机唤醒**用 `GC16 + -f` 整屏带闪刷新，彻底清掉唤醒白屏/旧残影。PW4 真机上 `DU` 整屏 `-s` 不会更新画面；`GC16` 即使不带 `-f` 也是闪刷波形，体感仍会闪屏，所以整屏不用。局部刷新的安全前提是遮罩外像素与上一帧完全一致：应用保存上一帧画布快照，逐像素校验通过才局部刷新，否则退回整屏无闪刷新。
- **零运行时依赖**：静态 ARM 可执行文件（仅 libc/libm）+ 随包字体；内置 mbedtls 3.6.2 HTTPS 客户端与 Mozilla CA 根证书，设备没有 `curl` 也能联网。
- **预分页**：打开文章时一次性切页（标题/元信息/分隔线/导读/段落 → `RPage` 数组），翻页零重排、零网络；改字号、粗细或字体才重排一次并保留阅读位置。

## 安装（预编译包）

下载 [Releases](https://github.com/koukanana/kindle-news-reader/releases) 里最新的 `newsreader-kindle-v1.1.12.zip` 并解压，得到：

```
newsreader/                → 拷到 Kindle 根目录 /mnt/us/newsreader/
extensions/newsreader/     → 拷到 /mnt/us/extensions/newsreader/
documents/新闻.sh          → 拷到 /mnt/us/documents/
```

（通过 USB 连接 Kindle 后，这些路径就是磁盘根目录下的同名文件夹。）

前提与检查：

1. Kindle 已越狱并装有 **KUAL**（用于从菜单启动/停止应用）。
2. **FBInk 已随包内置**（`newsreader/bin/fbink`，v1.1.12 起），**不需要安装 KOReader**；启动脚本优先使用它，缺失时再依次回退 `/mnt/us/koreader/fbink`、`/mnt/us/extensions/fbink/bin/fbink`、`/usr/local/bin/fbink`、`/usr/bin/fbink` 与 `PATH`，也可用 `NEWSREADER_FBINK` 指定。内置的 `fbink` 只依赖系统 `libc/libm`（`/lib/ld-linux.so.3`），拷走即可单独运行。
3. 预编译包已内置 HTTPS，无需设备上有 `curl`。

使用：在 Kindle 上打开 **KUAL → 新闻 · 启动**，屏幕出现书架；KUAL → **新闻 · 停止** 结束进程。也可以从书库打开《新闻》（KUAL 扩展安装后书库里的脚本电子书，封面即 `icon.png`）。如果书库封面/书名是旧的缓存，重启一次 Kindle 即可刷新。

SSH 方式（不经过 KUAL）：

```sh
sh /mnt/us/extensions/newsreader/bin/start.sh
tail -f /mnt/us/newsreader/data/run.log   # 日志：屏幕规格、fbink 路径、启动信息
```

### 环境变量

| 变量 | 作用 |
|---|---|
| `NEWSREADER_HOME` | 数据目录（默认应用目录下 `data`；离线文章在 `$HOME/offline/`） |
| `NEWSREADER_FONTS` | 字体目录（默认 `<应用目录>/fonts/noto`） |
| `NEWSREADER_FONT_DIRS` | 额外扫描的字体文件夹（冒号分隔），追加在默认的字体文件夹列表之前；供测试或自定义目录用 |
| `NEWSREADER_APPDIR` | 应用根目录（默认由可执行文件路径推断） |
| `NEWSREADER_FB_DEV` | 帧缓冲设备（默认 `/dev/fb0`） |
| `NEWSREADER_FBINK` | `fbink` 可执行文件路径（默认优先 `<应用目录>/bin/fbink`，随包内置） |
| `NEWSREADER_PAGE_MODE` | 应用内无闪刷新波形，默认 `REAGL`（PW4/Rex 无闪整屏重绘）；可试 `GL16` / `GC16`（支持度与闪屏表现因机型而异） |
| `NEWSREADER_FULL_MODE` | 待机唤醒的整屏刷新波形，默认 `GC16`（配合 `-f` 闪刷；启动首帧与应用内跳转不使用） |
| `NEWSREADER_LOADING_MODE` | 「加载中」遮罩局部刷新使用的波形，默认 `REAGL`（无闪、保留灰度字抗锯齿）；可试 `DU`（最快、可能残影/丢灰度） / `GL16` / `GC16` |
| `NEWSREADER_TOUCH_SWAP=1` | 触摸 X/Y 对调（触摸轴与显示方向不一致时用） |
| `NEWSREADER_TOUCH_INV_X=1` / `NEWSREADER_TOUCH_INV_Y=1` | 反转触摸 X / Y 轴 |
| `NEWSREADER_SHOT_DIR` / `NEWSREADER_SHOT_MAX` | 排障用逐帧截图目录与上限（默认关闭，开启后每帧约多 150ms） |

## 从源码构建

### 路线 A：zig（推荐，单工具链全静态）

不需要安装 ARM 交叉工具链：zig 自带 musl 与编译器，直接交叉编译出静态 ARM 可执行文件（mbedtls 也一起编进去）。

```sh
# 安装 zig（0.17.1 实测；brew install zig 或从 ziglang.org 下载）
make kindle                      # 默认 arm-linux-musleabi -mcpu=cortex_a9（软浮点，适配 PW3/PW4 等旧固件）
make kindle-hf                   # FW >= 5.16.3 的硬浮点固件（arm-linux-musleabihf）
make probe                       # 可选：设备诊断探针 build/nr-probe（同 zig 编译）
make package                     # 打包到 dist/newsreader-kindle/
```

若 `zig` 不在 `PATH`：`make kindle ZIG=/path/to/zig`。

### 路线 B：koxtoolchain / GCC（用设备上的 curl）

```sh
git clone https://github.com/koreader/koxtoolchain.git
cd koxtoolchain && ./gen.sh kindlepw2     # 或 ./gen.sh kindlehf
export PATH="$PWD/x-tools/$(ls x-tools | head -1)/bin:$PATH"
cd -

./scripts/build_kindle.sh                 # 自动探测工具链；或 make kindle-gcc CROSS_COMPILE=arm-linux-gnueabi-
make package BIN=build/newsreader-native-gcc
```

此路线不带内置 HTTPS，运行时调用设备上的 `curl` 命令（多数 Kindle 固件自带 `/usr/bin/curl`）。也可以自行静态链接 libcurl：`make kindle-gcc CROSS_COMPILE=... KINDLE_DEFS=-DUSE_LIBCURL KINDLE_LIBS="-lcurl -lm"`（此时去掉静态链接）。

### 一键部署到已挂载的 Kindle

```sh
sh scripts/deploy_usb.sh                 # 默认 /Volumes/Kindle（macOS），或 KINDLE_VOL=/mnt/us
```

只覆盖 `newsreader/`、`extensions/newsreader/` 与 `documents/新闻.sh`，并清理旧版遗留的 `documents/今日热闻.sh`、`documents/热闻诊断.sh` 及其 `.sdr`。

## 宿主机测试与界面预览

无需 Kindle，直接在本机跑：

```sh
make test          # test_core（289 条断言）+ test_scripts（脚本行为 17 条）+ preview（221 条断言，输出 82 帧 800×1200 PNG 到 preview/）
make test-san      # 同上，开启 AddressSanitizer + UBSan
make preview       # 只重新生成预览截图
make live-check    # 联网冒烟：用内置 HTTPS 客户端走真实接口（腾讯热榜/频道/正文、头条热榜/频道/正文/微头条/话题）
make syntax-check  # 用 tests/stub 里的最小 Linux 头文件桩检查平台层 fb.c / input.c / main.c
```

`tests/preview.c` 用夹具假网络（按 URL/请求体路由到 `tests/fixtures/`）驱动真实状态机：书架 → 腾讯热榜（目录每页 10 条、第 10 条可点开）→ 阅读 → `⋯` 菜单开/关/点外关闭/返回键关闭 → **统一「字体设置」面板**：字号标签 80%/60%/150%/100% 连续调整与重排保位置、面板内切到粗细标签验证 细/常规/中粗/粗/特粗 五档即时生效与排版、切到字体标签（分页 10 条/页、内置项、跳过 Bold 变体、翻页、切到 SampleSong 并保位、切回内置、字体丢失回退）、`reader_font`/`reader_weight`/`reader_font_path` 落盘与重启读取 → **重进热榜/板块重新请求并显示新内容** → 菜单上一篇/下一篇直接切换文章（非末页也不翻页）与点按、滑动翻页 → 重新请求带唯一 `_t` 与 no-cache、目录记录本机 HH:MM:SS 更新时间、点右上角立即刷新 → 保存离线 → 离线重开 → 腾讯板块翻 3 页并点开「历史」→ 头条板块翻 3 页 → 头条财经 → 加载更多 / 滑动翻页 → 微头条 → 头条热榜话题聚合 → **断言应用内所有跳转/翻页/设置/弹层 `full=0`（不带闪），仅待机唤醒 `full=1`** → 断网错误弹层 → 返回键退出。

当前状态：`test_core 289 passed, 0 failed`；`scripts 17 passed, 0 failed`；`preview 221 passed, 0 failed`（82 帧）；ASan/UBSan 无报错无泄漏。

`tests/test_scripts.sh` 在临时目录用替换了路径的启动/停止脚本副本 + 假二进制运行（`NEWSREADER_PROC` 指向伪 `/proc` 供宿主机模拟），验证：pid 文件指向无关进程（PID 复用）时绝不误杀、真旧实例先结束后再启动、停止脚本只杀本程序，书库入口（前台）与 KUAL 入口（后台）两条路线一致。

## 已知限制

- **真机验证范围**：在 **Kindle PaperWhite 4**（1072×1448、8bpp 灰度帧缓冲、FBInk 为随包内置的 `/mnt/us/newsreader/bin/fbink`（取自 KOReader 分发版 FBInk，仅依赖系统 libc/libm）、触摸 `cyttsp4_mt` / `event1`）上验证了书架、热榜/板块目录、正文与翻页、51 个板块、离线保存/重开、纯黑界面、选择字号、`⋯` 菜单与页脚页码；v1.1 的选择字体、重进刷新与待机唤醒已通过宿主机全流程回放与渲染验证，真机行为（尤其各机型字体目录与唤醒时序）需实测确认。其它机型/固件（尤其是 16/32bpp 帧缓冲、硬浮点新固件）未逐一验证；触摸轴方向不一致时可用上表环境变量调整。
- **字体选择**：Kindle 系统字体目录因固件而异，找不到时可把 `.ttf/.otf/.ttc` 放到 `/mnt/us/newsreader/fonts/`（或 `/mnt/us/fonts/`、`/mnt/us/koreader/fonts/`）；TTC 只取第 0 个字体；单个字体文件上限 48 MB；字体面板最多列 80 项，按文件名排序。
- **待机唤醒检测（v1.1.11）**：依赖内核对 `CLOCK_BOOTTIME` 的支持；Linux 上走 `clock_gettime` 系统调用避开 vDSO 跳变，并用 `CLOCK_REALTIME` 交叉校验（两者多走时长需一致且 >2s），单钟跳变只记日志「忽略可疑时钟跳变」不切换页面；v1.1.12 起该类日志 60 秒最多记一行。若设备不支持 BOOTTIME（日志打印「BOOTTIME 不可用」），唤醒逻辑跳过、按普通唤醒处理。
- **刷新依赖 FBInk**：v1.1.12 起随包内置 `newsreader/bin/fbink`（GPL-3.0，见 `THIRD_PARTY_NOTICES.md`）；若该文件缺失且设备上也没有其它 FBInk，程序仍会写帧缓冲但屏幕不会及时刷新（日志有 `fbink 刷新失败`）。
- **接口是网页公开请求**：非官方开放 API，随时可能变更、限流或返回验证页；解析失败时会提示原因。仅供个人学习与阅读，请低频使用并遵守各平台条款。
- **字体体积**：`fonts/noto` 两份 OTF 合计约 16.8 MB；空间紧张时可只保留 Regular（此时「粗」「特粗」由常规体加描边模拟）。
- **功耗**：单线程同步取数，无后台轮询；不操作时阻塞在 `poll()` 上，不耗 CPU。
- **界面语言**：仅简体中文。

## 数据来源与接口

所有请求均为站点页面自身调用的公开接口，无需登录、不发送个人数据：

| 用途 | 请求 |
|---|---|
| 腾讯新闻 · 热榜 | `GET https://r.inews.qq.com/gw/event/hot_ranking_list?page_size=50` |
| 腾讯新闻 · 板块（20 个） | `POST https://i.news.qq.com/web_feed/getHotModuleList`（`channel_id` 如 `news_news_top`、`news_news_tech`、`news_news_fx`） |
| 腾讯新闻 · 板块（6 个：理财/电视剧/历史/育儿/北京/上海） | `POST https://i.news.qq.com/web_feed/getPCList`（首页 `forward:"2"`，第 2 页 `forward:"1"`、`is_local_chlid:"0"`；仅前两页有效） |
| 腾讯新闻 · 正文 | `GET https://view.inews.qq.com/k/<id>` |
| 今日头条 · 热榜 | `GET https://www.toutiao.com/hot-event/hot-board/?origin=toutiao_pc` |
| 今日头条 · 热榜话题聚合 | `GET https://api.toutiaoapi.com/api/trending/topic/<id>/?rank=51` + `/api/feed/topic_innerflow/v1/` |
| 今日头条 · 板块（25 个） | `GET https://i.snssdk.com/api/news/feed/v88/?category=<cat>&count=20&aid=13[&max_behot_time=…]` |
| 今日头条 · 正文 | `GET https://m.toutiao.com/article/<group_id>/` |

内容规则：腾讯只保留 `articletype == "0"` 的文字文章；头条混合流只保留 `cell_type 0` 且无视频的文章与 `cell_type 32` 的微头条（正文已在列表接口里，不再发请求），视频、推广、赛事卡片自动跳过。不存在的频道 ID 腾讯会静默回退成要闻、头条未知分类会回退成通用推荐流，因此板块清单只收录实测内容独立的频道。

## 目录结构

```
.
├── Makefile                  # 宿主机测试 / zig 交叉编译 / 打包
├── scripts/                  # build_kindle.sh（GCC 路线）、deploy_usb.sh（一键部署 USB）
├── src/
│   ├── main.c                # 入口：字体目录、帧缓冲、输入、事件循环与待机唤醒检测
│   ├── fb.c / fb.h           # /dev/fb0 写入 + FBInk CLI 刷新
│   ├── input.c / input.h     # evdev 触摸与实体按键
│   ├── app.c / app.h         # 状态机、取数流程、分页排版、字体/字号/粗细统一面板、界面渲染与浮层
│   ├── canvas.c / .h         # 8 位灰度画布、圆角矩形、PNG 导出（测试用）
│   ├── font.c / .h           # stb_truetype 光栅化 OTF/TTC + 字形缓存（5 档字重/描边）+ 字体目录扫描与 Bold 配对 + 缺字回退
│   ├── ui.c / .h             # 600×800 设计单位绘制、中文折行、省略号
│   ├── sources.c / .h        # 接口请求构造与列表解析（Feed 表、Cursor、板块清单）
│   ├── text.c / .h           # HTML 清洗、正文/微头条/话题解析、元信息行
│   ├── store.c / .h          # 离线 HTML / TXT / index.tsv 读写
│   ├── net.c / .h            # HTTP：内置 mbedtls 客户端（或 libcurl / curl CLI）
│   ├── http_native.c / .h    # mbedtls HTTPS 客户端（-DUSE_NATIVE_HTTP）
│   ├── ca_bundle.c / .h      # 内置 CA 根证书
│   └── json.c / .h, util.c / .h
├── vendor/
│   ├── mbedtls/              # Mbed TLS 3.6.2（Apache-2.0）
│   ├── stb_truetype.h        # 公有领域 / MIT
│   ├── cacert.pem            # Mozilla CA 证书包
│   └── fbink/                # FBInk 可执行文件（GPL-3.0）+ 许可全文，打包时复制到 newsreader/bin/fbink
├── fonts/noto/               # Noto Sans SC Regular/Bold OTF（SIL OFL 1.1）
├── tests/
│   ├── test_core.c           # 289 条解析/存储/工具/板块表/字体目录/粗细字形/全量请求防缓存/唤醒判定/圆角描边断言
│   ├── test_scripts.sh       # 17 条：启动/停止脚本行为测试（旧实例、过期 pid、误杀防护、fbink 查找优先级）
│   ├── preview.c             # 假网络驱动全流程，221 条断言 + 82 帧 PNG（含局部刷新区域外像素一致性校验）
│   ├── fixtures/             # 公开接口响应样本
│   └── stub/linux/           # 宿主机语法检查用的最小 Linux 头文件桩
├── tools/
│   ├── make_cover.py         # 生成 600×900 封面 icon.png（Pillow）
│   ├── live_check.c          # 联网冒烟
│   └── probe.c               # 设备诊断探针 nr-probe
├── package/                  # 分发文件（KUAL 扩展、启动脚本、书库脚本、封面）
├── docs/screenshots/         # README 截图
├── LICENSE                   # MIT
└── THIRD_PARTY_NOTICES.md    # 第三方组件许可
```

## 许可证与致谢

- 本项目代码以 [MIT License](LICENSE) 发布。
- 第三方组件：Mbed TLS（Apache-2.0）、Noto Sans SC（SIL OFL 1.1）、stb_truetype（公有领域 / MIT）、Mozilla CA 证书包（MPL-2.0），详见 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)。
- 架构思路参考 [Isword-weread](https://github.com/snill5/isword-weread-kindle)（未公开源码，仅按公开说明用纯 C 复刻）；热榜接口方案参考 [imsyy/DailyHotApi](https://github.com/imsyy/DailyHotApi)（MIT）。
- 本项目与腾讯、字节跳动、Amazon、KOReader、微信读书均无关联。
