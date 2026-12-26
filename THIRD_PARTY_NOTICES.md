# 第三方组件与许可声明

本项目源代码以 [MIT License](LICENSE) 发布。随仓库分发的第三方组件如下，各自保留原许可：

| 组件 | 位置 | 许可 | 说明 |
|---|---|---|---|
| **Mbed TLS 3.6.2** | `vendor/mbedtls/`（许可全文 `vendor/mbedtls/LICENSE`） | Apache License 2.0 | 内置 HTTPS 客户端（`src/http_native.c`），不依赖设备上的 `curl` |
| **stb_truetype.h** | `vendor/stb_truetype.h` | 公有领域 / MIT（见文件头） | TrueType/OpenType 字形光栅化，用于渲染 Noto Sans SC OTF |
| **Noto Sans SC** Regular / Bold | `fonts/noto/NotoSansSC-*.otf`（许可全文 `fonts/noto/LICENSE`） | SIL Open Font License 1.1 | 界面与正文字体（思源黑体） |
| **Mozilla CA 证书包** | `vendor/cacert.pem`，嵌入为 `src/ca_bundle.c` | Mozilla Public License 2.0 | 取自 curl 项目的 CA 根证书，用于 HTTPS 证书校验 |
| **FBInk**（`fbink` 可执行文件，取自 KOReader v2026.07.1 的 Kindle 分发版） | `vendor/fbink/fbink`（许可全文 `vendor/fbink/COPYING`），打包到 `newsreader/bin/fbink` | GNU GPL v3.0 | 向 Kindle 墨水屏控制器发送刷新请求（`src/fb.c` 只通过命令行调用：`fbink -W <waveform> [-f] -s`）；源码见 <https://github.com/NiLuJe/FBInk> |

## 接口与内容

- 新闻内容来自**腾讯新闻**与**今日头条**的公开网页接口（站点自身页面调用的请求，无需登录），本项目不存储、不分发其内容；接口地址与字段含义参考了 MIT 许可的 [imsyy/DailyHotApi](https://github.com/imsyy/DailyHotApi) 的公开实现。
- `tests/fixtures/` 中的 JSON / HTML 是抓取自上述公开页面的一次性响应样本，仅用于离线测试解析与界面渲染，版权归原站点所有。
- 本项目与腾讯、字节跳动、Amazon、KOReader、微信读书均无关联；仅供个人学习与阅读使用，请遵守各平台条款并低频访问。
