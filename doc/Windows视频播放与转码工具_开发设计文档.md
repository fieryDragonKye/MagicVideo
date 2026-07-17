# Windows 视频播放、转码与按帧导出工具——开发设计文档

> 本文档用于指导 Codex 在 Windows 环境下创建、编译、调试和打包一个基于 Qt 6 的桌面视频工具。
>
> 当前开发环境已经完成验证：Qt Widgets 测试工程可以在 Qt Creator 和 VS Code 中成功配置、编译并运行。

---


## 0. 最高优先级：工作区、权限与联网边界

本节约束的优先级高于本文档中的其他开发要求。Codex 在执行任何任务前必须先读取并遵守本节。

### 0.1 仅允许修改当前工作区

Codex 只能在 VS Code 当前打开的项目工作区内创建、修改、移动、重命名或删除文件。

允许操作的范围示例：

```text
${workspaceFolder}/
├─ .vscode/
├─ docs/
├─ assets/
├─ resources/
├─ src/
├─ tests/
├─ third_party/
├─ packaging/
└─ builds/
```

明确禁止：

- 修改、删除或覆盖当前工作区之外的任何文件；
- 向用户目录、桌面、下载目录、系统盘、Qt 安装目录等位置写入文件；
- 修改 `E:/Qt` 下的 Qt、MinGW、CMake、Ninja 或 Qt Creator 文件；
- 修改其他项目、其他仓库或其他工作区；
- 为了“方便”而把构建产物、脚本、依赖或临时文件写到工作区之外；
- 使用可能影响工作区之外内容的通配符删除命令。

可以读取工作区之外的工具版本和路径，例如查询：

```text
E:/Qt/Tools/mingw1310_64/bin/g++.exe --version
E:/Qt/Tools/CMake_64/bin/cmake.exe --version
```

但不得修改这些工具及其所在目录。

### 0.2 系统级操作必须先申请明确许可

凡是涉及操作系统、全局开发环境或管理员权限的操作，Codex 必须停止执行，先说明操作内容、原因、影响范围、风险和回退方式，等待用户明确同意后才能继续。

系统级操作包括但不限于：

- 修改系统或用户 `PATH`；
- 新增、删除或修改环境变量；
- 修改注册表；
- 请求管理员权限或触发 UAC；
- 安装、卸载或升级软件；
- 使用 `winget`、`choco`、`scoop`、全局 `npm`、全局 `pip` 等安装方式；
- 修改防火墙、网络代理、证书、服务、计划任务或启动项；
- 修改 PowerShell 执行策略；
- 写入 `Program Files`、Windows 系统目录或其他受保护目录；
- 修改 Git 全局配置，例如 `git config --global`；
- 修改 VS Code 用户级全局设置；
- 更改 Qt Creator、Qt Maintenance Tool 或系统编译器的全局配置。

未得到明确许可时，只能提供建议或命令草案，不能实际执行。

### 0.3 联网、下载和远程访问必须先列出网址并获批

任何联网访问或下载行为开始前，Codex 必须先向用户列出：

1. 完整网址或仓库地址；
2. 下载内容的名称和用途；
3. 预计保存到当前工作区的具体相对路径；
4. 预计大小（能够确认时）；
5. 来源是否为官方网站或可信仓库；
6. 许可证或分发注意事项（适用时）；
7. 将要执行的命令。

等待用户明确同意后，才允许进行下一步。

受此规则约束的操作包括但不限于：

```text
curl
wget
Invoke-WebRequest
Start-BitsTransfer
git clone
git submodule update
pip install
npm install
winget
choco
scoop
从浏览器或脚本下载 FFmpeg、图标、字体、库或工具
访问远程 API 获取文件
```

即使网址来自官方站点，也必须先获得许可。

所有获批下载的文件必须保存到当前工作区内；不得写到工作区外。下载完成后应报告实际文件路径，并在可行时校验哈希值。

### 0.4 不得绕过审批

当某一步需要许可时，Codex 必须停在该步骤，不得：

- 改用其他下载源绕过审批；
- 改用另一条命令完成同一系统级修改；
- 把操作拆成多个小步骤规避询问；
- 默认推断用户已经同意；
- 因为之前允许过类似操作，就自动允许本次操作。

每次新的网址、下载内容或系统级修改均需单独说明并取得许可。

### 0.5 申请许可时的固定格式

Codex 应使用以下格式申请：

```text
【需要你的许可】
操作类型：联网下载 / 系统设置修改 / 工作区外写入（后者原则上禁止）
操作目的：
目标网址或设置项：
计划执行的命令：
写入位置：
影响范围：
潜在风险：
回退方式：

请回复“允许”后我再执行；在此之前我不会进行该操作。
```

---

## 1. 项目目标

开发一款面向 Windows 桌面的轻量视频工具，主要功能包括：

1. 打开本地视频并播放、暂停。
2. 显示视频路径。
3. 显示视频格式、编码、分辨率、帧率、时长、当前帧和总帧数。
4. 支持将视频转换为指定格式、帧率和分辨率。
5. 支持 720p、1080p、2K、4K以及自定义分辨率。
6. 当目标分辨率高于源视频时，显示清晰的质量和性能风险提示。
7. 支持保存指定单帧，例如“第 5 帧”。
8. 支持保存连续帧范围，例如“第 6～10 帧”。
9. 界面显示的帧号与导出时使用的帧号必须保持一致。
10. 后期能够扩展到 Linux，但第一版优先完成 Windows 版本。

---

## 2. UI 参考图

![视频播放与转码工具黑金 UI 参考图](assets/ui/ui_mockup_black_gold.png)

UI 图仅作为布局和视觉参考，**禁止直接将整张参考图设置为窗口背景或覆盖在控件上**。所有按钮、输入框、进度条、信息卡片和播放器区域都必须使用真实 Qt Widgets 控件实现。

实现时优先保证：

- 功能完整；
- 信息层级清楚；
- 黑金主题具有辨识度，但不牺牲文字可读性；
- 低配置电脑上运行流畅；
- 窗口缩放后布局不重叠；
- 中文、空格和特殊字符路径正常工作。

### 2.1 黑金主题实现要求

主题以静态 QSS 和轻量资源为主：

- 主背景使用深黑、炭黑或深灰渐变；
- 主强调色使用低饱和金色；
- 关键按钮可使用轻量金色渐变；
- 卡片采用细金色描边和适度圆角；
- 悬停、按下、禁用和选中状态必须清楚区分；
- 风险提示仍使用橙色或琥珀色，成功状态可使用绿色；
- 文字与背景必须保持足够对比度；
- 不使用持续动画、实时模糊、全窗口毛玻璃或大范围动态阴影；
- 避免为每个控件创建 `QGraphicsDropShadowEffect`；
- 不把 2K/4K 大图作为常驻窗口背景。

### 2.2 图标与资源规范

Codex 可以在当前工作区内生成简洁的 SVG 控件图标，例如：

```text
assets/icons/
├─ play.svg
├─ pause.svg
├─ stop.svg
├─ previous.svg
├─ next.svg
├─ volume.svg
├─ mute.svg
├─ folder.svg
├─ snapshot.svg
├─ convert.svg
├─ export.svg
└─ fullscreen.svg
```

要求：

- 图标采用统一的黑金简洁线性风格；
- SVG 必须由 Codex 在工作区内创建，不依赖联网即可完成；
- 通过 Qt Resource System 打包，创建 `resources/resources.qrc`；
- 使用 `:/icons/...` 路径加载；
- 优先使用 SVG，保证高 DPI 下清晰；
- 不从不明网站复制图标；
- 如确实需要联网下载图标、字体或其他素材，必须先列出完整网址、许可证、用途和保存路径，得到许可后才能下载；
- 第一版软件主 Logo 可以使用工作区内生成的临时 SVG，占位 Logo 不得冒充正式品牌资产；
- Windows `.ico` 多尺寸应用图标可在发布阶段再制作。

---

## 3. 固定技术栈

### 3.1 开发环境

| 项目 | 固定方案 |
|---|---|
| 操作系统 | Windows 10 / Windows 11 x64 |
| Qt | Qt 6.11.1 |
| UI 框架 | Qt Widgets，不使用 QML |
| 媒体播放 | Qt Multimedia + Qt MultimediaWidgets |
| 编译器 | MinGW-w64 13.1.0 64-bit |
| C++ 标准 | C++17 |
| 构建系统 | CMake 3.30.5 |
| 构建工具 | Ninja 1.12.1 |
| 视频处理 | FFmpeg + ffprobe |
| IDE | VS Code + Codex；Qt Creator作为辅助 |
| 打包 | windeployqt + Inno Setup |

### 3.2 当前开发机工具路径

```text
Qt：
E:/Qt/6.11.1/mingw_64

C 编译器：
E:/Qt/Tools/mingw1310_64/bin/gcc.exe

C++ 编译器：
E:/Qt/Tools/mingw1310_64/bin/g++.exe

CMake：
E:/Qt/Tools/CMake_64/bin/cmake.exe

Ninja：
E:/Qt/Tools/Ninja/ninja.exe
```

### 3.3 工具链约束

当前电脑的系统 `PATH` 中还存在旧版 MinGW 8.1：

```text
g++ --version → 8.1.0
```

本项目必须使用 Qt 自带的 MinGW 13.1：

```text
E:/Qt/Tools/mingw1310_64/bin/g++.exe
```

禁止：

- 使用系统默认的 `g++`；
- 使用 MinGW 8.1；
- 切换到 MSVC；
- 混用 MSVC 版 Qt 和 MinGW 编译器；
- 混用不同编译器生成的 C++ 库。


### 3.4 代码命名、逻辑复杂度与可学习性要求

本项目代码应以“简洁、直观、容易维护和方便学习”为优先目标。不得为了展示技巧而刻意使用复杂写法、过度抽象或堆叠设计模式。

#### 3.4.1 命名规范

命名应简洁、准确、能直接表达用途，避免无意义缩写、拼音缩写、过长名称或含糊名称。

统一建议：

| 对象 | 命名规则 | 示例 |
|---|---|---|
| 类、结构体、枚举类型 | 大驼峰 `PascalCase` | `MainWindow`、`MediaInfo`、`FrameExporter` |
| 函数、方法 | 小驼峰 `camelCase`，优先使用动词开头 | `openVideo()`、`updateProgress()`、`exportFrames()` |
| 函数参数、局部变量 | 小驼峰，名称直接表达含义 | `filePath`、`frameNumber`、`outputSize` |
| 类成员变量 | 必须使用 `m_` 前缀 | `m_player`、`m_videoPath`、`m_playButton`、`m_isPlaying` |
| 布尔变量 | 使用 `is`、`has`、`can`、`need` 等语义前缀 | `m_isPlaying`、`hasAudio`、`canExport` |
| 常量 | 使用清晰统一的常量命名 | `kDefaultVolume`、`kMaxFrameRange` |
| Qt 信号 | 描述已经发生的事件 | `videoOpened()`、`taskFinished()` |
| Qt 槽或事件处理方法 | 描述要处理的动作 | `onPlayClicked()`、`handleMediaError()` |
| 文件名 | 与主要类名保持一致 | `MediaProbeService.h/.cpp` |

类成员变量必须采用下面这种结构：

```cpp
class VideoPlayerController : public QObject
{
    Q_OBJECT

public:
    explicit VideoPlayerController(QObject *parent = nullptr);

private:
    QMediaPlayer *m_player = nullptr;
    QAudioOutput *m_audioOutput = nullptr;
    QString m_videoPath;
    bool m_isPlaying = false;
};
```

禁止使用下面这类难以理解的命名：

```cpp
int a;
QString str1;
bool flag2;
QObject *obj;
void doIt();
void processData2();
```

只有行业内非常通用的缩写才可以保留，例如：

```text
UI、FPS、PTS、URL、JSON、HTTP、FFmpeg
```

#### 3.4.2 函数与类的职责

- 一个函数只完成一个清晰任务；
- 一个类只承担一类核心职责；
- 函数过长时，应按照真实业务步骤拆分，而不是机械切割；
- 优先使用提前返回（guard clause）减少多层嵌套；
- 尽量避免超过 3 层的 `if/for/while` 嵌套；
- 避免把 UI、业务状态、文件处理和 FFmpeg 参数生成全部塞进 `MainWindow`；
- 不创建只有一行转发逻辑、没有实际价值的包装类或包装函数；
- 不为每个字段机械生成无意义的 getter/setter；
- 重复逻辑达到稳定且明确时再抽取公共函数；
- 暂时只出现一次、未来方向尚不确定的逻辑，不要提前过度抽象。

推荐使用清晰的步骤式流程，例如：

```text
校验输入
→ 整理参数
→ 启动任务
→ 接收进度
→ 处理成功或失败
→ 更新界面
```

不要把上述流程压缩成难以调试的单个超长函数、复杂 Lambda 链或多层回调。

#### 3.4.3 先理清逻辑，再进入下一步

Codex 在实现每个新模块前，应先完成以下工作：

1. 明确本轮输入、输出和状态变化；
2. 列出主要流程和异常分支；
3. 明确由哪个类负责，避免职责交叉；
4. 确认不会破坏已有帧号、播放状态和任务状态规则；
5. 如需求存在歧义，先说明理解和假设，等待确认后再继续；
6. 先完成最小可运行闭环，再增加扩展功能；
7. 当前阶段逻辑、编译和运行结果未确认前，不进入下一阶段。

不得为了赶进度，在逻辑尚未理清时一次性生成大量代码。

#### 3.4.4 控制代码冗余和复杂度

要求：

- 优先写直接、可读、容易调试的实现；
- 不使用晦涩模板技巧、宏元编程或不必要的泛型封装；
- 不把简单条件写成难懂的嵌套三元表达式；
- 避免重复转换、重复文件扫描和重复对象创建；
- 避免大量全局变量和单例；
- 资源所有权必须清楚，优先利用 Qt 父子对象机制和 RAII；
- 注释重点解释“为什么这样做”“边界条件是什么”“有什么风险”，不要重复翻译代码；
- 删除废弃代码，不长期保留大段注释掉的旧实现；
- 每轮修改后检查是否存在可以安全删除的重复代码，但删除前必须确认不会影响现有逻辑。

#### 3.4.5 设计模式的使用原则

可以使用合适的设计模式，但必须满足“确实降低复杂度”这一条件，不得为了展示设计模式而套模式。

本项目可能适合的模式包括：

- **Controller / 分层结构**：将播放器控制逻辑从 `MainWindow` 中拆出；
- **Strategy（策略模式）**：处理不同输出格式、分辨率策略或转码预设；
- **State（状态模式或明确状态机）**：管理转码、扫描、导出任务状态；
- **Factory（工厂方法）**：当后期确实存在多种任务或编码器创建逻辑时使用；
- **Observer（Qt 信号槽）**：传递状态、进度和结果。

使用设计模式前，Codex 必须说明：

```text
使用的模式：
解决的问题：
为什么普通实现不够清晰：
涉及的类和文件：
带来的好处：
新增的复杂度：
```

如果简单组合、普通函数或信号槽已经足够，就不要引入额外模式。

#### 3.4.6 异常和错误处理

可以使用 `try/catch`，但只用于确实可能抛出 C++ 异常的代码。Qt 常规 API 和 `QProcess` 错误优先通过返回值、错误状态和信号槽处理。

要求：

- 输入错误优先在任务启动前校验；
- 文件、进程和媒体错误应转换为清晰的用户提示；
- 不允许空的 `catch`；
- 不允许静默吞掉异常；
- 不要使用一个最外层 `catch (...)` 掩盖所有逻辑错误；
- 捕获异常后应记录必要上下文，并恢复到一致的 UI/任务状态；
- 对不会抛出异常的流程，不要为了形式强行套 `try/catch`；
- 如引入自定义 `Result`、错误码或异常类型，应保持数量少、职责清楚。

示例原则：

```cpp
try {
    // 仅放置真正可能抛出异常的调用。
} catch (const std::exception &error) {
    // 记录必要信息，并转换成用户可理解的错误。
}
```

#### 3.4.7 技术点学习说明

用户希望学习项目中实际采用的技术。每当引入新的语言特性、Qt 机制、设计模式或异常处理方案时，Codex 应在本轮报告中增加：

```text
本轮新增技术点：
技术点用途：
为什么在这里使用：
涉及文件和关键类：
可替代方案：
需要注意的风险：
建议学习顺序：
```

说明应围绕项目中的真实代码，不要复制大段泛化教程，也不要为了增加“技术点”而人为复杂化代码。


---

## 4. 技术职责边界

### 4.1 Qt 负责

- 主窗口和控件布局；
- 文件选择；
- 视频普通播放、暂停、音量和时间进度；
- 视频显示区域；
- 状态栏和错误提示；
- 转码任务的启动、停止和进度显示；
- 管理 `QProcess`；
- 展示视频元数据和导出结果。

### 4.2 FFmpeg / ffprobe 负责

- 读取视频编码、容器格式、分辨率、帧率、时长等信息；
- 转码和容器转换；
- 帧率转换；
- 分辨率转换；
- 单帧和连续帧导出；
- 精确帧扫描或帧索引；
- 输出转码进度。

### 4.3 OpenCV

第一版暂不加入 OpenCV。

只有未来增加以下功能时再引入：

- 绘制人框、骨骼点和检测结果；
- 图像裁剪；
- 图像算法分析；
- 特殊图像增强。

---

## 5. 播放与帧处理原则

### 5.1 第一版播放方案

使用：

```text
QMediaPlayer
QAudioOutput
QVideoWidget
```

Qt Multimedia 负责普通播放体验，FFmpeg 负责精确处理。

### 5.2 不能简单依赖“时间 × FPS”

下面的方式只能作为估算，不能作为所有视频的精确帧结果：

```text
当前帧 ≈ 当前播放时间 × 平均 FPS
总帧数 ≈ 视频时长 × 平均 FPS
```

原因包括：

- 视频可能是可变帧率；
- FPS 元数据可能不准确；
- 存在 B 帧和显示顺序变化；
- 时间戳可能不连续；
- 某些文件没有可靠的总帧数字段。

### 5.3 快速模式与精确模式

建议设计两级帧信息：

#### 快速模式

打开视频后立即读取元数据，并展示估算结果：

```text
当前帧：约 482
总帧数：约 2497
```

#### 精确模式

后台扫描视频并建立：

```text
显示帧序号 → PTS / 时间戳
```

扫描完成后更新为：

```text
总帧数：2495（精确）
```

精确扫描必须：

- 在后台执行；
- 显示进度；
- 支持取消；
- 不阻塞 UI；
- 扫描失败时允许继续普通播放。

### 5.4 帧号统一规则

用户界面从 **第 1 帧**开始编号：

```text
第1帧、第2帧、第3帧……
```

FFmpeg内部选择过滤器通常从索引 0 开始：

```text
n=0、n=1、n=2……
```

统一转换规则：

```text
内部索引 = UI帧号 - 1
```

例如：

```text
UI第5帧 → FFmpeg内部索引4
```

必须建立统一公共函数，不允许在各模块中随意手动减 1。

---

## 6. 主要功能需求

## 6.1 文件打开和路径显示

- 提供“浏览”按钮；
- 支持拖放视频文件；
- 显示完整路径；
- 提供“打开所在文件夹”；
- 支持中文、空格、括号和特殊字符路径；
- 最近一次打开目录可保存到配置中。

## 6.2 播放控制

第一版至少实现：

- 播放；
- 暂停；
- 停止；
- 时间进度条；
- 音量；
- 静音；
- 当前时间 / 总时长；
- 全屏可后续实现。

## 6.3 视频信息

展示：

- 文件名；
- 文件路径；
- 容器格式；
- 视频编码格式；
- 音频编码格式；
- 分辨率；
- 平均帧率；
- 时长；
- 当前帧；
- 总帧数；
- 是否为估算值；
- 文件大小。

## 6.4 视频转码

### 输出格式

第一版建议支持：

- MP4；
- MKV；
- AVI可作为后续扩展。

### 视频编码

- H.264；
- H.265可作为高级选项。

### 帧率

- 原始；
- 24；
- 25；
- 30；
- 50；
- 60；
- 自定义。

### 分辨率

- 原始；
- 1280×720；
- 1920×1080；
- 2560×1440；
- 3840×2160；
- 自定义。

### 尺寸策略

第一版默认：

```text
保持宽高比
```

后续可增加：

- 补黑边；
- 裁剪填充；
- 直接拉伸。

### 质量档位

建议：

| UI 档位 | FFmpeg preset示例 |
|---|---|
| 快速 | veryfast |
| 平衡 | medium |
| 高质量 | slow |

低配置电脑默认使用“快速”或“平衡”。

## 6.5 升分辨率风险提示

当目标宽度或高度高于源视频时，必须提示：

> 目标分辨率高于源视频。普通插值放大不会恢复原视频中不存在的真实细节，可能出现模糊、锯齿或插值伪影，同时会增加文件大小、处理时间和设备负载。

不要简单表述成“必然丢失像素”。

## 6.6 单帧导出

支持输入：

```text
帧号：5
```

导出为：

```text
frame_000005.png
```

要求：

- 输入帧号不得小于 1；
- 不得大于精确总帧数；
- 总帧数尚未精确扫描时要明确提示；
- 输出文件存在时询问覆盖或自动改名；
- 导出成功后提供“打开文件夹”。

## 6.7 连续帧导出

支持：

```text
起始帧：6
结束帧：10
```

输出：

```text
frame_000006.png
frame_000007.png
frame_000008.png
frame_000009.png
frame_000010.png
```

要求：

- 起始帧 ≤ 结束帧；
- 范围必须有效；
- 大范围导出前显示预计张数；
- 支持取消任务；
- 显示成功、失败和跳过数量。

---

## 7. FFmpeg 与 ffprobe 调用原则

## 7.1 使用 QProcess

第一版通过独立程序调用：

```text
ffmpeg.exe
ffprobe.exe
```

不直接链接 `libavcodec`、`libavformat` 等开发库。

建议目录：

```text
VideoTool/
└─ third_party/
   └─ ffmpeg/
      └─ bin/
         ├─ ffmpeg.exe
         └─ ffprobe.exe
```

## 7.2 禁止拼接完整命令字符串

错误方式：

```cpp
QString command = "ffmpeg -i " + inputPath + " ...";
```

正确方式：

```cpp
QString program = ffmpegPath;
QStringList arguments;
arguments << "-i"
          << inputPath
          << "-vf"
          << "fps=30,scale=1920:1080"
          << outputPath;

process->start(program, arguments);
```

这样可以正确处理：

- 中文；
- 空格；
- 括号；
- `&` 等特殊字符。

## 7.3 ffprobe 建议输出 JSON

读取媒体信息时优先使用 JSON：

```bash
ffprobe -v error -print_format json -show_format -show_streams input.mp4
```

由 Qt 使用 `QJsonDocument` 解析。

## 7.4 转码示例

转换为 H.264、30 FPS、1080p：

```bash
ffmpeg -i input.mp4 -vf "fps=30,scale=1920:1080" -c:v libx264 -preset medium output.mp4
```

实际程序需要：

- 根据用户选择生成参数；
- 默认不覆盖源文件；
- 检查输出目录权限；
- 检查磁盘剩余空间；
- 解析进度；
- 支持取消。

## 7.5 指定帧示例

保存 UI 第 5 帧，对应内部索引 4：

```bash
ffmpeg -i input.mp4 -vf "select=eq(n\,4)" -vsync 0 frame_000005.png
```

注意：实际版本中应验证所使用 FFmpeg 对 `-vsync` 的兼容性，并在必要时采用新版等价参数。

## 7.6 连续帧示例

保存 UI 第 6～10 帧，对应内部索引 5～9：

```bash
ffmpeg -i input.mp4 -vf "select=between(n\,5\,9)" -vsync 0 frame_%06d.png
```

必须确保导出文件编号重新映射为 UI 帧号，而不是只使用 FFmpeg 输出序列号。

---

## 8. 推荐工程结构

```text
VideoTool/
├─ CMakeLists.txt
├─ README.md
├─ Windows视频播放与转码工具_开发设计文档.md
├─ assets/
│  ├─ ui/
│  │  └─ ui_mockup_black_gold.png
│  ├─ icons/
│  │  ├─ play.svg
│  │  ├─ pause.svg
│  │  └─ ...
│  └─ styles/
│     └─ black_gold.qss
├─ resources/
│  └─ resources.qrc
├─ src/
│  ├─ main.cpp
│  ├─ ui/
│  │  ├─ MainWindow.h
│  │  ├─ MainWindow.cpp
│  │  └─ MainWindow.ui
│  ├─ player/
│  │  ├─ VideoPlayerController.h
│  │  └─ VideoPlayerController.cpp
│  ├─ media/
│  │  ├─ MediaInfo.h
│  │  ├─ MediaInfo.cpp
│  │  ├─ MediaProbeService.h
│  │  ├─ MediaProbeService.cpp
│  │  ├─ FrameIndex.h
│  │  ├─ FrameIndexer.h
│  │  └─ FrameIndexer.cpp
│  ├─ transcode/
│  │  ├─ TranscodeOptions.h
│  │  ├─ TranscodeWorker.h
│  │  └─ TranscodeWorker.cpp
│  ├─ export/
│  │  ├─ FrameExportOptions.h
│  │  ├─ FrameExporter.h
│  │  └─ FrameExporter.cpp
│  ├─ process/
│  │  ├─ ProcessRunner.h
│  │  └─ ProcessRunner.cpp
│  ├─ platform/
│  │  ├─ ToolPathResolver.h
│  │  └─ ToolPathResolver.cpp
│  └─ common/
│     ├─ FrameNumberUtils.h
│     ├─ FileNameUtils.h
│     └─ Result.h
├─ third_party/
│  └─ ffmpeg/
│     └─ bin/
│        ├─ ffmpeg.exe
│        └─ ffprobe.exe
├─ tests/
└─ packaging/
   ├─ deploy.ps1
   └─ VideoTool.iss
```

---

## 9. 建议核心数据结构

### 9.1 MediaInfo

```cpp
struct MediaInfo
{
    QString filePath;
    QString containerFormat;
    QString videoCodec;
    QString audioCodec;
    int width = 0;
    int height = 0;
    double averageFps = 0.0;
    qint64 durationMs = 0;
    qint64 estimatedFrameCount = 0;
    qint64 exactFrameCount = -1;
    qint64 fileSizeBytes = 0;
    bool variableFrameRate = false;
};
```

### 9.2 FrameIndexItem

```cpp
struct FrameIndexItem
{
    qint64 uiFrameNumber = 0;  // 从1开始
    qint64 internalIndex = 0;  // 从0开始
    qint64 pts = 0;
    qint64 timestampUs = 0;
};
```

### 9.3 TranscodeOptions

```cpp
struct TranscodeOptions
{
    QString outputContainer;
    QString videoCodec;
    std::optional<double> outputFps;
    std::optional<QSize> outputSize;
    QString preset;
    bool keepAspectRatio = true;
};
```

---

## 10. UI 布局建议

### 左侧主区域

- 视频画面；
- 时间进度条；
- 播放 / 暂停 / 停止；
- 音量；
- 当前时间 / 总时长。

### 右侧信息区域

#### 视频信息卡片

- 当前帧；
- 总帧数；
- FPS；
- 分辨率；
- 时长；
- 格式。

#### 转码设置卡片

- 输出格式；
- 输出编码；
- 输出 FPS；
- 输出分辨率；
- 质量档位；
- 保持宽高比；
- 风险提示；
- 开始 / 取消转码。

#### 帧导出卡片

- 单帧输入和保存按钮；
- 起始帧；
- 结束帧；
- 连续导出按钮；
- 输出目录。

### 底部

- 视频完整路径；
- 浏览按钮；
- 打开所在文件夹；
- 状态文字和任务进度。

---

## 11. 线程和进程要求

以下操作不得阻塞 UI 线程：

- ffprobe读取；
- 精确帧扫描；
- 视频转码；
- 连续帧导出；
- 大文件处理。

建议：

- 外部 FFmpeg 任务使用 `QProcess`；
- 轻量计算可以使用工作对象和 `QThread`；
- 进度通过信号槽更新；
- 进程结束后检查退出码和错误输出；
- 用户取消时优先优雅终止，超时后再强制结束；
- 中断后清理未完成的临时文件。

每个任务至少应具有这些状态：

```text
Idle
Preparing
Running
Cancelling
Succeeded
Failed
Cancelled
```

---

## 12. 文件和路径安全

必须处理：

- 输入文件不存在；
- 输出目录不存在；
- 目标目录无写权限；
- 输入和输出路径相同；
- 输出文件已经存在；
- 磁盘空间不足；
- 中文和空格路径；
- 文件名过长；
- FFmpeg程序缺失。

默认规则：

- 不覆盖源文件；
- 输出文件自动增加参数后缀；
- 输出失败时不破坏源文件；
- 临时输出成功后再原子替换最终文件。

示例：

```text
源文件：test.mp4
输出：test_1080p_30fps_h264.mp4
```

---

## 13. 性能和低配置设备要求

目标设备可能只有普通办公 CPU、8GB 内存和集成显卡。

因此要求：

1. 使用 Qt Widgets，不使用 QML 和复杂动画。
2. 黑金主题主要通过静态 QSS、SVG 和少量轻量渐变实现。
3. 禁止使用持续发光动画、全窗口模糊、毛玻璃和大量 `QGraphicsEffect`。
4. 预览区域按控件大小显示，不重复复制完整 4K 帧。
5. 不在播放过程中频繁在 FFmpeg、OpenCV、QImage之间拷贝帧。
6. 视频扫描和转码全部异步。
7. 大任务支持取消。
8. 默认转码预设为“快速”或“平衡”。
9. 精确帧索引按需启动，不强制阻塞视频打开。
10. 对 4K、H.265、AV1 等高负载媒体给出性能提示。
11. 后续可检测硬件解码，失败时自动回退软件解码。

---

## 14. 跨平台设计约束

第一版发布 Windows，但源码应尽量方便移植 Linux。

使用 Qt 跨平台接口：

```text
QDir
QFile
QFileInfo
QProcess
QStandardPaths
QThread
```

避免业务代码直接依赖：

```text
Windows.h
CreateProcess
ShellExecute
注册表
硬编码盘符和反斜杠路径
```

FFmpeg程序路径集中管理：

```cpp
QString ToolPathResolver::ffmpegPath();
QString ToolPathResolver::ffprobePath();
```

Windows使用：

```text
ffmpeg.exe
ffprobe.exe
```

Linux使用：

```text
ffmpeg
ffprobe
```

Windows和Linux分别构建、分别打包，不能直接共用同一个二进制文件。

---

## 15. CMake 基础要求

示例：

```cmake
cmake_minimum_required(VERSION 3.21)

project(VideoTool LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

find_package(Qt6 REQUIRED COMPONENTS
    Core
    Gui
    Widgets
    Multimedia
    MultimediaWidgets
    Concurrent
)

qt_standard_project_setup()

qt_add_executable(VideoTool
    src/main.cpp
    src/ui/MainWindow.cpp
    src/ui/MainWindow.h
    src/ui/MainWindow.ui
)

target_link_libraries(VideoTool PRIVATE
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
    Qt6::Multimedia
    Qt6::MultimediaWidgets
    Qt6::Concurrent
)
```

禁止生成只适用于 Visual Studio 的工程配置。

---

## 16. VS Code 构建设置

`.vscode/settings.json`建议：

```json
{
    "cmake.options.statusBarVisibility": "visible",
    "cmake.buildDirectory": "${workspaceFolder}\\builds\\${buildKit}\\${buildType}",
    "cmake.cmakePath": "E:/Qt/Tools/CMake_64/bin/cmake.exe",
    "cmake.generator": "Ninja",
    "cmake.configureOnOpen": false,
    "cmake.copyCompileCommands": "${workspaceFolder}/compile_commands.json"
}
```

有效 Kit：

```text
Qt-6.11.1-mingw_64-x86_64
```

验证缓存必须包含：

```text
CMAKE_CXX_COMPILER=E:/Qt/Tools/mingw1310_64/bin/g++.exe
CMAKE_GENERATOR=Ninja
Qt6_DIR=E:/Qt/6.11.1/mingw_64/lib/cmake/Qt6
```

---

## 17. 分阶段实施计划

### 阶段 1：工程骨架与基础播放

- 创建规范 CMake工程；
- 完成主窗口静态布局；
- 选择本地视频；
- 播放、暂停、停止、音量；
- 显示视频路径；
- 实际编译运行。

### 阶段 2：媒体信息

- 集成 ffprobe；
- JSON解析；
- 显示格式、编码、分辨率、FPS和时长；
- 错误处理。

### 阶段 3：帧号体系

- 估算当前帧和总帧数；
- 后台精确帧扫描；
- 统一 UI 帧号与内部索引；
- 显示估算/精确标记。

### 阶段 4：帧导出

- 单帧导出；
- 连续范围导出；
- 进度、取消和结果汇总；
- 验证导出帧和界面帧一致。

### 阶段 5：视频转码

- 格式、编码、FPS、分辨率和预设；
- 风险提示；
- 转码进度；
- 取消和临时文件清理。

### 阶段 6：稳定性和体验

- 中文路径；
- 大文件；
- 低配置设备；
- 异常退出；
- 输出冲突；
- 日志和用户提示。

### 阶段 7：发布打包

- Release构建；
- `windeployqt`收集 Qt依赖；
- 复制 `ffmpeg.exe`和`ffprobe.exe`；
- 整理许可证；
- 使用 Inno Setup生成安装包；
- 在没有安装 Qt 的 Windows环境中测试。

---

## 18. 验收标准

### 基础播放

- 能选择 MP4 文件；
- 能播放和暂停；
- 能听到声音；
- 时间进度条可用；
- 中文路径正常。

### 信息读取

- 分辨率、FPS、时长、格式正确；
- FFmpeg缺失时有明确提示；
- 无效文件不会导致崩溃。

### 帧号

- UI 从第1帧开始；
- 单帧和范围导出规则统一；
- 精确模式下导出帧与播放器帧一致；
- 可变帧率视频不会静默使用错误结果。

### 转码

- 能转换 FPS和分辨率；
- 不覆盖源文件；
- 能显示进度；
- 能取消；
- 升分辨率时显示风险提示。

### 发布

- Release包可在未安装 Qt 的 Windows电脑运行；
- 播放、转码和抽帧均可使用；
- 不依赖开发机的 E盘路径；
- 程序内能正确定位随包携带的 FFmpeg工具。

---

## 19. Codex 开发约束

Codex执行时必须遵守：

1. **首先阅读第 0 节权限边界，并将其视为最高优先级。**
2. 先阅读本文档和黑金 UI 图片，再修改工程。
3. 所有文件修改必须限制在当前 VS Code 工作区内。
4. 禁止修改工作区外任何文件；禁止修改 Qt 安装目录和其他项目。
5. 涉及系统设置、环境变量、注册表、管理员权限、软件安装或全局配置时，必须先申请明确许可。
6. 任何联网访问或下载前，必须先列出完整网址、用途、目标路径、许可证和将执行的命令，等待许可后再继续。
7. 未获许可时不得执行 `curl`、`wget`、`Invoke-WebRequest`、`git clone`、包管理器安装等联网操作。
8. 分阶段实施，不要一次性堆出全部功能。
9. 每阶段必须实际执行 CMake配置和编译。
10. 修复全部编译错误后再进入下一阶段。
11. 必须使用 Qt 6.11.1 + MinGW 13.1 + Ninja。
12. 禁止使用系统 PATH中的 MinGW 8.1。
13. 禁止使用 MSVC。
14. 不使用 QML。
15. 第一版不引入 OpenCV。
16. 不硬编码开发机绝对路径。
17. 所有耗时任务异步执行。
18. `QProcess`使用程序路径和 `QStringList`参数。
19. UI帧号从1开始，内部索引从0开始。
20. 默认不覆盖源视频。
21. UI 参考图只用于参考，禁止将整图作为程序背景。
22. 控件图标优先在工作区内生成 SVG，并通过 `resources.qrc` 加载。
23. 未经许可，不得从网络下载图标、字体、FFmpeg或任何依赖。
24. 删除文件前必须确认目标位于当前工作区，并避免危险通配符。
25. 类、函数、参数和变量名称必须简洁易懂；类成员变量统一使用 `m_` 前缀，例如 `m_player`、`m_videoPath`。
26. 先说明并理清每个模块的输入、输出、状态和异常分支，再开始大规模编码；当前阶段未验证前不得进入下一阶段。
27. 控制函数长度、嵌套深度和类职责，避免代码冗长、重复和过度抽象。
28. 可以使用设计模式或 `try/catch`，但必须说明用途和代价，只在确实降低复杂度或处理真实异常时使用。
29. 每轮报告必须列出本轮新增技术点、使用原因、涉及文件、替代方案和学习建议。
30. 修改后输出新增文件、修改文件、删除文件、完成内容、未完成内容、构建命令和测试结果。
31. 若任务因权限边界无法继续，应明确停下并申请许可，不得自行绕过。

### 19.1 首轮实施范围

第一次开发只完成：

- 创建 Qt 6 Widgets + CMake 工程骨架；
- 创建合理的 `src`、`assets`、`resources` 和 `tests` 目录；
- 使用真实 Qt Widgets 和 QSS 实现黑金静态布局；
- 在工作区内创建基础 SVG 控件图标和 `resources.qrc`；
- 使用 `QMediaPlayer`、`QAudioOutput`、`QVideoWidget` 实现选择视频、播放、暂停、停止、音量和普通进度跳转；
- 显示视频路径；
- 实际配置、编译并运行。

首轮明确不做：

- 联网下载 FFmpeg；
- 精确帧索引；
- 视频转码；
- 单帧和连续帧导出；
- 安装包制作；
- 系统设置调整；
- 工作区外写入。

### 19.2 每轮完成后的报告格式

```text
本轮操作范围：
新增文件：
修改文件：
删除文件：
执行的构建命令：
构建结果：
运行结果：
已完成功能：
未完成功能：
发现的风险：
本轮新增技术点：
技术点用途和使用原因：
涉及文件和关键类：
可替代方案：
建议学习顺序：
下一步计划：
需要用户许可的操作（如有）：
```

---

## 20. 可直接交给 Codex 的启动指令

```text
请在当前 VS Code 工作区内执行本项目开发。

第一优先级：先阅读并严格遵守本文档第 0 节“工作区、权限与联网边界”。

核心限制：
1. 只能修改当前工作区内的文件，不得修改工作区外任何内容。
2. 不得修改 E:/Qt 或其他工具安装目录。
3. 涉及系统设置、环境变量、注册表、管理员权限、软件安装、全局配置时，必须先停止并申请我的明确许可。
4. 任何联网或下载前，必须先列出完整网址、下载内容、用途、许可证、保存到工作区内的路径以及准备执行的命令；只有我明确回复“允许”后才能执行。
5. 未经允许不得执行 curl、wget、Invoke-WebRequest、git clone、winget、choco、scoop、pip install、npm install 等联网或安装操作。
6. 不得通过替代命令、替代网址或拆分步骤绕过审批。
7. 类、函数、参数和变量名称必须简洁、准确、易懂；类成员变量统一使用 `m_` 前缀，例如 `m_player`、`m_videoPath`、`m_isPlaying`。
8. 先理清输入、输出、状态变化和异常分支，再开始实现；当前阶段未完成编译和运行验证前，不进入下一阶段。
9. 避免超长函数、多层嵌套、重复代码和过度设计；不要把全部逻辑塞进 MainWindow。
10. 可以使用恰当的设计模式或 try/catch，但必须说明解决的问题、使用理由、涉及文件、替代方案和新增复杂度。
11. 每轮完成报告中必须增加“本轮新增技术点”和学习说明。

请阅读：
- Windows视频播放与转码工具_开发设计文档.md
- assets/ui/ui_mockup_black_gold.png

UI 图片只作为布局和视觉风格参考，禁止直接将整张图片作为程序背景。
请使用真实 Qt Widgets 控件、QSS 和工作区内生成的 SVG 图标实现黑金主题。

固定开发环境：
- Qt 6.11.1
- Qt Widgets
- Qt Multimedia
- Qt MultimediaWidgets
- MinGW 13.1.0 64-bit
- C++17
- CMake 3.30.5
- Ninja 1.12.1

工具路径：
Qt：E:/Qt/6.11.1/mingw_64
C 编译器：E:/Qt/Tools/mingw1310_64/bin/gcc.exe
C++ 编译器：E:/Qt/Tools/mingw1310_64/bin/g++.exe
CMake：E:/Qt/Tools/CMake_64/bin/cmake.exe
Ninja：E:/Qt/Tools/Ninja/ninja.exe

系统 PATH 中另有 MinGW 8.1，禁止调用默认 g++，禁止使用 MSVC。

本轮只完成第一阶段：
1. 创建规范的 Qt 6 Widgets + CMake 工程。
2. 创建 MainWindow 和合理的源码目录。
3. 根据黑金参考图完成静态布局。
4. 使用 QSS、颜色、轻量渐变和少量静态效果；不使用实时模糊、毛玻璃和连续动画。
5. 在 assets/icons 内创建简洁 SVG 控件图标。
6. 创建 resources/resources.qrc，通过 Qt 资源系统加载图标。
7. 实现选择视频、播放、暂停、停止、音量和普通进度跳转。
8. 使用 QMediaPlayer、QAudioOutput 和 QVideoWidget。
9. 暂时不实现 FFmpeg、转码、精确帧和图片导出。
10. 使用当前 Qt MinGW Kit 实际配置、编译和运行。
11. 修复全部编译错误，直到程序能够启动。
12. 开始编码前先给出本阶段的类职责、主要流程和状态变化；保持命名清晰、类成员变量使用 `m_` 前缀。
13. 如使用设计模式、C++17 特性或 try/catch，在报告中解释其用途和学习要点。
14. 完成后按本文档第 19.2 节格式报告。

开始前先确认你理解这些边界，然后在工作区内创建工程骨架。
```

---

## 21. 最终说明

第一版优先目标不是复刻 PotPlayer 的全部能力，而是完成一个结构清楚、可维护、帧号规则统一、能够稳定转码和抽帧的专业视频工具。

最重要的两个设计原则：

1. **Qt负责用户交互和普通播放，FFmpeg负责精确媒体处理。**
2. **播放器显示帧号和导出帧号必须共用同一套帧编号与索引规则。**
