# Qt Base 定制版

本仓库是 [Qt SDK](https://github.com/wangwenx190/qt-sdk) 的基础模块。`upstream` 跟踪 [Qt Base 的 dev 分支](https://github.com/qt/qtbase/tree/dev)，`custom3` 在此基础上维护以下改动。配套的 Qt 模块、资源工具和第三方库由 SDK 固定版本。

**迁移现有应用时，优先核对压缩数据格式、资源包版本和部署机器的 CPU。** 本分支改变了默认压缩格式，增加了上游运行时无法读取的资源格式，也提高了部分构建的指令集要求。

## 内置库来源

自行引入的源码和 Qt 随附的 zlib 按官方开发分支同步，选取 Qt 需要的文件。各目录的 `qt_attribution.json` 记录实际提交，版本号沿用源码声明，后续更新以分支头为准。保留 Qt 的符号导出、命名隔离、独立构建及平台适配。Zstandard 和 LZMA SDK 与 zlib 共用构建目标，在 Qt Core 的软件物料清单中单独登记这两项，便于追溯各自的版本和许可。

| 组件 | 官方开发分支 | 当前源码 |
| --- | --- | --- |
| zlib | [madler/zlib develop](https://github.com/madler/zlib/tree/develop) | [来源记录](src/3rdparty/zlib/qt_attribution.json) |
| Zstandard | [facebook/zstd dev](https://github.com/facebook/zstd/tree/dev) | [来源记录](src/3rdparty/zlib/zstd/qt_attribution.json) |
| LZMA SDK | [ip7z/7zip main](https://github.com/ip7z/7zip/tree/main) | [来源记录](src/3rdparty/zlib/lzma/qt_attribution.json) |
| Little CMS | [mm2/Little-CMS master](https://github.com/mm2/Little-CMS/tree/master) | [来源记录](src/3rdparty/lcms2/qt_attribution.json) |
| KCP | [skywind3000/kcp master](https://github.com/skywind3000/kcp/tree/master) | [来源记录](src/3rdparty/kcp/qt_attribution.json) |

## 元对象查找

`moc` 为至少有八个属性或八个方法的静态元对象分别生成只读名称索引，通过元对象预留的指针引用。表中存放桶边界和按声明顺序排列的相对编号，避免每次按名称读写属性、查找信号槽或调用方法时扫描所有成员。沿继承链查找只计算一次名称哈希。候选仍按原顺序核对实际名称、方法种类和签名，保留重载、遮蔽和哈希冲突时的行为。小列表和运行时生成的元对象继续顺序查找。要为现有应用生成索引，需要用更新后的 `moc` 重新构建。

## 属性绑定

浮点属性及其绑定区分正零和负零。依赖表达式可能通过取倒数或读取符号位观察到这种变化，因此切换符号时写入新值并通知观察者，重复设置相同符号的零仍会跳过。线程测试通过当前线程新建的绑定存储读取对照状态，在正式版 SDK 上也能验证对象迁移，无需导出测试专用函数。

## 图形后端与窗口显示

### ICC 颜色管理

- 在 Qt Gui 内部静态链接 [Little CMS 2.20 开发版](src/3rdparty/lcms2/qt_attribution.json)。保留配置文件和转换引擎所需的源码、许可与构建设置，省去工具、示例、插件、PostScript、CGATS 文本解析及独立的半精度转换模块。Qt 负责像素解包和透明度处理。
- 任一端使用复杂的 ICC 元素列表时，优先用 Little CMS 建立感知转换，不能建表时保留 Qt 原有转换。常见矩阵和传递曲线默认继续使用 SIMD，避免窄化扩展范围。应用可通过 `QColorSpace::transformationToColorSpace` 的新重载选择感知、相对色度、饱和度或绝对色度意图，并选择黑点补偿。显式请求无法建立时会输出警告。配置文件的有效性和输入输出方向仍由 Qt 判定。
- 同一颜色变换在单色和分块图像处理间共享已建好的转换管线，禁用可变的末像素缓存，便于多线程处理扫描线。整数输出限制在可表示范围，浮点输出保留扩展值。处理 CMYK 时在墨量百分数和归一化分量间转换。
- CMYK 图像填充和单像素读写直接保留四个分量，解决绘图引擎无法填充该格式以及经 RGB 中转改变黑版的问题。

### 减少 QRhi 重复命令

Direct3D 11、Direct3D 12、Vulkan 和 OpenGL 在同一次渲染过程中记录已提交的视口、深度范围和裁剪矩形，跳过参数完全相同的设置，减少 CPU 录制和驱动调用。开始新的渲染过程或结束外部绘制时清空记录。Direct3D 12 和 Vulkan 还区分自定义裁剪与依据视口生成的默认裁剪，避免切换图形管线后沿用错误的区域。

Direct3D 和 Vulkan 按渲染过程保存目标尺寸，边界内的裁剪矩形直接通过，减少重复查询和边界计算。Direct3D 11、Vulkan 和 OpenGL 的 CPU 命令列表从较小容量起步，按比例扩容以减少复制。连续低占用后释放大容量存储，避免偶发复杂帧长期占用内存。

### 通过 ANGLE 使用 OpenGL ES

为让应用在不同窗口系统上复用 OpenGL ES 渲染代码，本分支将 ANGLE 接入 Qt 的上下文创建、窗口表面、离屏渲染和函数解析流程。应用可在创建 GUI 应用对象前设置 `Qt::AA_UseOpenGLES`。Qt Quick 仍单独选择渲染后端，要通过 ANGLE 渲染还需选择 OpenGL。

| 平台 | 改动与用途 |
| --- | --- |
| Windows | 动态 OpenGL 构建可以显式选择 ANGLE，也可在桌面 OpenGL 不可用时尝试 ANGLE。平台插件支持选择后端，便于在硬件加速和软件渲染之间切换。SDK 配套的 [ANGLE 分支](https://github.com/wangwenx190/angle/tree/custom) 提供 D3D11 和 WARP。 |
| Windows 部署 | 既可在运行时加载配套的 EGL 和 GLES DLL，也可将 ANGLE 静态链接到 Windows 平台插件。静态版本直接查询 ANGLE 的函数表，部署时无需这两个 DLL。 |
| macOS | Cocoa 增加基于 EGL 的上下文和窗口表面，可使用 ANGLE 的 Metal 后端运行 OpenGL ES。默认仍使用原生桌面 OpenGL。详见 [macOS 平台说明](src/gui/doc/src/angle-on-macos.qdoc)。 |
| Linux | X11 和 Wayland 可显式选择带 Vulkan 后端的 ANGLE。通过指定的 EGL 库解析相关函数，避免把系统 EGL 和 ANGLE 的对象混用。默认仍走原生路径。详见 [Linux 平台说明](src/gui/doc/src/angle-on-linux.qdoc)。 |

在这些平台上，同时要求桌面 OpenGL 和 OpenGL ES 会导致上下文创建失败。Linux 显式选择 ANGLE 后，初始化失败也不会自动切换到系统 EGL 或 GLX。这样应用能及时发现选择冲突或部署错误，避免实际渲染后端偏离配置。

### 减少首帧前的空白与闪烁

- **Qt Quick 首屏。** Windows 和 macOS 会在符合条件的不透明顶层窗口首次显示时，先用窗口自身的 `color` 绘制背景，随后让首个渲染帧覆盖它。这样可以在图形设备初始化期间尽早显示正确底色。透明窗口、光栅窗口和超出标准 RGB 范围的颜色仍走原有流程，避免错误填充。
- **Windows 窗口曝光。** 显式清空启动背景色，避免空列表赋值选中全局颜色重载，导致窗口首次显示或再次显示时收不到曝光事件，Qt Quick 也无法开始绘制。
- **Windows 窗口管理。** 调整有边框的顶层窗口、对话框和工具窗口的样式，避免额外设置 `WS_POPUP`。保留 DWM 重定向，移除 `QT_QPA_DISABLE_REDIRECTION_SURFACE` 开关。窗口几何变化和暴露通知改为同步投递，让 Qt 在开始绘制时获得当前窗口状态。
- **渲染实现与诊断。** 停止构建独立的 Windows Direct2D 平台插件，减少需要维护的窗口实现。内置的 3D mipmap 计算着色器字节码改为可跨编译单元共享的常量，并关闭频繁出现的 Vulkan 交换链重建调试消息，减少重复数据和日志干扰。

## 字体加载与字形回退

字形距离场的配置在第一次读取时进行线程安全的初始化，供 Qt Quick 并行生成字形时共享。

完整枚举系统字体会拖慢首次文字显示，尤其是在安装了大量字体的机器上。本分支把字体族发现、样式加载和穷尽式回退分成不同阶段。

- **Windows。** DirectWrite 先登记字体族名称，按需加载样式和兼容名称。普通字体查询不再触发全部 GDI 位图字体的枚举。使用 GDI 或 FreeType 时，首轮回退也不再为筛选候选而请求完整字体列表。
- **macOS。** Core Text 解析本地化别名时复用首次加载的字体族列表，避免重复向系统枚举。
- **Linux。** X11 和 Wayland 共用的 Fontconfig 实现先索引字体族、别名和厂商信息，再按请求加载样式及匹配所需的元数据。这样仍可处理应用字体和不同书写系统的回退。
- **候选匹配。** 优先检查显式指定的字体、应用设置和平台候选。只有这些候选都无法提供字形时，才补充完整列表。分别缓存两阶段的结果，并保留已有字形索引。查询具体候选时禁止静默替换成另一字体，按书写系统查找首选字体时则保留相应的匹配规则。
- **位图字体覆盖范围。** Windows 的部分位图字体报告的字符范围内实际存在空缺。单字符查询和整段文字映射都会向 GDI 核实字形是否存在，避免把缺失的字符当作有效字形而过早结束回退。

## 网络传输

- **可靠 UDP 字节流。** Qt Network 新增 [QKcpSocket](src/network/socket/qkcpsocket.cpp)，通过顺序访问的 `QIODevice` 接口提供可靠、有序的双向传输。每个套接字面向一个已知对端，自动处理会话标识，默认采用低延迟模式，允许调整 MTU 和收发窗口。应用可以沿用 Qt 的读写及信号机制，无需自行管理 KCP 协议状态。
- **协议依赖与加密。** 将 [KCP 源码及许可](src/3rdparty/kcp) 随模块一起维护，避免额外安装或拉取依赖。具备 DTLS 支持时，双方可以使用加密连接。请求加密后若握手失败，连接不会降级到明文。参见[使用示例](src/network/doc/snippets/code/src_network_socket_qkcpsocket.cpp)。
- **HTTP 解压。** 始终使用内置 Zstandard 解码采用 zstd 内容编码的响应，让不同安装环境具备一致的 HTTP 解压能力。

## 压缩库与数据格式

### 统一压缩依赖

Qt 固定构建内置 zlib、Zstandard 和 LZMA SDK，通过私有目标向需要它们的模块提供依赖。这样，构建工具和运行库使用相同的编解码实现，构建结果不再取决于系统安装了哪些版本。

- 移除系统 zlib 和外部 Zstandard 的选择及查找逻辑，同步调整配置帮助、持续集成、CMake 和 qmake。Qt GUI、内置 FreeType 和 libpng 直接使用 Qt 的压缩库，系统 libpng 不再自动启用。移除 FreeType、PNG 和 SQLite 对系统 zlib 的额外依赖声明。
- 为 zlib 增加独立编译方式，允许 ANGLE 在 Qt Core 构建前复用同一份源码，避免循环依赖。
- 内置 Zstandard 关闭旧格式解码，隔离内部哈希符号，在非 Android 平台启用多线程支持。仅当工具链支持不可执行栈标记时使用 x86-64 汇编解压实现。
- LZMA 在支持 MASM 的 Windows x64 构建中采用汇编优化，其他构建使用 C 实现。XZ 和 LZMA2 的流式封装使用单线程处理，以配合同步设备读写。

### 应用和工具的数据交换

| 用途 | 变化与原因 |
| --- | --- |
| 内存压缩 | `qCompress()` 和 `qUncompress()` 默认使用记录原始大小的 Zstandard 帧，便于直接确定输出容量。**默认格式与上游 Qt 的 zlib 封装不互通。** 还可显式选择 LZMA-Alone 或采用 XZ 容器的 LZMA2。 |
| 流式读写 | 新增 [qCompressStream 和 qUncompressStream](src/corelib/io/qcompression.cpp)，可在两个已打开的设备之间分块处理三种算法，避免一次读入全部数据。 |
| PDF 和着色器 | PDF 数据流继续使用格式要求的 zlib。着色器加载器识别上游 zlib 和本分支 Zstandard 两种包，以便继续读取 Qt 内置着色器和上游工具生成的文件。 |
| MIME 数据和 Android 部署 | MIME 数据库默认用 Zstandard 压缩，Windows 源码树附带可用于精简 XML 数据的 XMLStarlet。Android 部署配置启用 Zstandard，让部署信息与运行库实际支持的算法一致。 |

## Qt 资源系统

资源编译器和运行时一起扩展，既能为普通资源选择压缩算法，也能处理超过 4 GiB 的外部资源包。

- **查询和枚举。** 资源注册表保存 1024 个路径查询结果和 128 个父目录查找结果，命中及未命中都能复用。完整路径、语言和地区决定文件匹配，目录保留各个资源包的注册顺序。注册或注销时统一切换索引代次。枚举直接使用已定位的目录节点，减少锁内重复遍历。修复旧版资源包挂到子目录后仍可从根路径访问的问题。
- **解压和读写。** 对解压后为 256 字节至 1 MiB 的资源，按资源包和节点共享解压结果，最近使用缓存的成本预算为 16 MiB。注销时清空缓存，私有映射写入前分离数据。未压缩的内置和内存资源可直接分段写入输出设备，避免经过临时缓冲区。文件引擎重新指定文件时清除旧映射与读取状态，允许越过末尾后重新定位。
- **默认行为。** `rcc` 默认仍生成版本 3 的资源，默认压缩算法改为 Zstandard，级别为 3。CMake、qmake 和 Android 打包流程不再根据系统库探测结果关闭 Zstandard，避免不同机器产生不同的默认格式。
- **LZMA 资源。** 版本 3 和 4 使用紧凑的 LZMA 属性布局，减少小资源的头部开销。版本 1 和 2 继续写入 LZMA-Alone，运行时也能读取已有的这种资源。LZMA2 使用带 CRC64 校验的 XZ 格式，运行时可区分两种算法。
- **大型资源包。** 新增仅用于外部二进制资源包的版本 4，以 64 位大小和偏移量突破原有范围限制。打包、按区域设置提取单个条目和运行时写出均可分块进行。运行时按文件名注册并映射资源包，超过 4 GiB 的包需要 64 位进程。要控制内存占用，可使用 `QResource::writeUncompressed()` 直接写入目标设备。
- **格式边界。** 版本 4 不支持 zlib，也不适用于生成 C++、Python 或两阶段编译输出。上游 Qt 无法读取版本 4 或本分支的 LZMA、LZMA2 资源。需要与上游交换资源时，应选用版本 3 或更早版本及目标运行时支持的算法。

完整的格式约束、压缩阈值和临时空间要求见[资源系统说明](src/corelib/doc/src/resource-system.qdoc)。

## 工具链与部署

- **CPU 基线。** 对支持的 GCC、Clang 和 Apple Clang 构建，x64 默认采用 x86-64-v3，ARM64 默认采用 Armv8.9-A。macOS 通用二进制分别设置两种架构的选项。统一基线让模块、工具和内置库可以使用同一代处理器指令，部署机器也必须支持相应指令集。
- **Clang 链接优化。** 在编译器和链接器支持时，为优化构建中的共享库、插件和工具启用完整 LTO 和全程序虚表优化，扩大跨编译单元的优化范围。显式启用和关闭跨过程优化的设置均传递给各优化配置。单独构建 Qt Base 时，静态库默认不强制包含 LLVM 中间代码，Android 也保留原有体积优化策略。
- **Windows 虚调用。** 其他支持的 Clang 构建可消除未使用的虚函数。clang-cl 下，外部 DLL 和原生目标文件中的实现对链接器可能不可见，因此关闭虚函数消除，并在将虚调用改成直接调用前核对实际目标。这解决了完整 LTO 下 `qtpaths` 和 `moc` 的崩溃。
- **MSVC 和 MinGW。** 启用扩展对齐存储，调整 MSVC 发布构建的函数与数据分段、跳转表、数学运算、并行优化和链接参数。允许内置第三方目标参与跨过程优化。MinGW 静态运行库构建同时约束编译器驱动和链接器的库选择，避免意外引入动态运行库。
- **加固选项。** 为采用本分支的优化和链接配置，停用了 Qt 内部的部分默认加固设置，包括 MSVC 的 CFG、异常延续保护和 CET 兼容性标记，以及适用平台的 FORTIFY、栈保护和 RELRO 等设置。依赖这些保护的部署环境需要单独核对实际编译和链接参数。
- **精简插桩。** 移除跟踪点和 CMake 覆盖率插桩配置，包括跟踪生成工具、插件和 Qt Test 自覆盖率。保留源码编译需要的空跟踪头文件，减少常规 SDK 构建的工具和依赖。
- **静态 ICU。** 在 Windows 上明确选择 SDK 提供的国际化、通用和数据三个静态库，并让 Qt Core 使用静态声明，避免 CMake 混入 Windows SDK 的同名导入库。
- **可重定位部署。** 启用 `QT_FORCE_LOAD_PLUGINS_FROM_CORE_DIR` 后，Qt 从共享库位置推导安装前缀时会直接采用 Qt Core 所在目录。插件等相对安装路径据此解析，便于将运行库和插件放在同一应用目录下。
- **指令集探测。** 修正 clang-cl 为测试程序传递 CPU 选项的顺序，避免全局基线覆盖探测专用的架构设置。这样能正确启用 Qt 的 SIMD 路径及依赖这些探测结果的 QML JIT。探测用的更高指令集只用于编译检查。
- **独立测试。** 测试数据位于源码目录顶层时明确安装到当前目录，避免 CMake 收到空目标路径而无法生成独立测试工程。资源编译器的逐字节测试显式指定输入文件使用 LF，避免 Windows 检出时多出回车。
- **构建与回归验证。** Windows 下可运行 [`python build_test.py`](build_test.py) 交互选择配置，也可用命令行参数执行无人值守构建。与 SDK 共用工具链初始化和 LLVM 参数，避免两套脚本逐渐偏离。补充压缩、资源编译与提取、KCP、OpenGL 后端选择、窗口首屏和字体回退的自动化测试，并更新构建配置测试和资源预期结果，用于检查工具与运行时行为是否一致。

[查看相对上游的完整差异](https://github.com/wangwenx190/qtbase/compare/upstream...custom3) · [Qt 许可声明](LICENSES/) · [第三方组件及其许可](src/3rdparty/)
