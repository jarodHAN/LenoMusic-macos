# LenoMusic macOS 移植说明（v0.2.11 · Intel x64）

## 结论

桌面文件夹里的 `LenoMusic-v0.2.11-linux-x64/LenoMusic-linux-x64` 是 **LenoLang 语言**（C 实现的字节码 VM）用 `leno -p --onefile` 打包的 Linux ELF 单文件：
`leno_vm`（Mach-O/ELF 宿主）+ 内嵌的 7 个原生库（SDL3 / SDL3_ttf / sdl3_native / image_native / libcurl / crypto_native / miniaudio）+ 图标 + `.lenb` 字节码。
它**本身不能直接改名/转换**成 macOS 程序（ELF ≠ Mach-O），但 LenoMusic 的 `.leno` 源码是开源的（Apache-2.0），且源码里已经预留了 `_os() == "macos"` 分支。

因此走的是「**重新为 macOS 编译整套运行时与原生库，再运行同一份 LenoMusic 源码**」的路线——业务逻辑与界面 100% 是原版代码，没有重写。

## 交付物（本目录）

| 路径 | 说明 |
| --- | --- |
| `LenoMusic.app` | macOS 应用（Intel x64），双击即用；内含单文件可执行 `Contents/MacOS/LenoMusic`（9 MB，内嵌 6 个 dylib + 28 个图标资源） |
| `LenoMusic-macOS-x64-v0.2.11.zip` | 上述 `.app` 的压缩包（保持权限与 bundle 结构） |
| `bin/musicdl` | 命令行版单文件（搜索 / 下载 / 只下歌词），用法与原版一致：`./musicdl -n 1 -o ~/Music 周杰伦 晴天` |

首次运行会自解包到 `~/Library/Caches/LenoMusic/pack/<hash>/`（原版设计，不污染应用目录）。

> 签名说明：单文件打包是在 `leno_vm` 尾部追加数据，`codesign` 的严格校验不通过，所以 `.app` 是**未签名**的。
> 本机（Intel）直接双击/`open` 已实测可运行；拷到别的 Mac 若被 Gatekeeper 拦，右键 → 打开，或 `xattr -dr com.apple.quarantine LenoMusic.app`。
> 要分发给其他机器（尤其 Apple Silicon）需：构建 arm64/universal 版本 + Apple Developer ID 签名与公证。

## 实测结果（本机 Intel macOS）

- GUI 启动、界面渲染（字体/图标/圆角/抗锯齿）：正常，截图见 `../shots/`（`main.png`、`search.png`）
- 多音源搜索（酷我 / 网易云 / 酷狗 / QQ / 音乐库）：正常，`周杰伦 晴天` 返回 80 首
- 酷我无损直链解析 + 整首下载：`有何不可 - 许嵩.flac` 28,414,034 字节，`afinfo` 校验为合法 FLAC（44.1 kHz / 立体声 / 241.8 s）
- 歌词下载（.lrc / .lrcx）：正常
- miniaudio 播放引擎：版本 0.11.24，`hasVorbis=true`，`quickPlay` 成功
- 原仓库 `test/` 下 24 个离线回归脚本：**全部通过**（含并行分片下载 19/19）
- 原生层模块测试：`LenoCrypto`（test_crypto_vectors）、`LenoImage`（test_image）、`LenoSDL3`（test_sdl3_native）全部通过

## 改了什么（LenoLang 仓库，工作副本 `../LenoLang`）

### 1. 新增 macOS 原生库（`build/leno_module/*/lib/mac/`）

| 库 | 来源 | 说明 |
| --- | --- | --- |
| `SDL3.dylib` | 源码编译（上游 3.4.20，Cocoa/Metal/CoreAudio） | `-DCMAKE_OSX_ARCHITECTURES=x86_64` |
| `SDL3_ttf.dylib` | 源码编译（3.2.2，内置 freetype + harfbuzz） | install name 改为 `@loader_path/SDL3.dylib` |
| `sdl3_native.dylib` | **自行用 C 重写**（`native-src/LenoSDL3/src/sdl3_native.c`） | 27 个渲染辅助函数（SDF 圆角蒙版、AA 线段/扇形/三角形、渐变、裁剪、文本折行等），按 LenoSDL3 自带参考实现与字节级测试还原，`test_sdl3_native` 全过 |
| `image_native.dylib` | **自行用 C 重写**（`native-src/LenoImage/src/image_native.c`） | 基于 stb_image / stb_image_write：解码/编码、缩放（box/双线性/最近邻）、裁剪翻转旋转、blit、绘制、灰度反色、EXIF 方向；`test_image` 全过（GIF 动图与 WebP 未实现） |
| `crypto_native.dylib` | **自行用 C 重写**（`native-src/LenoCrypto/src/crypto_native.c`） | CommonCrypto 提供 MD5/SHA/HMAC/AES-CBC/PBKDF2，自实现 AES-GCM、ChaCha20、Poly1305、AEAD、TEA 家族、RC4、Vigenere、HKDF；`test_crypto_vectors` 全过（RC5/Speck 未实现，LenoMusic 不用） |
| `miniaudio.dylib` | 用仓库历史中的 `miniaudio_dll.c` + `miniaudio.h` + `stb_vorbis.c` 直接编译 | 播放/解码正常 |

> 作者从 2026-11-20 起把 `LenoMoudleSrc/`（原生源码）移出了公开仓库，所以 `sdl3_native` / `image_native` / `crypto_native` 三个桥接层只能按 `.leno` 里的 FFI 声明与模块自带测试重新实现；SRC 在 `native-src/` 下可复查。
> `libcurl` 直接复用 macOS 自带的 `/usr/lib/libcurl.4.dylib`（dyld 共享缓存），打包时不内嵌。

### 2. 为加载器补 macOS 分支（12 个文件）

- `LenoSDL3/lib/sdl_core.leno`：`libDir/libPath/libBare` 支持 `macos → mac/<base>.dylib`
- `LenoSDL3/lib/sdl_font.leno`：macOS 默认字体链（`Hiragino Sans GB.ttc` → `STHeiti Medium.ttc` → `PingFang.ttc` → `Arial Unicode.ttf`），回退字体与 `createFontAuto` 同步
- `LenoMusic/lib/music_core.leno`、`LenoCrypto/lib/crypto_fast.leno`、`LenoImage/lib/image_native.leno`：原生库路径 `mac/*.dylib`
- `LenoWeb/lib/web_curl_core.leno`：加载 `/usr/lib/libcurl.4.dylib`
- `LenoWeb/lib/web_charset.leno`：iconv 回退到 `/usr/lib/libiconv.dylib` / `libSystem`
- `LenoSDL3/leno.toml`、`LenoImage/leno.toml`、`LenoCrypto/leno.toml`、`LenoMusic/leno.toml`：补 `mac = "lib/mac/..."` 声明（打包器据此内嵌）
- **`LenoWeb/lib/web_net.leno`（上游通用 bug 修复）**：
  - `_applyHeaders()` 在空表时现在会 `CURLOPT_HTTPHEADER = NULL` 真正清空句柄头表（原实现"不碰 handle"）
  - `downloadAttempt()` 下载前剔除 `_headers` 中残留的 `Range:` 头
  - 根因：直链探测 `link_ok()` 用同一个 client 发过 `Range: bytes=0-63`，随后 `downloadResume` 整首下载沿用该头 ⇒ 只拿到 64 字节就被当成"下载成功"。修复后 27 MB FLAC 完整落盘（4 秒）。

### 3. 修复「搜索框输入后不能删除」（macOS 退格失效）— 2026-12-26

- **现象**：在搜索框输入文字后按 Backspace / Delete 无反应，不能删除字符。
- **根因（纯 C SDL3 探针 + 事件日志实证）**：macOS 下窗口注册时调用了 `SDL_StartTextInput`，此后 SDL3 的 Cocoa 后端把每个 keyDown 都交给输入法桥 `SDL3TranslatorResponder`。**退格在组合态为空时也会触发 `unmarkText`，而 `unmarkText` 无条件执行 `clearPendingKey()`**，于是 `Cocoa_HandleKeyEvent` 末尾的 `sendPendingKey()` 什么也不发 —— 应用既收不到 `SDL_EVENT_KEY_DOWN(sc=42 BACKSPACE)`，LenoSDL3 也不处理 `SDL_EVENT_TEXT_EDITING`（0x302），退格被彻底吞掉。Windows/Linux 后端无此路径，所以只在 macOS 暴露。
- **修复**（`../native-src/upstream/build/leno_module/LenoSDL3/src/sdl3/src/video/cocoa/SDL_cocoakeyboard.m`）：
  - `-unmarkText` 先记录 `hadMarkedText`；**只有确实存在组合态**时才 `clearPendingKey()` 并发送 `SDL_SendEditingText("",0,0)`；组合态本就为空时保留 pending key，`sendPendingKey()` 照常发出 `SDL_EVENT_KEY_DOWN`。
  - 修复后的行为（`ime_probe` 实测）：组合态为空按退格 → `KD sc=42` + `KU sc=42`；拼音组合中按退格 → 仍由输入法消费（`EDIT start=0 text=[]`，不误删文字）；组合态结束后再按退格 → 正常删除。
  - 重新编译 `build-mac/` 的 SDL3 → `lib/mac/SDL3.dylib`（再次 `install_name_tool -id @loader_path/SDL3.dylib`），重新 `-p --onefile` 打包并替换 `.app` 内可执行文件。
- **验证**：真实按键注入（CGEvent）在应用里输入 `abc` 连按 3 次退格清空；拼音 `nihao`（候选窗）→ 空格上屏「你好」→ 退格删成「你」；截图 `../shots/backspace_fixed.png`。单文件缓存按 payload 哈希分目录，新构建会自动换新目录（旧目录由 GC 回收），无需手工清缓存。

### 4. 工具链（本机）

- LenoLang 编译器：`LenoLang/build/leno`（`CC=clang bash build.sh`，LenoLang 0.5.1）
- VM 运行时：`LenoLang/build/leno_vm`（`CC=clang bash build_vm.sh`）
- cmake/ninja 仅装在受管 venv：`~/.workbuddy/binaries/python/envs/default/bin/`

### 5. macOS 应用风格视觉重构 — 2026-12-26

目标：从「换颜色」进一步做到界面结构、控件形态与图标都接近 macOS 原生应用（Music / App Store 风格）。

- **主题**（`LenoSDL3/lib/sdl_theme.leno` 新增 `macosTheme()`，应用改为 `setTheme(macosTheme())`）：
  - 窗口底 `#ECECEC`、卡片/表格纯白、侧栏 `#E8E8EB`、标题栏 `#F5F5F7` + 发丝线 `#D8D8DC`；
  - 文字 `#1D1D1F` / 次要 `#86868B` / 表头 `#6E6E73`；强调色 systemBlue `#007AFF`、系统绿 `#34C759`、红 `#FF3B30`、橙 `#FF9500`；
  - 次级按钮：白底 + 深字 + 细边 `#C9C9CE`（悬停/按下为淡灰）；禁用态统一褪为浅色 + 次要灰字。
- **标题栏**（`sdl_titlebar.leno` 新增 `macos: true` 模式）：左侧红黄绿三色灯（圆形、悬停显示符号，可点击关闭/最小化/最大化），窗口标题居中，右侧工具按钮改为 34px 圆角 pill 悬停。弹窗（下载窗口等）的 `dialogTitleBar` 一并启用居中标题与三色灯。
- **主界面结构**（`musicdl_gui.leno` / `search_page.leno`）：
  - 左侧 208px 来源/输出目录侧栏（音源复选框 + 底部输出目录与「选择目录」）；
  - 右侧主区：白底圆角搜索卡片（圆角搜索框 + 格式下拉 + 搜索主按钮 + 每源条数/未找到直链/重试隐藏）、操作行、圆角筛选框、白色无网格线结果表（`border: false`、无斑马纹、行高 30、列宽重排适配侧栏）、底部状态栏；
  - 底部独立播放条 `#F6F6F7`：新绘制的系统蓝圆形播放键（白图标）、SF 风格图标、蓝色圆角封面块（白音符，替代旧黑胶转盘）。
- **控件**：
  - `sdl_checkbox.leno` 增加 macOS 分支：未选白底细边圆角方框，选中 systemBlue 填充 + 白勾；
  - 表格去掉列竖线与外框（`border: false`）、圆角 9；下载窗口三张表格同样处理；
  - `sdl_progress.leno` 在 macOS 主题下进度条/进度格用 systemBlue（原为绿色）。
- **图标与 App 图标**：用 Pillow 重绘 `play/pause/prev/next/loop_all/loop_one/list/lrc/about/search/music(+play_white/pause_white)` 为透明底单色 SF Symbols 风格（128×128）；`index.png` 与应用 `.icns` 改为 macOS 圆角渐变蓝底 + 白色双音符（原图标备份在 `../orig-icons-backup/`）。
- **截图**：`shots/main.png`（空态）、`shots/search.png`（搜索结果）、`shots/settings.png`（设置浮层）、`shots/download_window.png`（下载窗口）。

### 6. 字体、按钮与初代 iPod 图标 — 2026-12-26

- **字体**：`sdl_font.leno` 新增 `macPingFangFont()`，按目录扫描 macOS 资产目录 `com_apple_MobileAsset_Font7/*/AssetData/PingFang.ttc`（不写死哈希路径），优先作为系统 UI 中文/西文字体；缺失时回退 Hiragino Sans GB / STHeiti。标题栏、侧栏分组标题、播放条歌名启用粗体字重（TitleBar 新增 `font_style` 选项）。
- **按钮**：macOS 主题下改为 Apple 风格 1px 轻接触阴影（取代旧 2px 深投影），悬停/按下时边框按次级/主按钮分别加深或提亮，禁用态边框 120 alpha；统一主/次按钮圆角、字号与高度（搜索 34 / 操作行 32 / 小按钮 26-28）。
- **输入框**：聚焦时绘制外圈淡蓝光晕 + 主描边（显式 `border_color` 不再压掉聚焦态）。
- **App 图标**：改用**初代 iPod** 主题——蓝色经典渐变圆角底板 + 白色 iPod 机身（液晶屏显示 `iPod / Music / Photos / Extras`、点击轮盘带 MENU / 上一曲 / 下一曲 / 播放暂停符号）。同时替换 `images/index.png`（512）与 `LenoMusic.app/Contents/Resources/AppIcon.icns`（由 1024 母版生成）；`shots/app_icon.png` 为 1024 母版。

### 7. Retina 高分屏渲染 + 苹方字重（字体发虚根修）— 2026-12-26

**根因**：窗口未启用 `SDL_WINDOW_HIGH_PIXEL_DENSITY`，SDL 按 1x 绘制、系统再放大 ⇒ Retina 屏上整窗文字发虚。启用该标志后又发现第二个坑：macOS 上**窗口刚创建时** `SDL_GetWindowDisplayScale` 仍返回 1.0（Cocoa 后端尚未回填 backingScale），渲染器密度落 1.0 ⇒ 整窗画进 2x 帧缓冲的左上角 1/4。

**修复**（`sdl_window.leno` / `sdl_font.leno` / `sdl_core.leno`）：
1. macOS 窗口创建加 `SDL_WINDOW_HIGH_PIXEL_DENSITY(0x2000)`，渲染器输出 = 物理像素（2x）；
2. `registerOnly()` 在 `SDL_SyncWindow` 之后用「物理像素 ÷ 逻辑像素」比值重算像素倍率（ground truth，不依赖 display scale 查询），同步 `ren.setDensity` 与 `fnt.set_ui_density` ⇒ 逻辑坐标系、事件坐标不变，只有渲染与文字栅格化按 2x 走；
3. 字体接入**苹方简体真实字重**：新增 `openFontFace()`（`TTF_OpenFontWithProperties` + face index），`PingFang.ttc` face 3 = SC Regular、face 11 = SC Semibold（粗体标题用真字重而非仿粗）；
4. 截图管线随倍率自动出 2x PNG（`readPixelsAt` 按 `_renderFactor` 换算）。

**排版微调**：搜索/筛选框占位文字改 Apple 三级灰 `#AEAEB2`。字号层级（13 正文 / 12 次要 / 11 辅助灰 + 粗体标题）与 Apple Music 一致。

**验证**：截图 1060×680 → **2120×1360（2x 物理像素）**，文字边缘锐利；关键回归（titlebar_actions / dl_window_open / table_source_row / search_filter / settings / player_state）全过；打包 .app 独立运行正常。

### 8. 按钮对比度与设置勾选对齐 — 2026-12-26

- **主按钮白字加粗**：`sdl_button.leno` 的 `apply_type` 对实心强调按钮（primary/danger/success）自动追加 `STYLE_BOLD`（macOS = 苹方 SC Semibold 真字重，face 11）——白字用常规字重在 systemBlue 上对比度仅 ~3.2:1，视觉发虚；加粗后与 Apple 填充按钮（Medium/Semibold 文字）一致。调用方显式传 `font_style` 时不会被覆盖（新增 `fontStyleExplicit` 判定）。覆盖「搜索 / 下载勾选 / 开始下载 / 保存 / 关于-关闭」5 个按钮。
- **设置勾选对齐**：设置浮层三个勾选框（歌词 / 封面 / 内嵌）原 `align: 1` 为水平居中，三行文字长短不一 ⇒ 方框逐行错位；改为 `align: 0` 左对齐并统一 `box: 16, gap: 7`（与搜索页、侧栏一致），三行方框与各行标签左边缘对齐。

### 9. 中西文分离 + 表头字号（Apple Music 字体体系）— 2026-12-26

按 Apple Music 的中文字体级联做了系统性重构（用户反馈「数字/英文难看 + 字号/字重/颜色整体不满意」）：

- **中西文分离**（`sdl_font.leno`）：macOS 下西文/数字改用系统 **San Francisco**（`/System/Library/Fonts/SFNS.ttf`），中文通过 `TTF_AddFallbackFont` 回退到**苹方简体**（face 3 = SC Regular / face 11 = SC Semibold），模拟 CoreText 的字体级联——Apple 中文界面里拉丁/数字自动用 SF、中文用苹方。新增 `Font.attach_fallback_face(path, faceIdx)`；`_attach_fallbacks` 在 SF 主字体时只挂 `Apple Color Emoji`（避免 Hiragino/Arial Unicode 抢在苹方 SC 前）。C 层实测：SF 缺中文、苹方 face3 回退渲染 795 非空像素 ✓。
- **表头字号**（`sdl_table.leno`）：新增 `header_font_size` 选项（0 = 跟随正文），表头用独立 Font 绘制；Apple 列头 11px 小灰字与 13px 正文拉开层级。结果表 / 下载窗口三张表都设 `header_font_size: 11`。
- 保留之前的苹方 SC 真字重（face 11 半粗）与主按钮加粗。

**验证**：SF+苹方回退在 SDL_ttf 层实测通过；静态检查零警告；关键回归（titlebar_actions / table_source_row / search_filter / settings / dl_window_open / player_state）全过；.app 打包后 2x 独立运行正常。

### 10. 回退中西文分离（字体方案修正）— 2026-12-26

上一轮「SF 西文 + 苹方中文」级联方案经用户反馈**回退**：SF 在相同 pt 下视觉比苹方小一号，中西文混排参差不齐；同时表头 `header_font_size: 11` 过小（用户反馈"字号变小看不清"）。本轮：

- **字体回退为纯苹方**（`sdl_font.leno` createFontAuto）：中文与西文/数字统一用苹方 SC（face 3 Regular / face 11 Semibold），同字号、基线一致，观感最整齐。Retina 2x 下清晰度无问题。
- **表头字号恢复 13px**：移除应用层 `header_font_size: 11`（框架的 `header_font_size` 选项保留，默认 0 = 跟随正文，未启用）。
- 保留：Retina 高分屏渲染、苹方 SC 真字重、主按钮文字加粗、设置勾选左对齐、占位文字三级灰。

**结论**：macOS 上统一用苹方（Apple 中文标准字体）+ Retina 清晰渲染，是最稳妥、最整齐的方案；SF 级联需 CoreText 的 metrics 对齐才能做好，SDL_ttf 手动混排会字号错位，故弃用。

### 11. 全选去重（防止重复下载）— 2026-12-26

`search_page.leno` 新增**按名称去重**的全选：点「全选」时同名歌曲只勾选「最优」那一首，其余跳过，避免多音源/多格式搜索时同名重复下载。

- `dedup_check_all()`：第一遍按名称（空名用 id 兜底）建 `名称 → 最优 songs 下标` 表；第二遍遍历显示行（含排序，走 `song_at` 映射）只勾选「是该名称最优」的行。
- `better_song(a,b)` 优先级：**无损（flac/ape/wav）优先 > 有直链优先 > 字节多优先**。
- 「全选」按钮改为调 `dedup_check_all()`（tooltip 说明）；「全不选」保持原样；表头复选框、`check_all()` 宿主接口不动。
- 实测：搜索「周杰伦 晴天」51 行 → 全选去重后勾选 35 首（16 首同名重复被剔除）。

**搜索触发**：搜索框输入**不自动搜索**——只有按回车或点「搜索」按钮才触发（`keywordEdit` 仅绑定 `on_enter`，无 `on_change`）；蓝色「搜索」按钮位于搜索框右侧格式下拉框旁。

### 12. 按钮字重改 Medium + 取消回车自动搜索 — 2026-12-26

- **按钮字重**（`sdl_font.leno` 新增 `STYLE_MEDIUM=0x10`，macOS 映射苹方 SC **Medium face 7**）：`sdl_button.apply_type` 对 primary/danger/success 的自动加粗从 `STYLE_BOLD`（Semibold，偏重显臃肿）改为 `STYLE_MEDIUM`（Apple 按钮常用字重）。
- **取消回车自动搜索**（`search_page.leno`）：移除 `keywordEdit.on_enter` —— 之前中文输入法按回车/空格上屏会误触发 `on_search`（用户反馈"输入名称就自动搜索了"）。现在**只有点「搜索」按钮才搜索**。
- 去重功能上轮已实现，本轮用**打包产物**复验：搜索「周杰伦 晴天」62 行 → 全选去重后 39 首（23 首同名剔除）✓。

## 重新构建（复现步骤）

```bash
# 1) 编译 LenoLang 编译器 + VM（macOS x86_64）
cd LenoLang && CC=clang bash build.sh && CC=clang bash build_vm.sh

# 2) 原生库已在 build/leno_module/*/lib/mac/，重新编译桥接层：
cd ../native-src/LenoSDL3/src && clang -dynamiclib -O2 -fvisibility=hidden -o sdl3_native.dylib sdl3_native.c -lm
cd ../../../LenoImage/src    && clang -dynamiclib -O2 -fvisibility=hidden -o image_native.dylib image_native.c -lm
cd ../../../LenoCrypto/src   && clang -dynamiclib -O2 -fvisibility=hidden -o crypto_native.dylib crypto_native.c
cd ../../../LenoMusic/src    && clang -dynamiclib -O2 -o miniaudio.dylib miniaudio_dll.c -lm -lpthread

# 3) 打包 GUI 单文件 + 命令行单文件
cd ../../../LenoMusic && ../LenoLang/build/leno -p --onefile musicdl_gui.leno
../LenoLang/build/leno -p --onefile musicdl.leno

# 4) 组装 .app（Info.plist / AppIcon.icns 见 ../dist/LenoMusic.app）
```

SDL3 / SDL3_ttf 的上游源码在 `../native-src/upstream/`（取自提交 `e2f2571` 的 `build/leno_module/LenoSDL3/src/`），本机构建目录为各自的 `build-mac/`。

## 已知限制

- 仅 **x86_64（Intel）**：本机是 Intel Mac；Apple Silicon 需再加 `arm64` 编译（clang 可 `-arch arm64` 交叉编译原生层与 SDL，LenoLang 本身按 `uname -m` 选择 FFI 后端，arm64 也有对应实现）。
- `.app` 未签名/未公证（原因见上）；`LenoMusic.app` 依赖系统自带 libcurl（macOS 11+ 均有）。
- `image_native` 未实现动图 GIF 逐帧解码与 WebP 解码；`crypto_native` 未实现 RC5/Speck——均不影响 LenoMusic 现有功能。
- 单文件打包器在 macOS 上仍会顺带产出 Linux 风格的 `.desktop` 入口（未使用，可忽略）。
- 中文输入法**组合中的拼音不会内联显示在输入框里**（LenoSDL3 未处理 `SDL_EVENT_TEXT_EDITING`；候选文字仍显示在系统候选窗中，空格/回车可正常上屏，上屏后退格删除正常）。
