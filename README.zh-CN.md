# QtBase — wangwenx190 维护的派生版本

[English](README.md) · 简体中文

本仓库是 [QtBase](https://github.com/qt/qtbase) 的派生版本。`custom3` 基于 Qt 上游的
`dev` 分支（本地以 `upstream` 跟踪），并包含下文列出的改动。本文着重说明本分支的功能和
兼容性差异。通用构建说明请参阅 [Qt 配置选项](https://doc.qt.io/qt-6/configure-options.html)。

## 图形与窗口启动

[ANGLE](https://github.com/google/angle) 将 OpenGL ES 调用转换为其他图形 API。本分支
集成了 ANGLE，但不附带其库文件。应用程序可在创建 `QGuiApplication` 或 `QApplication`
之前设置现有属性来启用 ANGLE：

```cpp
QCoreApplication::setAttribute(Qt::AA_UseOpenGLES);
```

- **Windows：** 使用动态 OpenGL 构建（`-opengl dynamic`）时，也可以设置
  `QT_OPENGL=angle`。部署时需提供与应用程序架构匹配、来自同一 ANGLE 构建的
  `libEGL.dll` 和 `libGLESv2.dll`。可通过 `QT_ANGLE_PLATFORM` 或
  `-platform windows:angle=<backend>` 选择 ANGLE 后端，后者优先。可选值为
  `d3d11`、`d3d9`、`warp`、`d3d11on12`、`vulkan` 和 `swiftshader`，实际可用的后端取决于
  ANGLE 的构建配置。未显式指定 OpenGL 实现且桌面 OpenGL 不可用时，动态 OpenGL 可尝试使用 ANGLE。
- **macOS：** 构建 Qt 时启用 `-feature-egl`，并将 `EGL_INCLUDE_DIR` 和 `EGL_LIBRARY`
  分别指向支持 Metal 后端的 ANGLE 头文件目录和 EGL 库。部署时需一并提供匹配的
  `libEGL.dylib` 和 `libGLESv2.dylib`。Cocoa 默认仍使用原生桌面 OpenGL。
  配置和部署细节见 [macOS 上的 ANGLE](src/gui/doc/src/angle-on-macos.qdoc)。
- **Linux（X11 和 Wayland）：** 构建 Qt 时启用 EGL，以及 XCB EGL 或 Wayland EGL 插件。
  可用上述应用属性或 `QT_OPENGL=angle` 显式选择 ANGLE。部署时使用来自同一次 ANGLE 构建的
  `libEGL.so` 和 `libGLESv2.so`，且该构建需启用 Vulkan 后端和目标窗口系统。
  将 `QT_OPENGL_DLL` 指向 ANGLE 的 `libEGL.so` 绝对路径，并确保动态加载器能找到其依赖。
  默认仍使用原生 OpenGL。显式选择 ANGLE 后，初始化失败不会回退到系统 EGL 或 GLX。
  在 X11 上，请通过 `DISPLAY` 指定目标服务器，确保 ANGLE 和 Qt 连接到同一显示服务器。
  详见 [Linux 上的 ANGLE](src/gui/doc/src/angle-on-linux.qdoc)。
- **OpenGL 属性冲突：** `Qt::AA_UseDesktopOpenGL` 和 `Qt::AA_UseOpenGLES` 最多只能设置一个。
  在 Windows、macOS 和使用 XCB 或 Wayland 的 Linux 上同时设置时，Qt 会记录严重错误并拒绝创建
  OpenGL 上下文，不会选用其中任一实现，也不会回退。这两个属性不用于选择 Qt Quick 的图形 API；
  如需让 Qt Quick 使用 ANGLE，请显式选择其 OpenGL 后端，例如设置 `QSG_RHI_BACKEND=opengl`。
- **Qt Quick 首屏背景：** 符合条件的不透明顶层窗口会在首个渲染帧之前，先在同一个原生窗口内显示
  `Window.color`。请在窗口显示前设置颜色；Qt 不会从 QML 子项推断背景。Windows 和 macOS
  在发送首次渲染暴露事件前绘制底色，选定的 QRhi 后端在同一窗口中呈现正式画面，覆盖底色。
  这不改变后端选择，只缩短用户看到窗口的时间，不加速 QRhi 初始化本身。使用光栅渲染的窗口、
  透明窗口和背景色超出标准 RGB 范围的窗口仍走常规显示流程。
- **Windows DWM 重定向：** Qt 不再设置 `WS_EX_NOREDIRECTIONBITMAP`，也不再支持原有的
  `QT_QPA_DISABLE_REDIRECTION_SURFACE` 环境变量。
- **Vulkan 诊断日志：** 不再为每次创建或重建交换链输出调试消息。

## 字体

- **Windows DirectWrite：** 初次加载时先注册字体族名称，按需加载字体样式和兼容名称；
  完整字体族查询仍包含兼容名称。
- **Windows GDI 和 FreeType：** 字体回退不再为了筛选平台的初始候选而请求完整字体族列表。
- **macOS Core Text：** 按需解析本地化字体族别名时，复用初次加载的字体族列表，
  不再向系统重复枚举。
- **Linux Fontconfig：** 先索引字体族名称和别名，之后只为实际请求的字体族加载字形和样式所需的
  元数据。X11 和 Wayland 共用此实现，仍支持应用字体和按书写系统回退。
- **字体回退：** 优先尝试显式指定的字体族和平台提供的回退候选；确实找不到匹配字体时，
  才按需请求完整字体族列表。

## 网络

- **`QKcpSocket`：** 基于 UDP 的可靠、有序字节流，提供顺序访问的 `QIODevice` 接口。
  发起端调用 `connectToHost()`，接收端调用 `acceptFromHost()`，会话 ID 由 Qt 自动处理。
  每个 socket 只服务一个已知 UDP 对端。默认使用 KCP 的低延迟 Turbo 模式，MTU 和收发窗口可调。
- **内置 KCP：** [上游 C 源码和 MIT 许可证](src/3rdparty/kcp)直接纳入 QtBase，
  不使用 Git 子模块，也不要求单独安装 KCP。
- **KCP 可选加密：** 在构建和运行环境支持 DTLS 时，`connectToHostEncrypted()` 和
  `acceptFromHostEncrypted()` 通过 `QDtls` 加密，不会回退到明文。参见
  [API 文档](src/network/socket/qkcpsocket.cpp)和[示例](src/network/doc/snippets/code/src_network_socket_qkcpsocket.cpp)。
- **HTTP Zstandard 解码：** Qt Network 使用内置库处理 `Content-Encoding: zstd`，
  无需独立的系统 Zstandard 库。

## 压缩

- **内置 zlib：** Qt 始终构建并使用内置 zlib，不能禁用，也不能替换为系统库或外部 SDK。
- **内置 Zstandard：** Qt 始终使用内置的
  [Zstandard 1.6.0](src/3rdparty/zlib/zstd/qt_attribution.json)，不提供配置选项，也不包含旧版格式解码器。
  仅在工具链支持标记不可执行栈时，才启用 x86-64 汇编实现。
- **内置 LZMA：** 集成 [LZMA C SDK 26.06](src/3rdparty/zlib/lzma/qt_attribution.json)。
  Windows x64 使用兼容 MSVC 的工具链时启用 MASM 优化实现；其他配置使用 C 实现。
- **zlib 符号可见性：** QtCore 不导出内置 zlib 的符号。
- **内存压缩：** `qCompress()` 和 `qUncompress()` 默认使用声明了原始大小的 Zstandard 帧，
  与上游 Qt 基于 zlib 的格式不兼容。两者都可传入 `QCompressionAlgorithm::Lzma2` 处理标准
  XZ（`.xz`），或传入 `QCompressionAlgorithm::Lzma` 处理 LZMA-Alone（`.lzma`）。
- **流式压缩：** `qCompressStream()` 和 `qUncompressStream()` 可在已打开的
  `QIODevice` 之间分块处理 Zstandard、LZMA 和 LZMA2 数据。
  详见[流式 API 文档](src/corelib/io/qcompression.cpp)。
- **PDF 兼容性：** PDF 数据流仍使用 zlib。
- **着色器包兼容性：** Qt 既能读取基于 zlib 的上游 `.qsb` 文件，也能读取本分支生成的
  Zstandard 着色器包。
- **MIME 数据库：** 内置数据库默认采用 Zstandard 压缩。
- **Android 部署：** Qt 生成的 Android 部署配置默认启用 Zstandard。

## 资源

- **默认压缩：** 所有 `rcc` 格式默认使用 Zstandard 级别 3。
- **LZMA1：** `--compress-algo lzma` 在格式版本 3 和 4 中使用 LZMA SDK 的紧凑两字节属性布局。
  版本 1 和 2 仍写入 LZMA-Alone；已有的 LZMA-Alone 资源仍可读取。
- **LZMA2：** `--compress-algo lzma2` 在格式版本 3 和 4 中写入带 CRC64 校验的 XZ。
  `QResource::compressionAlgorithm()` 用 `Lzma2Compression` 与 `LzmaCompression` 区分两种算法。
- **上游兼容性：** 上游 Qt 不支持 LZMA 或 LZMA2 资源，也不支持版本 4 资源包。如需兼容上游 Qt，
  请使用版本 3 或更早的格式，并选择目标运行时支持的算法，例如 `--compress-algo zlib`。
- **构建集成：** CMake 和 qmake 的资源构建辅助逻辑不再根据系统 Zstandard 功能检测结果加入 `--no-zstd`。

### 打包和提取超过 4 GiB 的资源

默认资源格式仍为版本 3。处理超过 4 GiB 的资源时，请为**外部 `.rcc` 资源包**显式选择版本 4，
以使用 64 位大小和偏移量。打包和提取均按块处理，不需要将整个文件载入内存。假设 `assets.qrc`
定义了 `:/assets/large.dat`：

```sh
rcc --binary --format-version 4 -o assets.rcc assets.qrc
rcc --extract :/assets/large.dat -o extracted-large.dat assets.rcc
```

- **CMake 打包：** 向 `qt_add_binary_resources()` 传入 `OPTIONS --format-version 4`。
- **运行时注册：** 通过 `QResource::registerResource()` 按文件名注册版本 4 资源包。
  Qt 通过内存映射读取这些资源包；超过 4 GiB 的资源包需要 64 位进程。
- **运行时解压：** 用 `QResource::writeUncompressed()` 将压缩条目分块解压并写入可写设备。
  `QFile` 和 `QResource::uncompressedData()` 仍会将整个压缩条目解压到内存。

压缩阈值、临时磁盘空间与按区域设置提取资源的说明见
[Qt 资源系统文档](src/corelib/doc/src/resource-system.qdoc)。

## 平台、部署与构建

- **Windows 窗口样式：** 标准窗口样式设置不再向有边框的顶层窗口、对话框和工具窗口
  添加 `WS_POPUP`。
- **Windows 事件投递：** Windows 平台插件同步投递原生窗口几何变化和暴露通知。
- **Direct2D：** 不再构建独立的 Windows Direct2D 平台插件。
- **可重定位部署：** 应用启动前设置 `QT_FORCE_LOAD_PLUGINS_FROM_CORE_DIR=1`。当 Qt 根据
  QtCore 共享库的位置推导安装前缀时，此设置会将 QtCore 所在目录直接用作安装前缀。包括已配置的
  插件路径在内的相对安装路径均以该前缀为基准解析。
- **Clang 优化：** 当 LLVM Clang 或 Apple Clang 与链接器支持时，Qt 的共享库、插件和工具在优化构建中
  启用完整链接时优化（Full LTO）、全程序虚表优化和未使用虚函数消除。Android 默认保留体积优化，
  仍需显式指定 `-ltcg`；静态库和 Debug 构建保留原有默认设置。
- **MSVC：** 调整优化和代码生成参数。
- **MinGW：** 链接静态运行库时，同时传入 `-static` 和 `-Bstatic`。
- **第三方库优化：** MSVC 共享库构建不再强制关闭内置第三方目标的跨过程优化。
- **安全加固：** 禁用部分上游默认加固设置，包括 MSVC 的 Control Flow Guard（CFG）和
  CET 兼容性选项，以及适用平台的内部 FORTIFY、栈保护和 RELRO 设置。
- **跟踪：** 不提供 Qt 跟踪点插桩的配置选项，也不构建插桩代码、生成工具或跟踪插件。
- **覆盖率：** 不提供或构建基于 CMake 的覆盖率插桩，包括 Qt Test 自覆盖率。
- **Windows 构建脚本。** 运行 [`python build_test.py`](build_test.py) 可交互选择构建配置，输出按编译器和架构保存在 `build-test` 目录。

## 许可

请参阅 [LICENSES](LICENSES) 以及源码和内置第三方组件中的许可声明。
