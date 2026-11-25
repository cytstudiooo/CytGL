<div align="center">

**简体中文** | [English](CytGL-Manual.en.md)

# CytGL 使用手册

<div align="left">

**库版本** 0.1.0（`CGL_VERSION_STRING`，同时提供 `CGL_VERSION_MAJOR` / `CGL_VERSION_MINOR` / `CGL_VERSION_PATCH`）
**语言标准** C11（不使用任何编译器扩展；`CMAKE_C_EXTENSIONS` 关闭）
**目标平台** 无操作系统、无堆的微控制器。参考硬件为 STM32G431CB（Cortex-M4，128 KB Flash / 32 KB RAM）驱动 320×172 的 ST7789 面板。

---

## 关于本手册

本手册是 CytGL 的完整使用说明，自成体系。内容覆盖设计前提、分层结构、一帧的完整执行顺序、移植层实现、画布与光栅化、整数数学、字体、控件树、内置控件、显示与带呈现、时钟与补间、页面与导航、可选扩展模块、资源核算与裁剪、构建与测试、扩展配方，以及故障排查。

阅读约定：

- 正文中出现的路径均为本仓库中的源码路径，用于定位实现，不是需要另行查阅的资料。
- 代码片段均为 C11。为控制篇幅而省略的部分用注释标出，省略的内容不影响该片段要说明的问题。
- 标识符、宏名、函数名、文件名保留英文原名；其余术语在首次出现时给出中英文对照，之后统一使用中文。
- "必须"表示违反后会产生错误结果或难以定位的缺陷；"应当"表示工程上的一致做法；"可以"表示由使用者自行取舍。

---

## 目录

1. 概述
2. 快速上手
3. 架构与一帧的生命周期
4. 移植层：把 CytGL 接到硬件上
5. 基础类型与编译期配置
6. 画布与软件光栅化
7. 整数数学
8. 字体与文本
9. 控件树
10. 内置控件
11. 显示设备与带呈现流水线
12. 时钟与补间
13. 页面与导航
14. 场景
15. 可选扩展模块 `cytgl_ext`
16. 扩展配方
17. 资源占用与裁剪
18. 构建、测试与工具
19. 完整示例：一个可运行的应用骨架
20. 故障排查速查表
21. 颜色渐变、一次性布局与按钮
22. 手势，以及需要手势的控件
23. 软边、阴影与带内模糊
24. 可编程粒子：屏幕空间发射器
25. 物理扩展：世界自己的时钟与距离约束
26. 静态胶囊：从不进入粗筛的墙
27. 图标与列表：最后两个控件
28. 组合转场、转场中途反向、演示页，以及帧预算的一次实测
附录 A 公共头文件与职责索引
附录 B 编译期配置宏索引
附录 C 可观测计数器索引
附录 D 改动定位速查
附录 E 提交前自检清单与数值一致性

---

## 1. 概述

### 1.1 CytGL 是什么

CytGL 是一个用 C11 编写的保留模式（retained-mode）图形界面框架，面向"没有全屏显存"的微控制器。它的核心判断是：在 32 KB RAM 的器件上，320×172 的 RGB565 全屏缓冲需要 110 KB，"先画满一屏再推送"的常规做法无法成立。CytGL 因此采用**分带渲染**（band rendering）：把屏幕切成若干行高的水平条带，CPU 光栅化下一条带的同时，DMA 把上一条带推给面板。

在此之上，CytGL 提供了一套完整的界面设施：

| 能力 | 说明 |
|---|---|
| 保留模式控件树 | 父子树、绝对坐标、裁剪、剔除、子树平移、命中测试、事件分发 |
| 画布与光栅化 | 像素、线、矩形、圆盘、圆点、抗锯齿圆/粗线/圆弧、位块传送、多种混合路径 |
| 整数数学 | 16 位角度、Q8 正弦/余弦、极坐标映射、范围内比例、整数平方根。不使用 libm |
| 点阵字体 | 8×16 与 12×24 两套 ASCII 字形，逐行直接写缓冲 |
| 内置控件 | 面板 `cgl_panel`、文本标签 `cgl_label`、进度/电平条 `cgl_bar`、径向工具箱 `cgl_arc`、表盘 `cgl_watch` |
| 转场与页面 | 页面对象 + 定长导航栈、12 种转场（含 macOS 风格的 Genie 吸入与 S 形路径） |
| 分组不透明度 | 整棵子树作为一个半透明层合成，不需要全屏缓冲 |
| 单一时间源 | 一个时钟对象同时提供固定步长逻辑调度与逐帧补间 |
| 带呈现 | 双缓冲条带、异步像素推送、损坏矩形累积 |

框架对"什么是一块屏幕"、"时间从哪里来"没有任何假设。时间只通过移植层的 `tick_ms` 进入，输入只通过 `poll_input` 进入，像素只通过一张虚表离开。

### 1.2 设计前提

这些前提决定了代码的形状，也是评估"CytGL 是否适合我的项目"的依据。

| 前提 | 取值 | 对设计的影响 |
|---|---|---|
| RAM | 32 KB | 全屏缓冲不可能，因此采用条带渲染；所有对象都是静态成员，尺寸是编译期预算 |
| Flash | 128 KB | 不依赖 libm，全部使用整数/定点运算；避免 64 位除法辅助函数 |
| 面板接口 | SPI + DMA | 像素推送必须异步，CPU 渲染与总线传输重叠 |
| 输入 | 单个用户按键（参考板） | 所有交互压缩为短按/长按/重复三类事件 |
| 运行环境 | 无 RTOS，无堆 | 整个项目不含 `malloc`；页面、控件、世界状态都是静态存储 |

### 1.3 设计规则

以下七条是框架的承重结构。修改框架或编写应用时违反其中任何一条，都会产生难以定位的显示缺陷。

1. `include/cytgl` 与 `src/` 中不含任何 HAL 头文件、不含 `malloc`、不调用 libm，也不出现具体的屏幕尺寸或字号。依赖只有 C 标准库的 `<stdint.h>`、`<stdbool.h>`、`<stddef.h>`。
2. 时间只以 `dt_ms` 的形式进入框架。库内部不允许调用 `HAL_GetTick()` 之类的时基函数；移植层只报告硬件计时器的读数。
3. 控件树只在 `cgl_page_nav_frame()` 中发生变化，且该调用位于渲染之前。导航只能通过 `cgl_page_nav_*()` 登记，不允许立即生效。
4. `on_step` 每个逻辑步长执行且仅执行一次，并且只对栈顶页面执行。被覆盖的页面的仿真因此从结构上冻结，且不会累积欠账。
5. 绘制图元只对自己的坐标做一次平移；内部函数一律使用屏幕坐标。`cgl_canvas_clear_clip()` 刻意走无平移的内部路径。
6. 推送给面板的条带必须是完整的。分组不透明度的正确性建立在这一点上。
7. 虚表一律使用指定初始化器（`.type = ..., .draw = ...`）。结构体成员增加时，位置初始化器会静默错位。

### 1.4 源码树结构

```
include/cytgl/          框架公共 API（对外交付物）
  cytgl.h               单一入口：一次包含即引入全部公共 API
  cytgl_config.h        全部编译期开关
  cgl_types.h           RGB565 颜色、点、矩形、输入事件
  cgl_math.h            整数三角与定点辅助
  cgl_canvas.h          条带画布 + 软件光栅化（含 warp 变形）
  cgl_gradient.h        整数颜色渐变：线性 + 径向，多色标
  cgl_blur.h            软边、投影、带内盒式模糊（磨砂）
  cgl_font.h            点阵字体
  cgl_widget.h          保留模式控件树
  cgl_layout.h          一次性 frame 布局（堆叠 + 网格）
  cgl_panel.h           内置控件：背景/边框容器
  cgl_label.h           内置控件：文本标签
  cgl_bar.h             内置控件：进度/电平条
  cgl_button.h          内置控件：按钮（框架中第一个接收输入的控件）
  cgl_slider.h          内置控件：可拖拽滑条
  cgl_toggle.h          内置控件：带动画过渡的开关
  cgl_arc.h             径向工具箱：着色面、渐细指针、圆环仪表
  cgl_watch.h           内置控件：模拟表盘（依赖 cgl_arc）
  cgl_display.h         显示驱动虚表 + 带呈现流水线
  cgl_time.h            唯一的时钟
  cgl_anim.h            整数补间 + Q8 缓动曲线
  cgl_touch.h           单指手势识别器（点按/长按/拖拽/滑动）
  cgl_page.h            页面对象、导航栈、转场
  cgl_screen.h          显示 + 时钟 + 页面 + 输入 = 一帧
  cgl_port.h            移植契约（使用者需要实现的部分）

include/ext/            可选扩展模块的公共 API，以 <ext/...> 引入
  cgl_ext_basis.h       Q12.4 约定与强制内联宏
  cgl_phys2d.h          定点圆盘刚体物理（含 2.5D 竖轴）
  cgl_iso2d.h           等轴测相机 + 深度排序（不认识刚体）
  cgl_iso2d_phys2d.h    上述两层之间唯一的桥
  cgl_particles.h       粒子引擎（对框架无依赖）
  cgl_debris.h          碎裂场景（位图 → 刚体云、相机拟合、循环）
  cgl_bounce.h          重力球（重力、四壁、回弹系数）
  *_view.h              对应的条带绘制器（唯一认识画布的那一层）
  *_config.h            分层拆分的编译期开关

src/core/               纯逻辑，完全与硬件无关
src/render/             条带呈现与 DMA 流水线
src/port/               移植胶水层（不含任何硬件代码，含一份模板）
src/ext/                可选扩展模块的引擎实现（从不进入 libcytgl.a）

tests/                  宿主（PC）回归测试，逐像素断言真实框架代码
tools/                  资源生成与检查工具（字形、徽标、粒子表、快照查看、GIF 编码与流水线）
examples/               完整应用示例：两个 STM32 板级工程 + 共用应用代码
```

`include/` 之下是两棵并列的树：`cytgl/` 是框架自身的公共 API，`ext/` 是可选模块的公共 API。二者的引入方式相同（`#include <cytgl/cgl_bar.h>` 与 `#include <ext/cgl_phys2d.h>`），一个 `-I include` 同时服务于两者。可选模块的引擎不进入 `libcytgl.a`，不链接它的构建在 Flash 与 RAM 上均为零开销。

### 1.5 术语

| 术语 | 含义 |
|---|---|
| 条带（band） | 屏幕的一段水平行，高 `CGL_CFG_BAND_H` 行。渲染与推送都以条带为单位 |
| 画布（canvas） | 绑定到某一条带缓冲的绘制上下文，携带裁剪窗口、平移、变形和非线性映射 |
| 平移（pan） | 子树整体的线性位移，由控件树的 `offset` 累加而来 |
| 变形（warp） | 子树整体的非线性映射，用于 Genie 吸入转场；逐行重算落点，不做像素重采样 |
| 损坏（damage） | "需要重绘"的矩形并集。它是全局单例 |
| 组不透明度（group opacity） | 整棵子树先隔离渲染，再作为一个整体按 alpha 合成到背景 |
| 墨色不透明度（ink alpha） | 单个混合图元的不透明度，不需要任何额外内存 |
| 逻辑步长（step） | 固定步长的逻辑推进单位，默认 16 ms，只交给栈顶页面的 `on_step` |
| 帧（frame） | 一次 `cgl_screen_frame()` 调用，包含输入、导航、逻辑、视觉与呈现 |
| 页面（page） | 携带虚表与自身控件树的对象，导航栈的元素 |
| 导航器（navigator） | 页面宿主控件与定长页面栈，负责提交导航请求并推进转场 |
| 场景（screen） | 显示设备 + 时钟 + 导航器 + 输入队列的组合体，对外只暴露"一帧" |

---

## 2. 快速上手

### 2.1 构建静态库

```bash
cmake -B build -DCYTGL_PORT_TEMPLATE=OFF
cmake --build build
# 产物：build/libcytgl.a
```

顶层 `CMakeLists.txt` 提供四个选项：

| 选项 | 默认 | 作用 |
|---|---|---|
| `CYTGL_BUILD_TESTS` | `OFF` | 构建宿主（PC）回归测试并注册到 CTest |
| `CYTGL_BUILD_EXAMPLES` | `OFF` | 加入 `examples/` 子目录（其中的固件目标仅在具备 ARM 工具链与项目设置的检出中存在） |
| `CYTGL_BUILD_EXT` | `OFF` | 同时构建可选扩展模块，产出 `cytgl_ext` / `cytgl::ext` |
| `CYTGL_PORT_TEMPLATE` | `ON` | 把 `src/port/cgl_port_template.c` 作为语法检查编译进库 |

库目标名为 `cytgl`，别名 `cytgl::cytgl`。安装规则把 `libcytgl.a` 放入 `lib/`，把 `include/cytgl/` 放入 `include/`。

### 2.2 集成到自己的工程

作为子项目引入：

```cmake
add_subdirectory(third_party/CytGL)
target_link_libraries(my_app PRIVATE cytgl::cytgl)
```

不使用 CMake 时，把 `src/core`、`src/render`、`src/port` 下的全部 `.c`（`src/port/cgl_port_template.c` 除外）加入工程，并把 `include/` 加入包含路径。

**包含路径规则（务必遵守）**：框架源码以纯文件名包含自己的头文件（例如 `#include "cgl_screen.h"`），该写法在源文件所在目录内解析。因此不要把 `src/core` 与 `include/` 同时加入全局包含路径——公共头与私有头同名，解析顺序将变得不确定。全局包含路径中只应出现 `include/`。

### 2.3 最小可运行程序

以下程序不依赖任何硬件，在 PC 上即可运行：显示驱动把条带写入内存数组，可以据此验证整条链路，也可以把结果导出为 PPM 图像查看。

```c
#include <cytgl/cytgl.h>
#include <stdio.h>

/* ---- 1. 显示驱动：把像素写入内存数组（等效于"面板"） ---- */
#define FB_W CGL_CFG_SCREEN_W
#define FB_H CGL_CFG_SCREEN_H

static cgl_color_t s_fb[FB_W * FB_H];

typedef struct { uint16_t x0, y0, x1, y1; } mock_panel_t;
static mock_panel_t s_panel;

static int mock_init(void *ctx) { (void)ctx; return 0; }

static void mock_set_window(void *ctx, uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1)
{
    mock_panel_t *p = (mock_panel_t *)ctx;
    p->x0 = x0; p->y0 = y0; p->x1 = x1; p->y1 = y1;
}

/* 真实硬件上这里必须启动 DMA 后立即返回；内存模拟直接拷贝即可 */
static void mock_write_pixels(void *ctx, const cgl_color_t *px, uint32_t count)
{
    mock_panel_t *p = (mock_panel_t *)ctx;
    uint16_t w = (uint16_t)(p->x1 - p->x0 + 1u);
    for (uint32_t i = 0; i < count; ++i)
    {
        uint16_t x = (uint16_t)(p->x0 + (i % w));
        uint16_t y = (uint16_t)(p->y0 + (i / w));
        s_fb[(uint32_t)y * FB_W + x] = px[i];
    }
}

static void mock_wait_idle(void *ctx) { (void)ctx; }

static const cgl_display_drv_t s_mock_drv = {
    .name = "mock",
    .init = mock_init,
    .set_window = mock_set_window,
    .write_pixels = mock_write_pixels,
    .wait_idle = mock_wait_idle,
    .set_backlight = NULL,               /* 可选成员，允许为 NULL */
    .width = CGL_CFG_SCREEN_W,           /* 必须与编译期配置一致 */
    .height = CGL_CFG_SCREEN_H,
};

/* ---- 2. 时钟：单调递增的毫秒计数 ---- */
static uint32_t mock_tick_ms(void)
{
    static uint32_t ms;
    ms += 16u;                            /* 模拟每帧 16 ms */
    return ms;
}

/* ---- 3. 界面：一个面板 + 一个标签 ---- */
static cgl_panel_t s_bg;
static cgl_label_t s_title;

int main(void)
{
    static cgl_port_ctx_t port;
    static const cgl_port_t desc = {
        .name = "host",
        .display = &s_mock_drv,
        .display_ctx = &s_panel,
        .tick_ms = mock_tick_ms,          /* 提供时钟即无需自己计算 dt */
        .poll_input = NULL,               /* 无输入源 */
    };

    if (cgl_port_bind(&desc, &port, NULL) != 0) { return 1; }

    cgl_screen_t *screen = cgl_port_screen(&port);
    cgl_widget_t *root   = cgl_screen_root(screen);   /* 导航器宿主，覆盖整屏 */

    cgl_panel_init(&s_bg, "bg",
                   cgl_rect(0, 0, CGL_CFG_SCREEN_W - 1, CGL_CFG_SCREEN_H - 1),
                   CGL_CFG_BG_COLOR, CGL_CFG_BG_COLOR);
    (void)cgl_widget_add_child(root, &s_bg.base);

    cgl_label_init(&s_title, "title", cgl_rect(16, 16, 240, 40),
                   &cgl_font_12x24, "Hello CytGL",
                   CGL_CFG_FG_COLOR, CGL_CFG_BG_COLOR, false);
    (void)cgl_widget_add_child(&s_bg.base, &s_title.base);

    cgl_screen_redraw_all(screen);        /* 首帧强制全屏重绘 */

    for (int i = 0; i < 4; ++i) { (void)cgl_port_frame(&port); }

    /* 此时 s_fb 中即为整屏像素，可写出 PPM 图像检查 */
    FILE *f = fopen("frame.ppm", "wb");
    if (f != NULL)
    {
        fprintf(f, "P6\n%d %d\n255\n", FB_W, FB_H);
        for (int i = 0; i < FB_W * FB_H; ++i)
        {
            cgl_color_t c = s_fb[i];
            unsigned char rgb[3] = {
                (unsigned char)(((c >> 11) & 0x1Fu) << 3),
                (unsigned char)(((c >> 5) & 0x3Fu) << 2),
                (unsigned char)((c & 0x1Fu) << 3),
            };
            fwrite(rgb, 1, 3, f);
        }
        fclose(f);
    }
    return 0;
}
```

该示例的关键点：

- `cgl_port_bind()` 的第三个参数传 `NULL` 时，框架在内部持有一个静态导航器，并用整屏矩形初始化它。需要自建导航器时传入自己的实例。
- `cgl_screen_root()` 返回导航器宿主控件；直接挂控件即可得到没有页面模型的界面。使用页面模型时，控件应挂在页面的根控件上（见第 13 章）。
- `cgl_screen_redraw_all()` 在首次进入循环前调用。虽然 `cgl_display_init()` 本身标记了全屏损坏，显式调用可以表达意图。
- 控件必须自行绘制自己占用的整个矩形。框架不会清除背景：条带渲染没有任何"上一帧"可供恢复（见 10.1 与 11.4）。

### 2.4 在 PC 上运行回归测试

```bash
cmake -B build/host -DCYTGL_BUILD_TESTS=ON
cmake --build build/host
ctest --test-dir build/host --output-on-failure
```

测试编译并运行**真实的框架源码**，只把显示驱动替换为写入内存数组的模拟驱动，因此断言检查的就是出货代码路径。渲染类测试还会输出可直接打开的 `frameNN.ppm` / `.bmp` 快照。单独运行一个测试：

```bash
ctest --test-dir build/host -R alpha --output-on-failure
```

---

## 3. 架构与一帧的生命周期

### 3.1 分层与依赖方向

```
         应用层（App）
            |  只向下依赖
     cgl_port.c/.h      移植层：把硬件与框架绑定的唯一文件
            |
         CytGL 框架      类型 / 画布 / 字体 / 控件 / 显示 / 时钟 / 补间 / 页面 / 场景
            |            <- 不含 HAL 头、不含 malloc、不含 libm
        面板驱动          例如 ST7789，只认识一条总线虚表
            |
        板级支持（BSP）    引脚、SPI、DMA、按键，只认识 CubeMX 句柄
            |
        Core/ + Drivers/  CubeMX / HAL 生成代码

  include/ext + src/ext  不在这条栈上：它是栈旁的一个可选模块
```

依赖是严格单向的。可移植性的判据是：把 `src/` 整棵树复制到任何其他工程，它仍然可用——因为它不知道屏幕是什么，也不知道时间从哪里来。

| 层 | 可以依赖 | 绝不能做 |
|---|---|---|
| 应用层 | 框架公共 API、可选扩展模块、`cgl_port.h` | 知道某个 SPI 实例、某个引脚、面板方向或某个毫秒计数 |
| 移植层 | 框架契约、面板驱动、BSP、HAL | 包含界面逻辑（页面、控件、布局） |
| 可选模块（引擎） | 仅 C 标准库 | 包含框架头文件、分配内存、知道屏幕的存在 |
| 可选模块（绘制器） | 引擎与 `cgl_canvas.h` / `cgl_types.h` | 分配内存、知道"控件"的存在 |
| 框架 | 仅 C 标准库 | `stm32g4xx_hal.h`、具体颜色、具体字号、`malloc` |
| 面板驱动 | 总线虚表 | 触摸寄存器（那是 BSP 的职责） |
| 板级支持 | HAL 句柄与 `.ioc` 生成的宏 | 知道"面板"或"界面"的概念 |

### 3.2 一帧的调用链

```
app_run()                                应用主循环
 +- cgl_port_frame(&port)                移植层帧入口
     +- dt = tick_ms() - last_tick       无符号减法，回绕安全
     +- poll_input(dt)                   移植层的按键/触摸扫描，只投递事件
     +- cgl_screen_frame(&screen, dt)    框架侧唯一的一帧
        1) cgl_clock_begin(dt)          全项目唯一累积时间的地方
        2) 排空输入队列                  在帧边界分发（转场期间不消费队首）
        3) cgl_page_nav_frame()         提交页面变更、推进转场
        4) while (cgl_clock_next_step()) page->on_step(step_ms)
        5) page->on_frame(&clock)       每帧一次：补间、状态机、文本刷新
        6) cgl_widget_update_tree()     纯视觉动画
        7) cgl_display_present()        逐条带光栅化 + DMA 推送
```

三条关于顺序的硬性规则：

1. **只有一个时间源。** 时钟是全项目唯一累积时间的地方；移植层只报告硬件计时器的读数（`cgl_port_t::tick_ms`），其余六步的顺序由框架保证。项目中不存在"必须先调用 A 再调用 B，否则物理冻结"这类要求。
2. **控件树只在帧的起点变化。** 只有 `cgl_page_nav_frame()` 会调用 `cgl_widget_add_child()` / `remove_child()` / `set_visible()`，而它运行在 `on_step` 与呈现之前，因此渲染期间控件树是常量——不会出现"画到一半树变了"。
3. **逻辑与视觉是两个域。** 物理只跑在 `on_step`（固定步长、可重放）；补间与文本刷新跑在 `on_frame`（跟随帧率）。

### 3.3 时间模型：两个域，各有一个所有者

| 域 | 字段 | 使用位置 | 特性 |
|---|---|---|---|
| 逻辑（固定步长） | `step_ms`（默认 `CGL_CFG_CLOCK_STEP_MS` = 16 ms） | 页面 `on_step` | 固定步长、与帧率无关，仿真速度不受 SPI 带宽影响 |
| 视觉（逐帧） | `dt_ms`（上限 100 ms） | 页面 `on_frame`、控件 `update` | 跟随帧率，允许丢帧 |

- `cgl_clock_begin()` 由累加器算出"本帧应执行的步数"（上限 `CGL_CFG_CLOCK_MAX_STEPS` = 4），`while (cgl_clock_next_step())` 恰好迭代该次数。页面既不能多跑一步，也不会少跑。
- **卡顿不会被追补**：单帧 `dt` 超过 `max_dt_ms` 的部分被截断；当欠下的整步数超过上限时，整步欠账一次性丢弃（保留子步长余数）。宁可让仿真时间略微走慢，也不做"卡顿后快进"。
- 帧率由累积时间算出（500 ms 统计窗口），与仿真共用同一份时间，因此不会出现"显示 58 fps 而物理按 60 Hz 运行"的错觉。
- 采用 16 ms 而非 16.67 ms：时钟以整毫秒计数，二者每秒 62.5 步与 60 步的 4% 差异在本项目的任何调参常量上都不可感知，同时免除了浮点运算。

### 3.4 带呈现流水线

```
buffer[cur]  光栅化 -> set_window(条带) -> write_pixels（DMA，异步）   ] CPU 继续
buffer[!cur] 光栅化（此时 DMA 仍在移出上一条带）                      ] 与总线并行
                                       -> wait_idle() -> 下一个窗口 ...
```

| 项目 | 取值 |
|---|---|
| 条带缓冲 RAM | 2 × 320 × 4 × 2 B = 5 KB |
| 全屏推送 | 172 / 4 = 43 条带 |
| 损坏处理 | 损坏矩形覆盖到的每个**完整条带**都被重绘（面板没有帧缓冲，交给它的条带必须是完整的） |
| 光栅化顺序 | 每个图元先加 `pan` 得到屏幕坐标，再裁剪，最后落到条带内的行 |

两条必须维持的约束（分组不透明度依赖它们）：

1. **每个条带都必须从控件树根开始完整重绘。** `cgl_display_present()` 从不"只重绘损坏部分"。save-under 合成器的正确性也依赖这一点：它保存的"背景副本"就是本条目带已经绘制好的内容；一旦真的实现局部重绘，背景就会过期，混合结果立即出错。
2. **`cgl_display_t.alpha[]` 只由 CPU 写入，永不进入 DMA。** 它与 `band[]` 不同：当第 N 条带在渲染时，`band[!cur]` 正被 DMA 读取，因此那一块不能用作暂存区。

### 3.5 三个解耦缝

| 缝 | 位置 | 隔离的对象 | 收益 |
|---|---|---|---|
| `cgl_display_drv_t` | `include/cytgl/cgl_display.h` | 像素如何到达面板 | 换成写内存数组的模拟驱动后，真实框架代码可以在 PC 上逐像素回归测试 |
| 总线虚表（示例工程中的 `lcd_bus_t`） | `examples/common/Devices/lcd_bus.h` | 电信号如何离开芯片 | 硬件 SPI+DMA、软件模拟、并口、仿真器可以互换，面板驱动一行不改 |
| `cgl_widget_vt_t` | `include/cytgl/cgl_widget.h` | 一个控件长什么样 | 新增控件 = 一个以 `cgl_widget_t` 为首成员的结构体加一张虚表 |

唯一未抽象成缝的地方是损坏汇（damage sink）：它是全局单例，因此同一时刻只能有一个活动的 `cgl_screen`。这是单屏设备的充分条件；若需支持两块屏，应把汇改为每屏一个。

---

## 4. 移植层：把 CytGL 接到硬件上

### 4.1 契约总览

框架对硬件只有三个要求，全部通过一个 `cgl_port_t` 描述符一次性交给 `cgl_port_bind()`：

| # | 内容 | 类型 | 必备 |
|---|---|---|---|
| 1 | 显示驱动：像素如何到达面板 | `const cgl_display_drv_t *` | 是 |
| 2 | 毫秒时钟：时间从哪里来 | `uint32_t (*)(void)` | 否（若自行计算 dt） |
| 3 | 输入源：扫描并投递事件 | `void (*)(void *, uint32_t)` | 否 |

绑定之后，每帧只需要一次 `cgl_port_frame()`，它内部完成"取时间 → 扫描输入 → 推进一帧"。

### 4.2 `cgl_port_t` 字段

| 字段 | 类型 | 语义 |
|---|---|---|
| `name` | `const char *` | 板级/移植层名称，用于调试与日志 |
| `display` | `const cgl_display_drv_t *` | 显示驱动，必须提供 |
| `display_ctx` | `void *` | 传给驱动回调的上下文（通常是面板对象），可以为 `NULL` |
| `tick_ms` | `uint32_t (*)(void)` | 单调递增毫秒计数。可以为 `NULL`，此时框架以固定 `CGL_CFG_CLOCK_STEP_MS` 推进 |
| `poll_input` | `void (*)(void *, uint32_t)` | 输入源钩子。每帧调用一次，参数为该帧即将使用的 `dt_ms`，调用时机早于屏幕排空输入队列，因此此处产生的事件由本帧处理 |
| `input_ctx` | `void *` | 传给 `poll_input` 的参数 |
| `board_init` | `int (*)(void *)` | 上电初始化钩子，可以为 `NULL`。在 `cgl_port_bind()` 内、显示驱动 `init()` 之前调用。适合引脚配置、总线时钟、背光 PWM 启动 |
| `board_ctx` | `void *` | 传给 `board_init` 的参数 |

### 4.3 显示驱动 `cgl_display_drv_t`

```c
typedef struct cgl_display_drv
{
    const char *name;

    int  (*init)(void *ctx);                                       /* 上电 */
    void (*set_window)(void *ctx, uint16_t x0, uint16_t y0,
                       uint16_t x1, uint16_t y1);                  /* 开窗，两端闭区间 */
    void (*write_pixels)(void *ctx, const cgl_color_t *px,
                         uint32_t count);                          /* 异步推送 */
    void (*wait_idle)(void *ctx);                                  /* 等待总线空闲 */
    void (*set_backlight)(void *ctx, uint8_t percent);             /* 可以为 NULL */

    int16_t width;   /* 必须等于 CGL_CFG_SCREEN_W */
    int16_t height;  /* 必须等于 CGL_CFG_SCREEN_H */
} cgl_display_drv_t;
```

**`init`**：上电、复位、写入控制器寄存器序列。成功返回 0，失败返回非零。`cgl_port_bind()` 会传递该失败，因此"面板没起来"不会变成"界面半工作"。

**`set_window`**：编程写入窗口。两个坐标都是**闭区间**，与 ST7789 / ILI9341 的 `CASET` / `RASET` 约定一致。框架每条带调用一次，实现应当尽量精简；常见优化是仅当 `y` 变化时跳过 `CASET` / `RASET` 的重复下发。窗口坐标是面板坐标而非显存坐标：若可见区位于更大的 GRAM 内，偏移量应在此处补上。

**`write_pixels`**：**必须异步**（典型实现是启动 DMA 后立即返回）。整个性能模型建立在"CPU 光栅化下一条带"与"总线上在移出上一条带"的重叠之上。阻塞式实现仍然能工作，但帧率大约减半（42.5 MHz SPI 下推满一帧 110 KB，异步约 48 fps，同步约 24 fps）。传入的指针指向 `cgl_display_t.band[]` 中的一条带缓冲，其有效期到 `wait_idle()` 返回为止。三个常见错误：

- 送出像素前 DC 必须为高（数据模式）；命令与参数需要 DC 为低。颜色错位一个像素通常源于此。
- CS 必须在整个传输期间保持有效。由于函数立即返回，CS 不能在函数内释放，应放到 `wait_idle()` 中。
- 一个 RGB565 像素对应一个 16 位 SPI 帧。按字节发送会让 DMA 逐字节仲裁总线，像素率大约减半。因此 `count` 是**像素数，不是字节数**。

**`wait_idle`**：阻塞到 `write_pixels` 启动的传输完成，然后释放 CS 及其他每传输状态。STM32 HAL 下即等待 SPI 状态回到 `HAL_SPI_STATE_READY`。

**`set_backlight`**：可选，传 `NULL` 时框架安全跳过。`percent` 为 0..100；只支持开/关的背光把任何非零值当作开即可。

**`width` / `height`**：面板在**横向**方向上的几何尺寸（宽 > 高）。CytGL 只按横向渲染。`cgl_port_bind()` 会把这两个值与 `CGL_CFG_SCREEN_W` / `CGL_CFG_SCREEN_H` 比对，不一致时拒绝启动。这是刻意的：静默的不一致会得到一张轻微撕裂或偏移的图像，极难定位；而拒绝绑定会直接指向配置项。

### 4.4 时钟

```c
static uint32_t my_tick_ms(void)
{
    return (uint32_t)HAL_GetTick();      /* 或 SysTick，或 clock_gettime()/1e6 */
}
```

要求：单调递增、分辨率 1 ms 足够、不得倒退。框架以无符号减法计算 `dt = now - last`，因此单次回绕无害。

**不要在这里累加自己的计数器。** CytGL 是系统中时间的唯一所有者：调用者提供 `dt`，框架据此调度其余一切。移植层私有的计数器会重新引入"谁先 tick"这一类缺陷，而时钟的存在正是为了消除它。

### 4.5 输入

框架从不主动轮询任何设备，但会每帧调用一次移植层的轮询钩子。把扫描结果翻译成 `cgl_event_t` 并**投递**：

```c
static void my_poll_input(void *user, uint32_t dt_ms)
{
    cgl_port_ctx_t *port = (cgl_port_ctx_t *)user;
    key_event_t k = key_scan(dt_ms);              /* 去抖使用传入的 dt */

    if (k == KEY_NONE) { return; }

    cgl_event_t ev = {
        .kind = CGL_EV_KEY_DOWN,
        .key = 0,
        .x = 0,
        .y = 0,
        .hold_ms = key_hold_ms(),
    };
    (void)cgl_port_post_event(port, &ev);
}
```

`dt_ms` 是即将运行的那一帧的 dt，因此这里是唯一能正确处理去抖与长按计时的地方——不要在此读取时钟。若板卡没有输入，或事件来自其他路径（触摸中断、串口协议、仿真器），把 `poll_input` 留为 `NULL`，在事件产生处自行调用：

```c
cgl_port_post_event(&g_port, &ev);   /* 等价于 cgl_screen_post_event(cgl_port_screen(&g_port), &ev) */
```

两条规则使输入处理保持简单：

1. **只投递，不分发。** 事件先入队，在帧边界统一分发，因此页面不会在帧中间被进入或离开。队列长度由 `CGL_CFG_INPUT_QUEUE` 决定（默认 8，必须为 2 的幂）；队列满时事件被丢弃并计入计数器，可用 `cgl_screen_dropped_events()` 读取。因此在中断中调用 `cgl_port_post_event()` 是安全的，但去抖/扫描本身应留在帧内完成。
2. **只保留一个生产者。** 用一个函数扫描全部输入并投递，每帧携带该帧的 dt 调用一次——这正是 `poll_input` 的语义，也是它优于在应用层各处投递事件的原因。触摸支持不需要额外的框架代码：投递 `CGL_EV_TOUCH_*` 即可，命中测试已由 `cgl_widget_hit_test()` 实现。

参考示例展示了单按键的处理方式：一次长按被转换为 `CGL_EV_KEY_LONG` 后紧跟一个 `CGL_EV_BACK`，于是"长按返回"不需要每个页面各自实现。

触摸比按键多一步，因为"手指的运动"本身不是一个事件：`cgl_touch`（22.1 节）把 `CGL_EV_TOUCH_*` 事件流变成点按/长按/拖拽/滑动。它是纯粹的观察者——喂给它一个事件不会消费该事件——所以页面既喂它，又把同一个事件分发进控件树；这正是"一个页面既能拥有滑条、又能用滑动导航"的前提。

### 4.6 框架侧实例与 API

```c
typedef struct cgl_port_ctx
{
    const cgl_port_t *port;   /* 已绑定的描述符                     */
    cgl_display_t display;    /* 显示实例（含条带缓冲，静态存储）    */
    cgl_screen_t screen;      /* 场景：显示 + 时钟 + 导航器 + 输入   */
    uint32_t last_tick;       /* 上一帧的时间戳                     */
    bool bound;               /* 绑定是否成功                       */
} cgl_port_ctx_t;
```

调用者把该结构视为不透明对象；成员公开只是为了免除堆分配。

| API | 语义 |
|---|---|
| `int cgl_port_bind(const cgl_port_t *port, cgl_port_ctx_t *ctx, cgl_page_nav_t *nav)` | 依次执行 `board_init` → 绑定显示驱动 → 初始化场景。`nav` 传 `NULL` 时框架使用内部静态导航器并以整屏矩形初始化它。返回 0 表示成功；非零表示 `board_init`、显示初始化或几何校验失败 |
| `uint32_t cgl_port_frame(cgl_port_ctx_t *ctx)` | 推进一帧：计算 dt → `poll_input(dt)` → `cgl_screen_frame()`。返回本次使用的 dt（未绑定时返回 0） |
| `cgl_display_t *cgl_port_display(ctx)` / `cgl_screen_t *cgl_port_screen(ctx)` | 取框架对象，未绑定时返回 `NULL` |
| `bool cgl_port_post_event(ctx, const cgl_event_t *ev)` | 投递一个输入事件 |
| `void cgl_port_set_backlight(ctx, uint8_t percent)` | 设置背光；驱动未实现时是安全的空操作 |

若应用需要自己控制节拍（RTOS 节拍钩子、固定 16 ms 定时器、60 Hz 仿真器），跳过 `cgl_port_frame()`，直接调用 `cgl_screen_frame(&screen, dt_ms)`；此时输入扫描也由调用者以同样的 dt 驱动。

### 4.7 移植清单

- [ ] 已实现 `cgl_display_drv_t`；`init` 失败时返回非零。
- [ ] `set_window` 两端闭区间，且使用面板坐标（模块所需偏移已补上）。
- [ ] `write_pixels` 在启动异步传输后立即返回。
- [ ] `wait_idle` 阻塞到该传输完成，然后释放 CS。
- [ ] `drv->width/height` 等于 `CGL_CFG_SCREEN_W/H`，且为横向。
- [ ] `tick_ms` 返回来自系统节拍的单调毫秒计数。
- [ ] `poll_input`（若使用）只投递事件，由单一生产者驱动，自身不做分发。
- [ ] `cgl_port_bind()` 返回 0。
- [ ] 首帧有画面：调用 `cgl_screen_redraw_all()` 后，面板上出现内容。
- [ ] 颜色正确（未发生字节交换）：红色方块显示为红色。
- [ ] 方向正确：正方形未显示为矩形。

### 4.8 移植故障排查

| 现象 | 可能原因 |
|---|---|
| `cgl_port_bind()` 立即返回非零 | `drv->width/height` 与 `CGL_CFG_SCREEN_W/H` 不一致，或 `init` 失败 |
| 图像整体固定偏移 | 模块可见区位于更大的 GRAM 内，需要在 `set_window` 中补偏移 |
| 图像撕裂、有移动的水平接缝 | `write_pixels` 实际不是异步，或 CS 释放过早 |
| 颜色错误/通道互换 | 字节序问题。RGB565 是本机序，检查是否做了多余的字节交换以及 `COLMOD` 是否设为 16 位 |
| 颜色反相 | IPS 面板通常需要 `INVON` |
| 全屏只有一种颜色（通常是背景色） | 损坏区为空：没有控件调用 `cgl_widget_invalidate()`。调用 `cgl_screen_redraw_all()` |
| 只画了顶部若干行 | 几何不一致：驱动报告竖向而配置为横向（或相反） |
| 帧率约为总线允许值的一半 | `write_pixels` 是同步的，CPU 与总线不再重叠 |
| 大约缺少一条带，或图像跳动 | 交给 `write_pixels` 的缓冲在 `wait_idle` 之前被复用；确认 DMA 确实结束 |
| 编译期 `_Static_assert` 报 `CGL_CFG_ALPHA_BUDGET` | 分组不透明度所需 RAM 超过预算。降低 `CGL_CFG_ALPHA_LEVELS` / `CGL_CFG_BAND_H`，或有意提高预算 |

---

## 5. 基础类型与编译期配置

### 5.1 颜色

`cgl_color_t` 是 16 位本机 RGB565。物理总线/面板的字节序属于显示驱动的职责，框架不介入。

```c
#define CGL_RGB565(r, g, b)   /* 5-6-5 打包 */
```

预定义颜色：`CGL_COLOR_BLACK`、`CGL_COLOR_WHITE`、`CGL_COLOR_RED`、`CGL_COLOR_GREEN`、`CGL_COLOR_BLUE`、`CGL_COLOR_YELLOW`、`CGL_COLOR_CYAN`、`CGL_COLOR_MAGENTA`、`CGL_COLOR_GRAY`、`CGL_COLOR_DARK`、`CGL_COLOR_DIM`、`CGL_COLOR_AMBER`、`CGL_COLOR_CREAM`。

框架中唯一的混合公式（所有混合路径都经过它）：

```c
cgl_color_t cgl_color_blend_q8(cgl_color_t dst, cgl_color_t src, uint16_t alpha_q8);
```

- `alpha_q8` 为 Q8：0 完全保留 `dst`，256 完全变为 `src`。两个端点都是精确的，因此调用者可以安全地传入端点值。
- 取整方式为**截断**（`>>8`）而非四舍五入。这是框架既定行为，改变它会改写所有既有图像的像素值。代价是每级最多 1 LSB 的误差（5 位通道的 3.2%），两级嵌套时最多 2 LSB。

### 5.2 几何

坐标全部为有符号的屏幕像素。矩形两端**闭区间**：`width == x1 - x0 + 1`。

```c
typedef struct { int16_t x, y; }                       cgl_point_t;
typedef struct { int16_t x0, y0, x1, y1; }             cgl_rect_t;
```

| 内联函数 | 语义 |
|---|---|
| `cgl_rect(x0, y0, x1, y1)` | 由四边构造 |
| `cgl_rect_wh(x, y, w, h)` | 由左上角与宽高构造（内部转换为闭区间） |
| `cgl_rect_none()` | 保证为空的矩形（`x0 > x1`） |
| `cgl_rect_is_empty(r)` | 是否为空 |
| `cgl_rect_width(r)` / `cgl_rect_height(r)` | 宽/高 |
| `cgl_rect_contains_point(r, x, y)` | 点是否在矩形内 |
| `cgl_rect_contains_rect(r, o)` | 矩形是否完全包含另一矩形（空矩形返回真） |
| `cgl_rect_intersect(a, b)` / `cgl_rect_union(a, b)` | 交/并（并对空矩形有特判） |
| `cgl_rect_translate(r, d)` | 平移 |

### 5.3 输入事件

```c
typedef enum {
    CGL_EV_NONE = 0,
    CGL_EV_KEY_DOWN,     /* 刚按下                       */
    CGL_EV_KEY_REPEAT,   /* 按住时的自动重复             */
    CGL_EV_KEY_LONG,     /* 超过阈值，只发出一次          */
    CGL_EV_KEY_UP,       /* 松开（hold_ms 为总时长）      */
    CGL_EV_TOUCH_DOWN,
    CGL_EV_TOUCH_MOVE,
    CGL_EV_TOUCH_UP,
    CGL_EV_BACK          /* 逻辑"返回"（编码器侧键/手势/远程） */
} cgl_event_kind_t;

typedef struct {
    uint8_t  kind;      /* cgl_event_kind_t                       */
    uint8_t  key;       /* 键索引；单键板恒为 0                    */
    int16_t  x, y;      /* 触摸坐标（键盘事件为 0）                */
    uint32_t hold_ms;   /* 从按下到本事件经过的时间                */
} cgl_event_t;
```

事件是"一次性动作"，与几何无关，因此不属于控件树；控件树只负责向下分发，是否接收由页面决定。

### 5.4 编译期配置宏

全部开关位于 `include/cytgl/cytgl_config.h`，且几乎都被 `#ifndef` 保护，因此可以由构建系统用 `-D` 覆盖，而不必修改库源码。这一点在多产品共用一份检出时尤其重要。

**面板几何与条带**

| 宏 | 默认 | 作用 |
|---|---|---|
| `CGL_CFG_SCREEN_W` / `CGL_CFG_SCREEN_H` | 320 / 172 | 面板几何的**唯一来源**；驱动几何不匹配时 `cgl_screen_init()` 返回 -1 |
| `CGL_CFG_BAND_H` | 4 | 条带高度。RAM 与 SPI 开窗命令开销之间的折中（两条缓冲共 5 KB） |

**分组不透明度**

| 宏 | 默认 | 作用 |
|---|---|---|
| `CGL_CFG_ALPHA` | 1 | 功能总开关。置 0 时显示层不分配暂存区，`cgl_widget_set_alpha()` 退化为"记录数值但不生效"（会计数），RAM 归零 |
| `CGL_CFG_ALPHA_LEVELS` | 2 | 可同时嵌套的分组层级数，每级占一条带的 RAM。允许范围 1..8，越界由 `_Static_assert` 拦截 |
| `CGL_CFG_ALPHA_LEVEL_STRIDE` | `SCREEN_W * BAND_H` | 每级的像素数，必须不小于实际条带宽度 × 条带高度 |
| `CGL_CFG_ALPHA_BUDGET` | 6144 | 该功能允许占用的 RAM 上限（字节）。超出是**编译期**错误，不会变成运行时栈溢出 |
| `CGL_CFG_ALPHA_BYTES` | 派生 | 由上述三项算出的实际占用，可直接在编译期断言中使用 |

**功能上限**

| 宏 | 默认 | 作用 |
|---|---|---|
| `CGL_CFG_LABEL_MAX_TEXT` | 32 | 每个 `cgl_label_t` 的静态文本缓冲（含结尾 `\0`） |
| `CGL_CFG_GRADIENT_STOPS` | 4 | 一个 `cgl_gradient_t` 的颜色标上限。色标表是描述符**内部**的数组，因此这 4 项是"每个渐变"的 Flash 开销（2 + 4×4 = 18 B），RAM 零开销；超出时 `cgl_gradient_add_stop()` 返回 false 并计入 `cgl_gradient_stops_dropped()` |
| `CGL_CFG_GRADIENT_DITHER` | 1 | 渐变填充的 4×4 有序抖动（见 21.1"色带与有序抖动"）。16 B flash 矩阵、0 B RAM；置 0 时阈值恒为 0，即**与抖动加入之前完全相同的截断**，不是另一种舍入 |
| `CGL_CFG_BUTTON_MAX_TEXT` | 16 | 每个 `cgl_button_t` 的静态标题缓冲（含结尾 `\0`）。比标签的短是有意的：按钮标题是"OK"/"Back"，且一个页面往往持有四五个按钮，每个省下的 16 B 会被付还四到五遍 |
| `CGL_CFG_BLUR_MAX_RADIUS` | 16 | `cgl_canvas_box_blur()` 接受的最大半径。每个方向一遍的滑动窗口是这么大的一个栈数组（`2 x 16 + 1 = 33` 个像素 = 66 B，瞬态，一次一行），所以这个上限是物理的而不是风格上的；超过它会被**拒绝并计数**（`cgl_blur_rejected()`），而不是被悄悄钳位——因为“模糊出来比要求更锐利”与“这个参数没有作用”无法区分。**软边图形不受它限制**：它们的羽化是解析式斜坡，每像素 O(1)，可以和图形一样宽 |
| `CGL_CFG_BLUR_PASSES` | 3 | `cgl_canvas_box_blur()` 每个方向的盒式遍数：一遍是真正的盒式滤波（梯形剖面，拐角可见），三遍已经足够接近高斯，在 5-6-5 屏上分辨不出差别。代价与这个数字成正比 |
| `CGL_CFG_WIDGET_MAX_CHILDREN` | 16 | 单个控件的**直接**子控件上限。该限制被强制执行：超限时 `cgl_widget_add_child()` 返回 false，并计入 `cgl_widget_children_dropped()`。不占用额外 RAM（子链表在构建期遍历计数） |

**径向模块开关**

| 宏 | 默认 | 作用 |
|---|---|---|
| `CGL_CFG_ARC` | 1 | 径向工具箱（着色圆面、渐细抗锯齿指针、圆环仪表）。置 0 时整个模块从链接中消失 |
| `CGL_CFG_WATCH` | 1 | 表盘控件（时基与日历、分度环、三根指针、轴心、玻璃罩）。**要求 `CGL_CFG_ARC`**，二者关系由 `_Static_assert` 检查 |
| `CGL_CFG_WATCH_DIAL_LUT` | 跟随 `CGL_CFG_WATCH` | 是否烘焙两张**默认**表盘查找表（256 项表面 + 33 项凹槽，578 B Flash）。置 0 时表消失，`lut` 为 `NULL` 的表面改用程序化着色，每像素略慢但不占 Flash |
| `CGL_CFG_WATCH_TRAIL` | 跟随 `CGL_CFG_WATCH` | 秒针彗尾：每格亮度 60 B 加一个衰减累加器。这是表盘唯一的逐元素状态，也是内存紧张时最值得编译掉的部分 |
| `CGL_CFG_WATCH_GLASS` | 跟随 `CGL_CFG_WATCH` | 玻璃罩通道：在指针**之上**合成一层反射。纯 Flash 开销，但每帧多一次整盘通道 |

`CGL_CFG_WATCH` 与 `CGL_CFG_ARC` 相互独立是刻意的：工具箱是通用设施，表盘只是它的一个应用。仅设 `-DCGL_CFG_ARC=0` 会在断言处停下，并给出还需同时设置的开关名，这比"一个默认值悄悄把整块表盘拖进工具箱"更好。

**表盘几何（默认值，不是限制）**

`cgl_watch_geometry_default()` 由下列宏填充 `cgl_watch_geom_t`；想改盘面尺寸时改自己的结构体即可，无需触碰这些宏。

| 宏 | 默认 | 含义 |
|---|---|---|
| `CGL_CFG_WATCH_CX` / `_CY` | 86 / 86 | 盘面中心 |
| `CGL_CFG_WATCH_R_FACE` | 80 | 盘面半径 |
| `CGL_CFG_WATCH_R_RING` / `_RING_W` | 75 / 3 | 秒环中心半径与环宽 |
| `CGL_CFG_WATCH_R_WELL_IN` / `_WELL_OUT` | 71 / 79 | 秒环凹槽截面的内外半径 |
| `CGL_CFG_WATCH_R_TICK_OUT` | 70 | 分度刻线外端半径 |
| `CGL_CFG_WATCH_R_TICK_HOUR_IN` / `_MIN_IN` | 64 / 67 | 时标、分标刻线内端半径 |
| `CGL_CFG_WATCH_R_HOUR` / `_MINUTE` / `_SECOND` | 42 / 62 / 71 | 三根指针的针尖半径 |
| `CGL_CFG_WATCH_R_TAIL` | 14 | 秒针配重尾长 |
| `CGL_CFG_WATCH_R_HUB` | 5 | 轴心半径 |
| `CGL_CFG_WATCH_R_HOUR_BASE` / `_MINUTE_BASE` | 14 / 16 | 指针在轴心后方的回伸长度（指针为渐细刃形，宽端藏在轴心下） |
| `CGL_CFG_WATCH_HOUR_W_BASE` / `_W_TIP` | 13 / 4 | 时针在轴心处与针尖处的全宽 |
| `CGL_CFG_WATCH_MINUTE_W_BASE` / `_W_TIP` | 11 / 3 | 分针同上 |
| `CGL_CFG_WATCH_SECOND_W` | 3 | 秒针宽度 |
| `CGL_CFG_WATCH_SHADOW_PX` / `_SHADOW_ALPHA` | 2 / 77 | 指针投影的偏移（右下）与浓度（Q8，30% 读作"指针浮在盘面上"） |
| `CGL_CFG_WATCH_TICK_MS` | 100 | 秒针"跳动"走法的时间分辨率：指针停在本秒刻度上，最后 100 ms 是把它带到下一格的抽击 |
| `CGL_CFG_WATCH_REVEAL_MS` | 760 | 入场扫描（12:00 → 当前时刻）时长 |
| `CGL_CFG_WATCH_PULSE_MS` | 620 | 分钟跳变时的闪光时长 |
| `CGL_CFG_WATCH_TRAIL_MS` | 2400 | 彗尾余辉时长。需大于一个跳动间隔数倍，否则"彗尾"只有一个亮点 |
| `CGL_CFG_WATCH_SECOND_MODE` | 1 | `cgl_watch_anim_default()` 的初值：1 = 每秒一步的机械跳动，0 = 连续扫秒。注意这是**运行时字段** `cgl_watch_anim_t` 的初始值，应用可在设置界面中两者兼有 |

**输入与手势（cgl_touch.h）**

| 宏 | 默认 | 作用 |
|---|---|---|
| `CGL_CFG_TOUCH_SLOP_PX` | 6 | 把一次按压变成拖拽的位移。刻意大于 1 像素：手指从来不真正静止，slop 取 1 会让每次点按都变成一次永不触发的微拖拽 |
| `CGL_CFG_TOUCH_SWIPE_MIN_PX` | 30 | 判定为滑动所需的主导轴最小位移 |
| `CGL_CFG_TOUCH_SWIPE_MIN_SPEED_PX_S` | 500 | 判定为滑动所需的最小平均速度（像素/秒）。单独用距离会把"用一秒拖 200 px"判成滑动 |
| `CGL_CFG_TOUCH_LONG_MS` | 600 | 长按阈值。与主流移动系统一致，因此"长按返回"的手感与用户另一只手上的手机相同 |
| `CGL_CFG_TOGGLE_MS` | 160 | `cgl_toggle` 旋钮的行程时长。刻意短：开关是直接操作控件，超过约 200 ms 读起来是"卡"而不是"动画" |
| `CGL_CFG_ICON_MAX_SCALE` | 8 | `cgl_icon` 对掩码施加的最大整数放大倍数。封的是**工作量**（每个置位比特填一个实心方块，即 `scale^2`），不是 RAM；超范围的值被拒绝并计数，而不是被钳制 |
| `CGL_CFG_LIST_BAR_W` | 3 | `cgl_list` 滚动条的粗细，预留在 frame 右边缘**以内**。它是排版数字而不是装饰：显示时行会按它内缩，而一个窄到放不下"滚动条 + 一个字形"的列表会隐藏滚动条，而不是让文字压在它下面 |

**时间**

| 宏 | 默认 | 作用 |
|---|---|---|
| `CGL_CFG_CLOCK_STEP_MS` | 16 | 逻辑步长 |
| `CGL_CFG_CLOCK_MAX_STEPS` | 4 | 单帧最多执行多少逻辑步（防卡顿追补的上限） |

**页面与转场**

| 宏 | 默认 | 作用 |
|---|---|---|
| `CGL_CFG_PAGE_STACK_MAX` | 4 | 页面栈深度（定长数组，无堆） |
| `CGL_CFG_TRANSITION_MS` | 220 | 滑动/覆盖/淡入淡出系列的默认时长；0 表示这些类型瞬间切换 |
| `CGL_CFG_GENIE_MS` | 320 | Genie 吸入的默认时长。比滑动略长是刻意的：吸入是几何形变，形状本身需要被看清 |
| `CGL_CFG_TRANSITION_EASE` | `CGL_EASE_OUT_CUBIC` | 上述系列的默认缓动曲线 |
| `CGL_CFG_GENIE_OUT_EASE` | `CGL_EASE_IN_QUAD` | 被吸走时：先蓄力再甩出 |
| `CGL_CFG_GENIE_IN_EASE` | `CGL_EASE_OUT_CUBIC` | 倒出时：稳定刹停 |
| `CGL_CFG_S_OUT_EASE` / `CGL_CFG_S_IN_EASE` | 同 Genie 两向 | S 形吸附的两向曲线。与竖向吸入完全相同：区别在几何路径，不在时间 |
| `CGL_CFG_GENIE_NARROW_Q8` | 64 | 完全吸入时靠近吸入口一端的宽度（Q8，64 = 25%）。越大越像喇叭，越小越像锥子 |
| `CGL_CFG_GENIE_DROP_PX` | 6 | 吸入口位于页面下边缘之下多少像素（置于屏幕外，末帧不留残影） |
| `CGL_CFG_S_AMP_MAX_Q8` | 160 | S 形路径最大横向偏移（Q8）的**上限**，同时是单调性边界。数学上界为 682（超过后邻行落点会交叉、画面折叠）；默认值 160 正是 320 像素面板由"半屏宽"推导出的值，因此上限与推导值在构造上一致 |
| `CGL_CFG_S_DROP_PX` | `CGL_CFG_GENIE_DROP_PX` | S 形吸入口位于右下角之下多少像素 |

**输入与调色板**

| 宏 | 默认 | 作用 |
|---|---|---|
| `CGL_CFG_INPUT_QUEUE` | 8 | 输入环形队列长度，**必须为 2 的幂** |
| `CGL_CFG_BG_COLOR` / `_FG_COLOR` / `_ACCENT_COLOR` | `CGL_COLOR_DARK` / `CGL_COLOR_CREAM` / `CGL_COLOR_AMBER` | 内置控件与转场遮罩的默认颜色 |

### 5.5 重定向配方

**更小的面板或更紧的 RAM 预算**

1. 把 `CGL_CFG_SCREEN_W/H` 设为实际面板尺寸，并让 `drv->width/height` 与之匹配。
2. RAM 不足时先设 `CGL_CFG_ALPHA 0`：这是最省事的大额回收，代价只是失去"透视组"能力。
3. 再把 `CGL_CFG_BAND_H` 降到 2，代价是每帧的 SPI 开窗命令变多。

**更大的面板或更充裕的 RAM**

1. 把 `CGL_CFG_BAND_H` 提到 8 或 16，减少开窗命令开销。
2. 若嵌套半透明层，提高 `CGL_CFG_ALPHA_LEVELS`。
3. 相应提高 `CGL_CFG_ALPHA_BUDGET`，否则构建会按设计失败。

**内存核算**

- 条带缓冲：`2 × CGL_CFG_SCREEN_W × CGL_CFG_BAND_H × 2` 字节。默认值为 5 KB。
- 分组不透明度暂存：`CGL_CFG_ALPHA_LEVELS × CGL_CFG_ALPHA_LEVEL_STRIDE × 2` 字节。默认值为 5 KB。
- 二者都由 `cgl_display_t` 持有，而该实例通常静态存在于移植层。

---

## 6. 画布与软件光栅化

### 6.1 模型

一块画布 = 一个 `width × height` 的水平条带缓冲 + `origin_y`（本条带首行对应的屏幕行号）+ 裁剪窗口（**屏幕坐标**）+ `pan`（本级的平移）+ `warp`（可选的**非线性**变形）+ 分层暂存区（分组不透明度）。

```c
typedef struct {
    cgl_color_t *buf;       /* width x height 像素，行优先            */
    int16_t  width;         /* 每行像素数                            */
    int16_t  height;        /* 本条带行数                            */
    int16_t  origin_y;      /* 条带第 0 行对应的屏幕 y               */
    cgl_rect_t clip;        /* 裁剪窗口，屏幕坐标，闭区间             */
    cgl_point_t pan;        /* 本级平移；图元坐标先加它再裁剪/落像素   */
    const cgl_warp_t *warp; /* 非空 = 本子树经过吸入变形绘制          */
    cgl_rect_t src_clip;    /* **源坐标**下的裁剪窗口；仅在 warp 生效时参与测试 */

    /* 分组不透明度 */
    cgl_color_t *alpha_scratch;  /* 与条带缓冲几何完全相同的分层暂存区 */
    uint32_t alpha_stride;       /* 每层像素数（>= width * height）     */
    uint8_t  alpha_levels;       /* 暂存区层数                          */
    uint8_t  alpha_used;         /* 当前已嵌套层数                      */

    uint16_t ink_alpha_q8;       /* 墨色不透明度：混合类图元的不透明度   */
} cgl_canvas_t;
```

坐标流水线：

```
图元坐标 --(+pan)--> 屏幕坐标 --(warp)--> 目标坐标 --(clip / 条带内行号)--> 像素
                                   `-- src_clip 在 warp **之前**按源坐标剔除
```

**只有一条规则**：每个公共图元函数对自己的坐标平移一次；内部函数只接受屏幕坐标。`cgl_canvas_clear_clip()` 以裁剪窗口自身作为矩形，因此刻意走无平移的内部路径。

### 6.2 初始化与状态

| API | 语义 |
|---|---|
| `cgl_canvas_init(c, buf, width, height, origin_y)` | 绑定条带缓冲。`origin_y` 为条带首行的屏幕行号 |
| `cgl_canvas_get_clip(c)` / `set_clip(c, clip)` / `reset_clip(c)` | 读写裁剪窗口（屏幕坐标） |
| `cgl_canvas_get_pan(c)` / `set_pan(c, pan)` | 读写平移。调用者负责成对恢复；控件树遍历采用保存/恢复正常而非增量修改 |
| `cgl_canvas_set_ink_alpha(c, alpha_q8)` / `get_ink_alpha(c)` | 设置/读取混合类图元的墨色不透明度（见 6.6） |
| `cgl_canvas_set_warp(c, w)` / `get_warp(c)` | 安装/移除变形描述符（`NULL` 表示关闭） |
| `cgl_canvas_map_y(c, y)` / `map_x(c, x, y)` | 源坐标 → 目标坐标；无 warp 时是恒等映射。传入的必须是**已加 pan 的屏幕坐标**，且 `map_x` 需要该像素所在的源行号 |
| `cgl_canvas_map_rect(c, r)` | 源矩形在目标空间中的**保守**包围盒（无 warp 时就是自身）。控件树用它做剔除 |
| `cgl_canvas_set_src_clip(c, clip)` / `get_src_clip(c)` | 源坐标裁剪窗口，仅在 warp 生效时参与测试 |
| `cgl_canvas_src_window(c)` | 仍能落到本条带的**源空间**窗口（闭区间，屏幕坐标）。自行逐行扫描形状的绘制器用它界定扫描范围 |
| `cgl_canvas_row(c, y)` | 直接取行指针。`y` 是**屏幕行号**，此函数**不加 pan**；调用者必须自行加 pan 并遵守裁剪 |
| `cgl_canvas_set_alpha_scratch(c, scratch, levels, stride_px)` / `alpha_room(c)` | 安装/移除分层暂存区，查询还可嵌套几层 |
| `cgl_canvas_copy_rect(c, dst, r)` | 把当前缓冲在 `r` 内的像素拷贝到 `dst`；`dst` 必须与本缓冲**几何相同** |
| `cgl_canvas_blend_src_q8(c, r, src, alpha_q8)` | 逐像素源混合：`dst = dst*(1-a) + src*a`，`src` 与本缓冲几何相同 |

### 6.3 图元

| 图元 | 说明 |
|---|---|
| `cgl_canvas_clear` / `clear_clip` | 清除整条带 / 仅清除裁剪窗口 |
| `cgl_canvas_pixel` | 单像素 |
| `cgl_canvas_hline` / `vline` | 水平线 / 垂直线 |
| `cgl_canvas_line` | Bresenham 直线，1 像素宽 |
| `cgl_canvas_fill_rect` / `rect` | 实心矩形 / 矩形轮廓 |
| `cgl_canvas_disc` | 实心圆盘（中点圆算法） |
| `cgl_canvas_dot` | 尺寸 1..3 的实心方点，以 `(cx, cy)` 为中心。比 `disc` 便宜，且保持相邻点之间的负空间，这正是点阵徽标可读的原因 |
| `cgl_canvas_circle` | 1 像素宽的**抗锯齿**圆轮廓，等价于"半径 `r`、宽 1 的圆弧"（环带 `r ± 0.5`）。半径 `<= 0` 画出一个抗锯齿像素：退化为点是合法结果，不是错误 |
| `cgl_canvas_line_thick` | 带**圆头端帽**的粗线段，抗锯齿。`thickness <= 1` 走普通 Bresenham 路径，与 `cgl_canvas_line()` 逐像素完全相同 |
| `cgl_canvas_arc` | 带圆头端帽的抗锯齿粗圆弧：圆环/仪表/径向进度的基础图元。`radius <= 0` 退化为直径 `thickness` 的抗锯齿圆点 |
| `cgl_canvas_pixel_blend_q8` | 单像素按覆盖率 `cov_q8/256` 混合。抗锯齿笔画的基本构件，也供自定义光栅器使用 |
| `cgl_canvas_blit` | 无缩放位块传送（源坐标需自行扣回 pan） |
| `cgl_canvas_fill_rect_blend_q8` | 用**单一常量颜色**对矩形做 Q8 alpha 混合填充 |
| `cgl_canvas_fill_rect_blend` | 固定 50/50 混合填充（与裁剪窗口求交后填充） |

圆弧的完整圆环写法：

```c
cgl_canvas_arc(c, cx, cy, radius, thickness, 0u, CGL_ANGLE_TURN, color);
```

`sweep` 的类型是 `uint32_t` 而非 `cgl_angle_t`，原因是 `cgl_angle_t` 在一圈处回绕，"整圈"（`CGL_ANGLE_TURN`）会与"零"无法区分。大于一圈的 `sweep` 合法，会自然回绕；`sweep == 0` 什么也不画，这正是每个调用者都需要的"空仪表"状态。

### 6.4 抗锯齿径向图元：四条需要事先知道的性质

圆、粗线、圆弧是抗锯齿的；矩形、水平线、圆盘、方点不是。矩形和水平线没有需要消除的锯齿；而圆、指针、圆环除了锯齿别无他物——切线接近 45° 处会有两三像素深的台阶，在 250 dpi 上读作毛刺而不是曲线。因此上述笔画携带逐像素**覆盖率**（0..256）并混合，而 `fill_rect` / `line` / `disc` / `dot` 保持锐利：它们是点阵/条形/面板的热路径，那里一个像素就是一个像素。

覆盖率的计算在**平方距离**域完成（两次乘法），用线性化 `(r² − d²)/(r + d) == r − d` 并在边界附近细化一次，光栅器中没有任何 `sqrt`。

1. **笔画的边界像素是混合像素**，"这个像素是不是笔画颜色"只能问内部像素。一个 1 像素宽的抗锯齿笔画**不存在**任何完全覆盖的像素（它触及的每个像素都落在渐变上），因此需要看起来是实心的边框或细线应以 2 像素索取。
2. **绘制宽度恰好等于 `thickness`**，奇偶均可。抗锯齿消除了早期实现中"只能为奇数"的限制。
3. **端帽是圆的**，因此笔画在两端各比线段/圆弧请求的长度最多多出 `thickness / 2` 像素。需要严格装进某个盒子的调用者应当自行缩短几何。
4. **开销与笔画面积成正比**。`line_thick` 沿**主轴**行走并逐步推导次轴范围（因此斜置细笔画不必为包围盒的空角付费）；`arc` 逐屏幕行行走，每行半宽由 `cgl_math_isqrt()` 得到。圆弧**直接**光栅化形状，不沿角度采样——这也是"增大 sweep 不会让已画部分移动"的原因（按角度步进采样的网格在步长变化时会重新放置每一个戳记，用那种方式构建的仪表在扫动时会抖动）。

### 6.5 变形（warp）

`pan` 是**线性**的：每个图元被同一位移平移。`warp` 是它的非线性版本：源坐标（已加 pan 的"静止屏幕坐标"）按下列规则映射到目标坐标。

```
行：y' = ty + (y - ty) * (1 - p)                  单调，步长 0 或 1
列：x' = cx' + (x - cx) * k(y) / 256 + S(y)        k(y) 落在 [0, 256]
```

```c
typedef struct {
    int16_t  src_y0;        /* 源行区间起点（页面静止时所处的屏幕行） */
    int16_t  src_h;         /* 源行数（= 页面高度）                  */
    int16_t  cx;            /* 源中心列：收窄的轴                    */
    int16_t  tx, ty;        /* 吸入口坐标                            */
    uint16_t progress_q8;   /* 0 = 恒等；256 = 完全吸入一点           */
    uint16_t narrow_q8;     /* 远端（靠吸入口一端）的宽度系数，Q8      */
    uint16_t row_step_q8;   /* 归一化步长 = 256*256/src_h            */
    uint16_t s_amp_q8;      /* 横向 S 路径最大偏移，Q8；0 = 无 S 路径  */
} cgl_warp_t;
```

关键性质：

- `p = 0` 时整个映射是**精确恒等**（行向下取整、列四舍五入，二者都可推导），因此把 p 从 0 拉到 256 就是"从原样到完全吸入一点"。这也是页面切换首帧看不出跳变的原因。
- 行映射的步长恒为 0/1，因此**离散写入不会留下空洞**（目标行可由源行直接算出，无需反查），并且保证变形前后的前后遮挡顺序不变。
- 行向下取整、列四舍五入并非任意选择：屏幕只有 172 行而吸入口位于屏幕边缘，那里 `floor(d*(1-eps)) == d`，所以小 p 时行映射是精确恒等；若列也向下取整，就会在画面中央裂开一道缝（右半部分整体左移一个像素）。
- `src_clip` 是**源坐标**下的裁剪窗口，仅在 warp 生效时参与测试。变形是"画完之后再形变"，因此裁剪天然属于源空间。
- **剔除不能用源 frame**：变形是压缩的，当页面被吸到屏幕另一端时源框与目标框可能完全不重叠，用源框剔除会只画整页的顶部几行。应使用 `cgl_canvas_map_rect()` 给出的保守包围盒。
- **`CGL_WF_CLIP` 必须留在源空间**：在变形的子树内它改的是 `src_clip` 而不是目标 `clip`。
- **逐行扫描必须绑定到条带的原像而不是条带本身**：一个图元在每个条带各绘制一次，其行扫描必须裁到真正能落到该条带的行。`cgl_canvas_arc()` / `line_thick()` / `disc()` 都这么做，自带光栅器的控件应当通过 `cgl_canvas_src_window()` 同样处理。在有 warp 时该窗口**远高于**条带，这正是该函数存在的意义：没有它，每个形状都要在全部 43 个条带里完整走一遍，再叠加逐像素的 warp 映射，帧率会崩坏。
- `hit_test` 不做变形的反查：变形只存在于**转场期间**，而转场期间输入被锁定（见 13.8），因此命中测试发生时 `warp` 恒为 `NULL`。

`cgl_warp_t` 由调用者持有，控件只保存指针。转场期间它由导航器持有。

### 6.6 墨色不透明度（ink alpha）

```c
void     cgl_canvas_set_ink_alpha(cgl_canvas_t *c, uint16_t alpha_q8);  /* 0..256 */
uint16_t cgl_canvas_get_ink_alpha(const cgl_canvas_t *c);
#define  CGL_CANVAS_INK_OPAQUE 256u
```

它使**单个图元**半透明，不需要任何额外内存，是"这个圆环按 40% 画"的实现方式。它通过缩放图元本已算出的覆盖率生效，因此边缘仍然抗锯齿，结果仍是框架唯一的混合公式，而不是第二个公式。

哪些图元遵守它：所有经过 `canvas__blend()` / `canvas__store()` 的路径，即 `cgl_canvas_arc()`、`circle()`、`disc()`、`line_thick()`（厚度 > 1）以及 `pixel_blend_q8()`。**锐利**的快速路径（`fill_rect`、`line`、`hline`、`vline`、`dot`、`clear`，以及 1 像素宽的 `line_thick`）不读它：它们是字节写入，而"画一个半透明实心矩形"已经有自己的门——`cgl_canvas_fill_rect_blend_q8()`。

**它是状态而不是参数，且不会自动保存恢复。** 设置、绘制、再设回 `CGL_CANVAS_INK_OPAQUE`；`cgl_arc.h` 中的 `cgl_arc_draw_*()` 包装函数就是在一调用外围做这件事。超过 256 的值被钳位。

### 6.7 画布侧的分组不透明度接口

画布只提供机制，策略在控件层（见 9.3）。四个调用：`set_alpha_scratch()` 安装分层缓冲，`alpha_room()` 查询剩余层数，`copy_rect()` 拷贝背景，`blend_src_q8()` 按 alpha 合成回去。逐条带的合成流程：

```
1) 把本条带中被该控件覆盖的区域拷贝进暂存区（= 背景副本）
2) 把整棵子树**按常规**渲染进该暂存区
   —— 实现只是临时把 c->buf 指向暂存区：条带几何完全一致，因此 pan / warp /
      clip / src_clip 全部原样有效，**连 cgl_canvas_row() 的裸指针使用者
      （字体、自定义控件）也自动跟随**。图元代码零改动。
3) 按 alpha 把暂存区混回条带缓冲：band = band*(1-a) + scratch*a
4) 还原 c->buf
```

两条值得记住的性质：

- **不需要覆盖掩码。** 第 3 步对"没有被绘制的像素"是恒等变换（那里暂存区仍等于背景，`band*(1-a) + band*a == band`）。这就是它比"先保存背景、再通过掩码混回"更省 RAM 的原因。
- **嵌套是精确的。** 把分组渲染到"背景的副本"上再按 alpha 混回，与"把分组渲染到透明层再合成"在数学上等价（可由归纳证明），因此两层嵌套就是逐级施加各自 alpha，没有漂移。

`cgl_display_t` 中的 `alpha[]` 与 `band[]` 一起，构成分组不透明度的全部内存；`CGL_CFG_ALPHA = 0` 时该成员根本不存在。

### 6.8 陷阱

- `cgl_canvas_row()` **不加 pan**。它返回裸缓冲指针，因此绕过图元函数使用它的快速路径（如字体代码）必须自行加 pan，否则会出现"矩形跟着子树移动、文字留在原地"。
- `clip` 永远是**屏幕坐标**（不含 pan），pan 只作用于传给图元的坐标。因此"把 clip 再喂给 fill_rect"会平移两次。
- 图元的坐标是"本级的坐标"；`pan` 由遍历器按层级累加，控件自身不需要知道祖先的平移。

---

## 7. 整数数学

该模块是**基础模块**：只依赖 `<stdint.h>`，因此画布可以向下包含它，而画布本身仍不得向上依赖 `cgl_anim` / `cgl_widget`。它存在的理由是径向绘图需要"角度 → 点"的映射，而框架拒绝 libm：`sinf()` / `cosf()` 会把软浮点/64 位辅助函数一起拖进来，而"无三角画圆"的技巧（`x*x + y*y <= r*r`）只能画整圆，无法回答"表盘上 10:09 在哪里"。

实现是一个四分之一波表加线性插值的模块：65 个 `int16` 表项（130 字节 Flash、无 RAM、无 libm）。

### 7.1 角度约定

```c
typedef uint16_t cgl_angle_t;     /* 1/65536 圈 */
#define CGL_ANGLE_TURN     65536u            /* 注意：unsigned int，不是 cgl_angle_t */
#define CGL_ANGLE_QUARTER  ((cgl_angle_t)16384u)   /* 6 点钟 */
#define CGL_ANGLE_HALF     ((cgl_angle_t)32768u)   /* 9 点钟 */
#define CGL_ANGLE_UP       ((cgl_angle_t)49152u)   /* 12 点钟 */
#define CGL_ANGLE_DEG(d)   ((cgl_angle_t)(((uint32_t)(d) * 65536u) / 360u))
#define CGL_ANGLE_FROM_U8(a) ((cgl_angle_t)((uint16_t)(a) << 8))
#define CGL_ANGLE_TO_U8(a)   ((uint8_t)((uint16_t)(a) >> 8))
```

约定为屏幕空间、y 轴向下：

```
角度 0        -> +x（3 点钟）
角度增大      -> 朝 +y，即屏幕上**顺时针**
CGL_ANGLE_UP  -> -y（12 点钟）        x = cx + r*cos(a), y = cy + r*sin(a)
```

- **16 位而不是 8 位。** 可选模块使用 8 位角度（相机矩阵足够），但任何用户会盯着看其移动的量都不够：8 位每步 1.41°，在 70 像素半径上指针端点移动 1.7 像素，秒针会每秒可见地跳 3 次而不是扫动。16 位使步长为 0.007 像素，无需对位置做插值。两个世界的边界上用 `CGL_ANGLE_FROM_U8()` / `CGL_ANGLE_TO_U8()` 转换。
- **Q8 而不是 Q15。** 与框架其余部分一致（补间曲线、alpha、变形的 `progress_q8`），且误差已在像素栅格之下：满量程的 0.5/256 在 100 像素半径上是 0.2 像素。Q15 只会让每个使用方写 `(int32_t)r * v >> 15`。
- **`cgl_angle_t` 在一圈处回绕。** 这正是它"转角分数"而非长度的含义，其后果是"整圈"无法写成 `cgl_angle_t`（会等于 0），因此圆弧图元的 `sweep` 使用更宽的 `uint32_t`。`CGL_ANGLE_TURN` 刻意是 `unsigned int`，应在更宽的算术中使用再向下转型。

### 7.2 API

| API | 语义 |
|---|---|
| `int16_t cgl_sin_q8(cgl_angle_t a)` | 正弦，范围 −256..256，256 精确表示 1.0 |
| `int16_t cgl_cos_q8(cgl_angle_t a)` | 余弦（同一张表，超前四分之一圈） |
| `void cgl_math_polar(cgl_angle_t a, int16_t radius, int16_t *dx, int16_t *dy)` | 角度 + 半径 → 相对中心的整像素偏移：`dx = round(r*cos/256)`，`dy = round(r*sin/256)`。`radius` 可取 0..32767，任一输出可为 `NULL` |
| `void cgl_math_polar_q6(int16_t cx, int16_t cy, cgl_angle_t a, int16_t radius, int32_t *x_q6, int32_t *y_q6)` | 同一映射的 **Q6**（1/64 像素）形式，围绕任意中心。`x_q6 = cx<<6 + (r*cos)>>2` |
| `uint16_t cgl_math_frac_q8(int32_t value, int32_t vmin, int32_t vmax)` | `(value − vmin)/(vmax − vmin)` 的 Q8 表示（0..256，四舍五入）。`vmax <= vmin` 视为被拒绝的范围，画出空值而不做除零 |
| `uint32_t cgl_math_isqrt(uint32_t v)` | `floor(sqrt(v))`，无 libm、无浮点 |
| `uint16_t cgl_angle_deg(cgl_angle_t a)` | 角度的整度数读数，0..359。这是**数学**读数（0 = +x = 3 点钟），供显示与测试使用，不供绘制使用 |

三个实现层面的要点：

- **`cgl_math_polar()` 四舍五入到最近，这一点是承重的**：截断的 `>> 8` 会把两个轴各自独立地偏向原点，即本应落在半径 r 上的点最远会落到 r 以内 1.4 像素。偏差不会互相抵消——由这些点画出的圆环会明显小于标称半径。
- **`cgl_math_isqrt()` 的用法**：Q16 输入得到 Q8 输出，因为 `sqrt(x*65536) == sqrt(x)*256`。于是 `cgl_math_isqrt(r_q8*r_q8 - dy_q8*dy_q8)` 直接给出圆的一行在 Q8 下的半宽，调用点无需任何缩放算术——`cgl_canvas_arc()` 正是这样逐行走的。算法为逐位（恢复余数）法，最多 16 次移位/比较/减法，开销有确定上界，而不是迭代次数依赖初值的牛顿迭代。
- **`cgl_math_frac_q8()` 是"值到进度"的唯一实现**，由 `cgl_bar`（线性填充）与 `cgl_arc_gauge`（角向扫掠）共用，因此两者不可能对"一半在哪里"给出不同答案。内部全用无符号 32 位：`vmax − vmin` 在 `INT32_MIN..INT32_MAX` 上不是合法的 `int32_t`，但是完全合法的 `uint32_t`。小数位由移位/减法长除法得到，而不是 `(off << 8) / span`——后者在范围宽于 2²³ 时溢出，而 `int64` 在本项目中是被禁止的（会从 libgcc 引入 `__aeabi_ldivmod`）。

---

## 8. 字体与文本

### 8.1 字形存储格式

点阵布局为**行优先**，一个字节表示同一行的 8 个水平像素，**bit0 是最左像素**：

```
字节索引 = row * bytes_per_row + (column / 8)
位  索引 = column % 8
```

这是经典厂商 ASCII 表的布局，因此任何该格式的字形表填入一个 `cgl_font_t` 即可使用。

```c
typedef struct {
    uint8_t width;        /* 字形单元宽度（像素）              */
    uint8_t height;       /* 字形单元高度（像素）              */
    uint8_t bytes;        /* 每个字形的字节数 = bytes_per_row * height */
    const uint8_t *data;  /* 字形表，按 ASCII 顺序从 first 开始 */
    uint8_t first;        /* 首个编码字符                      */
    uint8_t last;         /* 末个编码字符                      */
} cgl_font_t;
```

### 8.2 API

| API | 语义 |
|---|---|
| `extern const cgl_font_t cgl_font_8x16` | 8×16 ASCII 字体，可打印范围 `0x20..0x7E`（默认） |
| `extern const cgl_font_t cgl_font_12x24` | 12×24 ASCII 字体，在 250 dpi 上可读 |
| `int16_t cgl_font_text_width(const cgl_font_t *font, const char *text)` | 字符串像素宽度，`NULL`/空串返回 0。等宽字体下即"字符数 × 字形宽度" |
| `int16_t cgl_font_draw_text(c, font, x, y, text, fg)` | 透明背景绘制，返回前进宽度 |
| `int16_t cgl_font_draw_text_bg(c, font, x, y, text, fg, bg)` | 用背景色填充字形单元（不透明），返回前进宽度 |

文本绘制逐行直接写 `cgl_canvas_row()`，因此它**自己加 pan**。省略这一步的症状是"在平移的子树里矩形跟着动、文字不动"。两套字体都是等宽点阵，非 ASCII 字符（`< 0x20` 或 `> 0x7E`）不在表内。

生成新字号或新字体的工具见 18.6 节。

---

## 9. 控件树

### 9.1 结构

```c
struct cgl_widget
{
    const cgl_widget_vt_t *vt;   /* type / draw / update / event */
    const char *name;            /* 调试用 */
    cgl_rect_t frame;            /* 绝对屏幕矩形 */
    cgl_point_t offset;          /* 本子树的平移（转场/滚动/抖动） */
    const cgl_warp_t *warp;      /* 本子树的非线性变形（Genie 吸入） */
    cgl_widget_t *parent, *first_child, *last_child, *next;
    uint16_t flags;              /* CGL_WF_VISIBLE | CGL_WF_CLIP */
    uint8_t alpha_q8;            /* 组不透明度；255 = 不透明（默认） */
    void *user;
};
```

`alpha_q8` 被刻意放在 `flags` 之后：该位置本来就是对齐填充，因此这个字段**不占用任何额外字节**（结构体总大小仍为 48 B）。

| 标志 | 含义 |
|---|---|
| `CGL_WF_VISIBLE` | 参与绘制、更新与命中测试（清除后整棵子树被跳过） |
| `CGL_WF_CLIP` | 子控件被裁剪到本控件的 frame（`cgl_widget_init()` 默认设置）。绘制与命中测试**都**遵守它：后代画在祖先裁剪窗口之外的部分也不会在那里被命中。未设置该标志的控件可以画到 frame 之外，其子控件在那里仍然可达 |

位 `0x0004` 曾用于 `CGL_WF_OPAQUE`（"本控件铺满自己的 frame"）。它由 `cgl_widget_init()` 设置，但**没有任何代码读取**，因此已被移除：仍然引用该名字的代码会直接编译失败，而不是得到静默错误的结果。不透明度的开关是 `alpha_q8` / `cgl_widget_set_alpha()`，其语义是**组**不透明度。

```c
typedef struct
{
    const char *type;
    void (*draw)(cgl_widget_t *w, cgl_canvas_t *c);
    void (*update)(cgl_widget_t *w, uint32_t dt_ms);
    bool (*event)(cgl_widget_t *w, const cgl_event_t *ev);   /* 可选，NULL = 不处理 */
} cgl_widget_vt_t;
```

`event` 返回 `true` 表示"我已消费"，遍历停止；返回 `false` 表示继续传递。虚表必须用指定初始化器书写。

### 9.2 构建与遍历

| API | 语义 |
|---|---|
| `cgl_widget_init(w, vt, name, frame)` | 初始化：默认置 `CGL_WF_VISIBLE \| CGL_WF_CLIP`，`alpha_q8 = CGL_ALPHA_OPAQUE` |
| `bool cgl_widget_add_child(parent, child)` | 把 `child` 追加到子链表末尾，即在较早的同级之上绘制。**返回值必须检查**：参数为 `NULL`、子控件已有父控件（需先 `remove_child()`，静默改父会破坏旧链表）、或父控件已有 `CGL_CFG_WIDGET_MAX_CHILDREN` 个子控件时返回 `false`。每次拒绝计入 `cgl_widget_children_dropped()` |
| `cgl_widget_remove_child(child)` | 仅解除链接，不销毁 |
| `cgl_widget_set_frame(w, frame)` | 设置绝对屏幕矩形并标记损坏 |
| `cgl_widget_set_visible(w, visible)` | 可见性（清除后整棵子树不绘制、不更新、不命中） |
| `cgl_widget_set_offset(w, dx, dy)` | 本子树的平移；同时标记"移动前"与"移动后"两个区域损坏 |
| `cgl_widget_set_warp(w, warp)` | 本子树的变形；传 `NULL` 恢复。描述符由调用者持有，控件只存指针 |
| `cgl_widget_raise(w)` | 移到同级末尾（绘制在最上层） |
| `cgl_widget_draw_tree(w, c)` | 先序遍历：父先于子，同级按插入顺序 |
| `cgl_widget_update_tree(w, dt_ms)` | 推进本子树的动画；只到达可见子树 |
| `cgl_widget_hit_test(w, x, y)` | 命中的最深层可见控件；同级之间**最后一个**命中者胜出 |
| `cgl_widget_dispatch_event(w, ev)` | 深度优先（父先于子）；第一个返回 `true` 的控件消费该事件 |

**绘制顺序即子链表顺序**：后加入的绘制在上层，`cgl_widget_raise()` 把某个控件移到最上层。

`cgl_widget_hit_test()` 有两点刻意不回答的情况：

- **裁剪被遵守。** 带 `CGL_WF_CLIP` 的控件把子控件约束在自己的 frame 内，因此画在祖先裁剪窗口之外的后代也不会在那里被命中。未设置该标志的控件可以画到 frame 之外，其子控件在那里仍可达——这是两者的既定区别，而非疏漏。
- **经过变形的子树完全不被命中。** 变形把像素搬到了别处，而命中测试没有它的逆映射；从未变形的 frame 报告命中等于命中屏幕上并不存在的像素。转场期间输入本来就被锁定（见 13.8），因此当前这是安全网而非可依赖的行为。

### 9.3 三种子树级机制

**平移（`offset`）**：遍历器进入控件时把 `offset` 加到画布 `pan` 上，离开时恢复。因此"把整页滑出去"只需给页面根控件设置一个 offset，不必改动任何子控件的 frame，也不必重建树，剔除与命中测试自动正确。注意 `offset` 作用于"本控件及其整棵子树"，而不只是子控件；页面根控件通常是整屏，因此它滑动时自己的背景也随之移动，这正是期望行为。

**变形（`warp`）**：同样作用于整棵子树。进入本级时装入画布，离开时恢复。两处必须同时改动，否则会出错（详见 6.5）。

**组不透明度（`alpha_q8`）**：

```c
cgl_widget_set_alpha(&panel.base, 160u);   /* 0..255，255 = 不透明（默认） */
```

语义是**组**不透明度：整个控件（自身的 `draw` 加整棵子树）先被隔离渲染，然后作为一个整体混合到背景上。因此"一个面板加它内部两个半透明高亮相互重叠"不会在重叠处被混合两次——这正是它与"把每个图元分别乘以 alpha"的区别。

隔离区域是"本级**可能**落下像素的地方"：存在裁剪约束（默认开启的 `CGL_WF_CLIP`，或活动的变形）时，它是 frame 与裁剪窗口的保守包围盒（紧致）；**清除了 `CGL_WF_CLIP`** 的控件允许画到 frame 之外，此时只能保守地取整个裁剪窗口——结果正确但更贵。若想节省，请保留 `CGL_WF_CLIP`。

| 情形 | 行为 |
|---|---|
| `alpha = CGL_ALPHA_OPAQUE`（默认） | 整段被跳过，代价是一次分支判断（不使用该 API 的界面不付出任何时间成本） |
| `alpha = 0` | 整棵子树不画一个像素，也不触碰暂存区 |
| 画布没有暂存区（`CGL_CFG_ALPHA = 0`） | alpha 被**忽略**（按不透明绘制），并计入 `cgl_widget_alpha_dropped()` |
| 嵌套超过 `CGL_CFG_ALPHA_LEVELS` | 同上：忽略并计数，不崩溃，不破坏暂存区 |

两条警告：

- **它不是继承的。** 在父控件上设置 alpha，再在子控件上设置 alpha，得到的是**两个**相互独立的分组（各自占用一个暂存层），而不是两者相乘。
- **`alpha = 0` 只意味着"不绘制"**，不影响 `CGL_WF_VISIBLE`、命中测试或事件分发：完全透明的控件仍然会被命中。要彻底移出，请使用 `cgl_widget_set_visible(w, false)`。

`cgl_widget_set_alpha()` 只标记 `w->frame` 的损坏。若该控件刻意画到 frame 之外（清除了 `CGL_WF_CLIP` 的覆盖层），它必须在改动 alpha 后自行再标记一次损坏。

### 9.4 损坏（damage）机制

框架只有**一个**全局损坏出口：`cgl_widget_set_damage_sink(fn, user)` 安装它（`cgl_screen_init()` 安装 `cgl_display_damage`）。控件不需要知道自己在屏幕上、在离屏缓冲里，还是根本不存在。

```c
void cgl_widget_invalidate(const cgl_widget_t *w);        /* 上报 w->frame */
void cgl_widget_invalidate_rect(cgl_rect_t r);            /* 上报任意矩形 */
```

**上报的是未经平移的 frame**（控件不知道祖先的 offset）。因此在自定义的 offset 动画中，调用者必须自行标记新旧位置的并集损坏；`cgl_widget_set_offset()` 已经替使用者做了这件事。转场期间导航器每帧把整屏标脏，所以框架自身没有问题。

损坏的累积方式是**矩形并集**，而不是区域列表。`cgl_display_present()` 会把损坏矩形覆盖到的每个完整条带重绘一遍。

### 9.5 三个可观测计数器

与"效果没有出现"这种只能靠肉眼猜测的失败相比，框架把三种"设置未生效"变成了数字：

| 计数器 | 含义 |
|---|---|
| `cgl_widget_alpha_dropped()` | "设置了 alpha 但未能生效"的累计次数（无暂存区 / 嵌套层用尽）。**单位是"每条带 × 每次遍历"**：控件树每条带重绘一次，因此横跨 10 条带的控件一次增加 10 而不是 1。它回答的是"alpha 是否被丢弃"，不是"有多少个控件被丢弃" |
| `cgl_widget_children_dropped()` | `cgl_widget_add_child()` 因父控件子数已达 `CGL_CFG_WIDGET_MAX_CHILDREN` 而被拒绝的次数 |
| `cgl_bar_range_rejected()` / `cgl_arc_range_rejected()` | 因 `vmax <= vmin` 被拒绝的范围设置次数 |
| `cgl_button_clicks()` | 所有按钮累计触发的点击次数（"我的按钮到底有没有响应"变成一个主机测试可以读取的数字） |
| `cgl_gradient_stops_dropped()` | `cgl_gradient_add_stop()` 被拒绝的次数（表满，或位置倒退） |
| `cgl_layout_overflow()` | 布局调用把控件放到给定 box 之外的**条目**数 |
| `cgl_layout_rejected()` | 被整体拒绝的布局**调用**数（退化网格，或条目数多于格子数） |

正常配置下这些计数器都应当是 0。

### 9.6 编写自己的控件

新增一个控件需要满足以下规则：

1. 结构体的**第一个成员必须是** `cgl_widget_t base`。
2. 写一张 `cgl_widget_vt_t` 虚表，使用指定初始化器（`.type = "mywidget", .draw = ..., ...`）。
3. 在 `draw` 中所有坐标都是屏幕坐标，画布会自动裁剪到当前条带；**必须自行填满自己的 frame**，否则会残留上一帧的内容。只绘制"变化的部分"的控件因此没有可供恢复的状态——`cgl_bar` 用轨道色填满整个 frame 正是出于这个原因。
4. 在 `init` 中调用 `cgl_widget_init(&x->base, &vt, "name", frame)`；需要裁剪时加 `x->base.flags |= CGL_WF_CLIP`。
5. 在 setter 中**仅当绘制像素真的会改变时**才调用 `cgl_widget_invalidate(&x->base)`：先比较新旧值，相同则提前返回。配置类 setter（`set_colors`、`set_align` 等）同样要比较：每帧重新应用主题的界面不应每帧重绘。
6. 把控件挂到树上：`cgl_widget_add_child(root, &x->base)`，并检查返回值。可变数量的子控件构建应当关注它，`cgl_widget_children_dropped()` 会统计每一次拒绝。
7. 只在存在连续动画时才实现 `update(w, dt_ms)`。**不要把物理/逻辑放进这里**（那属于页面的 `on_step`）。若某个参数可能被设成不可能的值，应拒绝它**并计数**，使"效果没有出现"成为一个数字而不是猜测。

---

## 10. 内置控件

### 10.1 面板 `cgl_panel`

```c
typedef struct {
    cgl_widget_t base;
    cgl_color_t bg;
    cgl_color_t border;
    uint8_t border_w;
} cgl_panel_t;

void cgl_panel_init(cgl_panel_t *p, const char *name, cgl_rect_t frame,
                    cgl_color_t bg, cgl_color_t border);
void cgl_panel_set_colors(cgl_panel_t *p, cgl_color_t bg, cgl_color_t border);
```

最简的容器：用 `bg` 填满 frame，再按 `border_w` 画边框。当 `bg == border` 时边框自动不绘制。面板是"必须自行填满 frame"这一规则的最直接体现。

### 10.2 文本标签 `cgl_label`

```c
typedef enum { CGL_ALIGN_LEFT = 0, CGL_ALIGN_CENTER = 1, CGL_ALIGN_RIGHT = 2 } cgl_align_t;

typedef struct {
    cgl_widget_t base;
    const cgl_font_t *font;
    cgl_color_t fg, bg;
    uint8_t opaque;
    uint8_t align;
    char text[CGL_CFG_LABEL_MAX_TEXT];
} cgl_label_t;
```

| API | 语义 |
|---|---|
| `cgl_label_init(l, name, frame, font, text, fg, bg, opaque)` | `opaque` 为真时用 `bg` 填充字形单元 |
| `cgl_label_set_text(l, text)` | 替换文本。**仅当内容真的变化时**才重绘 |
| `cgl_label_set_int(l, prefix, value, suffix)` | 替换为"前缀 + 十进制整数 + 后缀"，不需要 `printf` |
| `cgl_label_set_fixed1(l, prefix, value_x10, suffix)` | 替换为"前缀 + 值 + '.' + 一位小数 + 后缀"，`value_x10` 是放大十倍的整数 |
| `cgl_label_set_align(l, align)` | 左/居中/右对齐 |
| `cgl_label_set_colors(l, fg, bg, opaque)` | 改颜色与不透明背景 |

标签持有定长缓冲（`CGL_CFG_LABEL_MAX_TEXT`，含结尾 `\0`），因此框架中任何地方都不需要堆或 `printf`。所有读数——帧率、运行时间、计数器——都通过 `set_int` / `set_fixed1` 写出，这是工程内自制的十进制转换，以避免 libc/printf 的 Flash 开销。文本在 frame 内垂直居中。

### 10.3 进度/电平条 `cgl_bar`

```c
typedef enum { CGL_BAR_HORIZONTAL = 0, CGL_BAR_VERTICAL = 1 } cgl_bar_orient_t;

typedef struct {
    cgl_widget_t base;
    cgl_color_t track, fill, border, seg;
    cgl_anim_t  anim;        /* 绘制值的补间 */
    int32_t value;           /* 逻辑（请求）值，始终落在 [vmin, vmax] 内 */
    int32_t vmin, vmax;
    uint8_t orient, border_w, segments, reverse;
} cgl_bar_t;
```

几何关系：

```
frame            用 track 填满
 +-- inner       frame 内缩 border_w；填充位于此处
 |    +-- fill   fill，沿取向轴生长
 +-- ring        border，最后绘制，因此永不被覆盖
```

`border_w` 同时充当条形的内边距：没有第二个"内缩"参数，因为两者总是会被设成同一个数。

| API | 语义 |
|---|---|
| `cgl_bar_init(b, name, frame, track, fill)` | 0..100 范围，值 0，水平，无边框，无分段。`track` 同时是控件背景 |
| `bool cgl_bar_set_range(b, vmin, vmax)` | 任意 `int32_t` 范围。`vmax <= vmin` 被**拒绝**（返回 false、计入 `cgl_bar_range_rejected()`、保留旧范围）。范围变化总是标记损坏，因为同一个值会落在别处 |
| `cgl_bar_set_value(b, value)` | 立即设置并绘制（运行中的补间被直接吸附到新值），钳位到范围内。仅当绘制像素真的会改变时才重绘 |
| `cgl_bar_set_percent(b, percent)` | 0..100 映射到范围上；在默认 0..100 范围下等价于 `set_value` |
| `bool cgl_bar_animate_to(b, value, dur_ms, ease)` | 用 `b->anim` 在 `dur_ms` 内移动到 `value`。补间从**当前绘制值**出发，因此中途改目标依然平滑。`dur_ms == 0` 退化为 `set_value()` 并返回 false。控件在自己的 `update` 中自行推进，调用者只需保持 `cgl_widget_update_tree()` 被调用 |
| `cgl_bar_set_orient(b, orient)` / `cgl_bar_set_reverse(b, reverse)` | 垂直方向默认自底边向上填充；`reverse` 翻转为右到左 / 上到下。仅在真的改变时重绘 |
| `cgl_bar_set_colors(b, track, fill)` | 替换轨道与填充色 |
| `cgl_bar_set_border(b, color, width)` | 画 `width` 像素的边框环；`width == 0` 取消边框。`width` 会被钳位以在环的两侧之间至少留一条像素，因此薄于 3 像素的条形没有边框 |
| `cgl_bar_set_segments(b, segments, color)` | 把条形分成 `segments` 等份，在它们之间画 `segments - 1` 条分隔线。分隔线横跨**整个**内部矩形，覆盖填充与轨道，因此画面读作"N 个等份，其中前 k 个已填充"（电池/信号强度外观）。把**轨道色**作为分隔色则切换成另一种读法："填充被切成方块" |
| `cgl_bar_get_value` / `_get_shown_value` / `_get_percent` / `_is_animating` | 逻辑值 / 当前绘制值（仅补间中不同）/ 0..100 / 是否有补间在运行 |

两个关于"值 → 像素"映射的实现事实：

- 它使用移位/减法长除法，而不是 `(off << 8) / span`：后者在范围宽于 2²³ 时溢出，而 `int64` 在本项目中不可用。完整的 `int32_t` 定义域都被覆盖，包括 `vmax - vmin` 无法用 `int32_t` 表示的情形。
- 小数**四舍五入**（9 次迭代，而非 8 次），因此 5 像素条形的一半是 3 像素而不是 2 像素。这一点在 300 像素长的条形上看不出来，在短条形上十分明显。

### 10.4 径向工具箱 `cgl_arc`

该模块提供三样共享"圆上一点"的东西：覆盖率渐变、渐细抗锯齿刃形（指针）、着色径向表面（表盘/凹槽），以及圆环仪表控件。它依赖 `cgl_canvas` / `cgl_math` / `cgl_widget` / `cgl_anim`，不分配任何内存：所有表都由调用者提供，静态或栈上。每个部分都是输入的纯函数，帧与帧之间不保存任何状态。

**覆盖率**

```c
#define CGL_ARC_COV_N 128
uint16_t cgl_arc_cov_q6(int32_t d_q6);
```

`d_q6` 是像素在形状内部的**有符号距离**（Q6 像素；内部为正，外部为负，0 恰在边界上），返回 Q8 覆盖率（0..256）。它由一个 128 项的 Flash 表经一像素盒式滤波得到，与框架自身抗锯齿笔画使用的是**同一条**渐变。

**渐细刃形与指针**

```c
typedef struct {
    int32_t bx_q6, by_q6;   /* 基端（轴心侧） */
    int32_t ax_q6, ay_q6;   /* 轴线，基端 -> 针尖 */
    int32_t ux_q16, uy_q16; /* 轴线方向单位向量，Q16 */
    int32_t len_q6;         /* 沿轴线的长度，Q6 */
    int32_t wb_q6, wt_q6;   /* 基端/针尖半宽，Q6 */
    int32_t dw_q12;         /* (wt - wb) / 长度，Q12 */
} cgl_arc_stroke_t;

bool cgl_arc_stroke_setup(cgl_arc_stroke_t *g, int32_t bx_q6, int32_t by_q6,
                          int32_t tx_q6, int32_t ty_q6, int16_t w_base, int16_t w_tip);
void cgl_arc_stroke_draw(cgl_canvas_t *c, const cgl_arc_stroke_t *g, cgl_color_t col,
                         uint16_t alpha_q8, int16_t ox, int16_t oy);
void cgl_arc_needle(cgl_canvas_t *c, int16_t cx, int16_t cy, cgl_angle_t a,
                    int16_t r_base, int16_t r_tip, int16_t w_base, int16_t w_tip,
                    cgl_color_t col, cgl_color_t shadow_col, uint16_t shadow_alpha,
                    int16_t shadow_off, cgl_point_t *tip);
cgl_rect_t cgl_arc_needle_damage(cgl_rect_t dmg, int16_t cx, int16_t cy, cgl_angle_t a,
                                 int16_t r_base, int16_t r_tip, int16_t half_w,
                                 int16_t shadow_off);
```

- `cgl_arc_stroke_setup()` 由两个端点（Q6）与两个**全宽**（整像素）算出归一化轴线与渐细率。长度为零的刃形（基端等于针尖）返回 `false`，此时 `g` 未被改动，调用者不得用它绘制。
- `cgl_arc_stroke_draw()` 把渐细四边形按 `(ox, oy)` 平移后光栅化，并按 `alpha_q8` 混合；平移使调用者可以先铺一层投影而不必重建几何。它在逐像素层面由两个点积求半宽，**不做任何戳记**，因此没有接缝。其行走范围被钳位到 `cgl_canvas_src_window()`——这不是优化，而是让刃形可负担的前提（控件每条带绘制一次，走满包围盒等于一张图付 43 次）。
- `cgl_arc_needle()` 画一根完整的指针：先投影后墨色。`r_base` 是刃形向**中心之后**回伸的距离（被轴心遮住），`r_tip` 是伸出距离；宽度均为全宽。投影是**混合**，不是第二只深色指针；`shadow_alpha == 0` 时不画投影。`tip` 是可选输出：针尖的整像素坐标，供损坏模型使用。
- `cgl_arc_needle_damage()` 返回"某形状的指针覆盖的包围盒"与传入 `dmg` 的并集，包含针尖与尾端、笔的半宽、抗锯齿渐变与投影偏移。**忘记把 `shadow_off` 计入**会在指针移走后留下两像素的投影残影——这正是表盘"无残影"测试要捕捉的缺陷。

**不透明度包装函数**

```c
void cgl_arc_draw_arc(c, cx, cy, radius, thickness, start, sweep, color, alpha_q8);
void cgl_arc_draw_ring(c, cx, cy, radius, thickness, color, alpha_q8);
void cgl_arc_draw_circle(c, cx, cy, radius, color, alpha_q8);
void cgl_arc_draw_disc(c, cx, cy, radius, color, alpha_q8);
void cgl_arc_draw_line(c, x0, y0, x1, y1, thickness, color, alpha_q8);
```

它们在一次调用外围设置并恢复墨色不透明度（alpha 是画布的**状态**，不保存恢复会让后面所有元素都变淡）。`alpha_q8` 取 0（不可见）..256（`CGL_CANVAS_INK_OPAQUE`，完全不透明），超过 256 被钳位，等于 256 时走零成本路径。边缘在任何 alpha 下都保持抗锯齿，因为缩放的是覆盖率而不是几何：`cgl_arc_draw_ring(..., 128)` 是同一个圆环的一半不透明度，而不是更细的圆环。

两点注意：

- 这些函数**都不绘制背景**。在已有内容之上以 40% 画一个圆环正是其用途；在"空"之上画则会得到 40% 的墨色叠在条带当时的残留内容上。
- `cgl_arc_draw_disc()` **刻意不是** `cgl_canvas_disc()`：后者是块图元，整行填充、没有覆盖率渐变，因此完全无法半透明；可半透明的圆盘是圆弧图元半径为零的退化情形。`cgl_arc_draw_line()` 在 `thickness <= 1` 时进入普通 Bresenham 路径（字节写入），因此**不是**半透明的。

**着色径向表面**

```c
typedef enum { CGL_ARC_FACE = 0, CGL_ARC_RING = 1 } cgl_arc_surface_kind_t;
#define CGL_ARC_FACE_LUT_N 256
#define CGL_ARC_RING_LUT_N 33
```

`cgl_arc_surface_t` 描述"每像素一个颜色，来自一张表"。`FACE` 是圆盘（自一侧受光的径向渐变，叠加逐像素放射纹与高光），`RING` 是圆环截面（自上而下由暗到亮的半正弦，外加倾斜壁）。主要字段：`kind`、`cx`/`cy`（**图元坐标**）、`r_in`/`r_out`、`c_hi`/`c_mid`/`c_lo`、`knee_q8`（FACE 渐变翻转处）、`tex`/`tex_amp`/`tex_density`（拉丝纹）、`ray_amp`/`ray_min`（受光射线）、`spec`/`light_dx`/`light_dy`/`light_r`/`light_alpha`（高光）、`tilt_dark`/`tilt_light`/`tilt`（倾斜壁）、`lut`/`lut_n`。

| API | 语义 |
|---|---|
| `cgl_arc_surface_default_face(s)` / `_default_ring(s)` | 填入参考表盘/凹槽的参数（半径留给调用者设置，`lut` 置 `NULL`） |
| `uint16_t cgl_arc_surface_lut_entries(const cgl_arc_surface_t *s)` | 该表面的表项数：`lut_n` 非零时取它，否则取该类型的默认值 |
| `void cgl_arc_surface_bake(const cgl_arc_surface_t *s, uint16_t *lut, uint16_t n)` | 烘焙 `n` 项到 `lut`。**不在 `s` 中存任何东西**，由调用者赋值 `s.lut = table; s.lut_n = n;`，把"是 Flash 还是 RAM、谁来释放"的归属问题留在调用者手里。表项按其代表的**真实**半径求色（`sqrt(i/(n-1))`），即每个**表项**一次平方根，而不是每像素 |
| `cgl_color_t cgl_arc_surface_color(const cgl_arc_surface_t *s, int16_t dx, int16_t dy)` | 相对中心偏移处的表面颜色：渐变、纹理、放射纹与高光的总和。**纯函数**，不读写状态，可在任何绘制之前调用（因此可作测试基准） |
| `void cgl_arc_surface_paint(cgl_canvas_t *c, const cgl_arc_surface_t *s)` | 把表面画进当前条带（表面 ∩ 裁剪窗口 ∩ 条带）。逐行跨度由一次 `isqrt` 得到，内部像素不透明写入。**有 warp 时不支持**：此时画成平面圆盘（FACE）或平面圆环（RING），用表面的边缘色——看不出来的渐变不值得付出帧率 |

表按 `r²` 而不是按 `r` 索引，因为内层循环只知道 `dx*dx + dy*dy`；表项建立在它真正代表的半径上，因此画出来的曲线就是设计的那条曲线。`lut == NULL` 合法：改用逐像素程序化着色，约三倍于查表路径的开销，但 Flash 占用为零。

**圆环仪表 `cgl_arc_gauge`**

仪表是 `cgl_bar` 的径向孪生：把一个值按区间画成一段扫掠。它**不绘制自己的背景**（会画空轨道，但不填 frame），设计上应坐在表盘、卡片或面板之上。

| API | 语义 |
|---|---|
| `cgl_arc_gauge_init(g, name, frame, radius, thickness)` | 以 frame 为中心，覆盖整圈（`start = CGL_ANGLE_UP`，`span = CGL_ANGLE_TURN`，顺时针），范围 0..100，值 0，无引导点、无闪光 |
| `bool cgl_arc_gauge_set_range(g, vmin, vmax)` | 同 `cgl_bar_set_range()`：`vmax <= vmin` 被拒绝并计入 `cgl_arc_range_rejected()` |
| `cgl_arc_gauge_set_value(g, value)` | 立即设置并绘制，钳位到范围 |
| `bool cgl_arc_gauge_animate_to(g, value, dur_ms, ease)` | 与条形同名函数同语义，从当前绘制值出发，`dur_ms == 0` 退化为立即设置 |
| `cgl_arc_gauge_set_span(g, start, span, dir)` | 扫掠的起点、整量程覆盖的角度、方向（`CGL_ARC_CW` / `CGL_ARC_CCW`）。例如"225 度开口、315 度闭合"的速度表：`start = CGL_ANGLE_DEG(135)`，`span = CGL_ANGLE_DEG(270)`，`CGL_ARC_CW` |
| `cgl_arc_gauge_set_colors(g, track, ink)` | 未填充弧与已完成弧的颜色 |
| `cgl_arc_gauge_set_pulse_color(g, color)` | 闪光期间轨道混合趋向的颜色 |
| `cgl_arc_gauge_set_dot(g, r, grow, color)` | 在前端画半径 `r` 的引导点，一次完整闪光内长大 `grow` 像素；`r == 0`（默认）取消 |
| `cgl_arc_gauge_set_sweep(g, sweep)` | **直接**设置扫掠长度（角度单位），绕过"值 → 比例"映射，直到下一次 `set_value()`。**不标记损坏** |
| `uint32_t cgl_arc_gauge_sweep(const cgl_arc_gauge_t *g)` | 当前绘制扫掠长度（0..span） |
| `cgl_arc_gauge_set_scale(g, q8)` | 只绘制当前扫掠的 `q8/256`。256 是全部；0 只画轨道（引导点被抑制）。**不标记损坏** |
| `cgl_arc_gauge_pulse(g, dur_ms, ease)` | 启动闪光：轨道向 `pulse_to` 混合、引导点长大，二者在 `dur_ms` 内从 256 衰减到 0。补间从控件的 `update` 运行，并在运行期间标记损坏 |
| `cgl_arc_gauge_set_pulse(g, q8)` | 直接设置环境闪光强度 Q8；停止运行中的闪光补间。**不标记损坏**（由所有者驱动、由所有者标记） |
| `cgl_arc_gauge_set_center(g, cx_off, cy_off)` | 把仪表中心移到相对 frame 原点的偏移处 |
| `cgl_point_t cgl_arc_gauge_tip(const cgl_arc_gauge_t *g)` | 当前扫掠终点（屏幕坐标）：引导点所在处，也是弧"发生变化"的唯一位置。**这正是损坏模型需要的** |
| `cgl_arc_gauge_get_value` / `_get_shown_value` / `_is_animating` | 逻辑值 / 绘制值 / 是否有补间在运行 |

分组约定：**值类 setter**（`set_value`、`animate_to`、`set_range`、`set_span`、`set_colors`、`set_pulse_color`、`set_dot`、`set_center`）按 `cgl_bar` 的方式标记损坏；**所有者门**（`set_sweep`、`set_scale`、`set_pulse`）**不**标记损坏。"扫掠由时钟推导、且损坏模型已知圆环前端落在哪些条带"的调用者，不应让控件把 64×64 的方框并入每帧损坏——那是每帧推 22 条带与 39 条带的差别。

闪光的补间方向是 **256 → 0**，而不是 0 → 256，方向本身就是要点：脉冲的静止值必须是"什么都没发生"的值，否则第一次闪光之后所有乘以它的绘制都会永久带上色调。

实现提示（可视为约束）：`set_sweep()` 是设置直接扫掠的唯一入口；不要手工写 `cgl_arc_gauge_t` 的 `direct` / `direct_sweep` 字段，实现侧把该状态放在按仪表地址索引的小表里，手工置位不会生效。

### 10.5 表盘 `cgl_watch`

`cgl_watch` 是一个完整的模拟表盘控件：着色圆盘表盘、嵌入式凹槽、60 格分度环、秒指示环、三根渐细指针、轴心，可选的秒针彗尾与玻璃罩。它**建立在 `cgl_arc` 之上**（表盘与凹槽是两个 `cgl_arc_surface_t`，三根指针是 `cgl_arc_stroke_t`，秒环是半径为 0、厚度为环宽的圆弧，指针损坏框来自 `cgl_arc_needle_damage()`）。

**时间与日历类型**

```c
typedef struct {
    uint8_t h, m, s;
    uint16_t ms;    /* 当前秒内的毫秒，0..999 */
    uint16_t year;
    uint8_t month;  /* 1..12 */
    uint8_t day;    /* 1..31 */
    uint8_t wday;   /* 0 = 周日 */
} cgl_watch_time_t;
```

辅助函数（均为纯函数）：

| API | 语义 |
|---|---|
| `bool cgl_watch_is_leap(uint16_t year)` | 闰年判定（含 100 与 400 年规则） |
| `uint8_t cgl_watch_days_in_month(uint16_t year, uint8_t month)` | 某月天数；越界月份按 12 取模，因此结果总是一个真实月份的长度 |
| `void cgl_watch_next_day(cgl_watch_time_t *t)` | 日期加一天，含月与年进位 |
| `uint32_t cgl_watch_seconds_of_day(const cgl_watch_time_t *t)` | 自午夜起的秒数 |
| `cgl_angle_t cgl_watch_fraction_angle(num, den)` | `num/den` 圈对应的角度（要求 `num <= 65535`） |
| `cgl_angle_t cgl_watch_face_angle(num, den)` | 表盘读数角度：`CGL_ANGLE_UP` 加上顺时针部分。"时钟约定"就这一行 |
| `uint32_t cgl_watch_second_yank_ms(ms, tick_ms, tick_ease)` | 跳动走法中秒针越过上一秒刻度的毫秒数 |
| `cgl_angle_t cgl_watch_second_angle(const cgl_watch_time_t *t, uint8_t mode, uint16_t tick_ms, uint8_t tick_ease)` | 秒针角度。两种走法都是时间的纯函数，且在每一个整秒处一致 |
| `cgl_angle_t cgl_watch_hour_angle(const cgl_watch_time_t *t)` | 时针角度，**连续的**（像真实时针一样每秒爬过一点点） |
| `cgl_angle_t cgl_watch_minute_angle(const cgl_watch_time_t *t)` | 分针角度，同样连续 |
| `uint32_t cgl_watch_minute_sweep(const cgl_watch_time_t *t)` | 分钟已走过的角度，供秒指示环使用 |

秒针走法由 `cgl_watch_second_mode_t` 选择：

| 取值 | 含义 |
|---|---|
| `CGL_WATCH_SECOND_SWEEP` | 经典石英扫秒：`(s*1000 + ms) / 60 s` 圈 |
| `CGL_WATCH_SECOND_TICK` | 机械跳动：停在本秒刻度上，在最后 `tick_ms` 内被"抽"到下一格，中途略微过冲再回落。该运动是**时间与走法的函数**，不是补间，因此掉帧、被覆盖、任意帧率都不会让它失步 |

**配置**：`cgl_watch_config_t` 由四部分组成。

```c
typedef struct { int16_t r_base, r_tip; uint8_t w_base, w_tip; cgl_color_t color; } cgl_watch_hand_t;
```

- `cgl_watch_geom_t`：`cx`/`cy`（**屏幕坐标**的盘心）、`r_face`、`r_ring`、`ring_w`、`r_well_in`/`r_well_out`、`r_tick_out`、`r_tick_major_in`、`r_tick_minor_in`、`r_hub`、`r_tail`。
- `cgl_watch_anim_t`：`tick_count`（刻度数，60）、`tick_major`（每 n 格一个主刻度，5）、`tick_w_minor`/`tick_w_major`、`second_mode`、`tick_ms`、`tick_ease`、`reveal_ms`/`reveal_ease`（入场扫描）、`pulse_ms`/`pulse_ease`（分钟跳变闪光）、`trail_ms`（彗尾余辉）、`shadow_off`/`shadow_alpha`（指针投影）。
- `cgl_watch_style_t`：`bg`、`bezel`/`bezel_hi`/`bezel_w`/`bezel_lit_start`/`bezel_lit_sweep`（表壳唇边及其受光半圈）、`tick`/`tick_major`/`trail`/`hand`/`hub`/`accent`/`accent_hi`（刻度、指针、轴心、强调色）、`face`/`well`（两个 `cgl_arc_surface_t`）、`glass`（`cgl_watch_glass_t`）。
- 指针：`hour`、`minute`、`second`；锚点 `start`（起始读数与日期）；`flags`（`CGL_WATCH_F_*`）；可选的 `brand`/`brand_font`/`brand_dx`/`brand_dy`/`brand_color`。

**运行时标志**（`cgl_watch_config_t::flags`）：

```c
#define CGL_WATCH_F_BEZEL  0x0001u   /* 表壳唇边 */
#define CGL_WATCH_F_TICKS  0x0002u   /* 分度环 */
#define CGL_WATCH_F_RING   0x0004u   /* 秒指示环与引导点 */
#define CGL_WATCH_F_TRAIL  0x0008u   /* 秒针后的彗尾 */
#define CGL_WATCH_F_HUB    0x0010u   /* 轴心盖 */
#define CGL_WATCH_F_GLASS  0x0020u   /* 玻璃罩 */
#define CGL_WATCH_F_BRAND  0x0040u   /* 品牌文字 */
#define CGL_WATCH_F_HOUR   0x0080u
#define CGL_WATCH_F_MINUTE 0x0100u
#define CGL_WATCH_F_SECOND 0x0200u
#define CGL_WATCH_F_PULSE  0x0400u   /* 分钟跳变闪光 */
#define CGL_WATCH_F_REVEAL 0x0800u   /* 入场扫描 */
#define CGL_WATCH_F_DEFAULT  /* 上述全部，但不含 TRAIL 与 BRAND */
```

`CGL_WATCH_F_DEFAULT` 是一个"普通可用表盘"：不含品牌文字（需要字符串）与彗尾（需要 RAM）。编译期开关与运行时标志是两件不同的事：`CGL_CFG_WATCH_GLASS = 0` 的构建里根本没有玻璃罩代码，此时 `CGL_WATCH_F_GLASS` 被接受并忽略（配置结构因而可在不同构建间移植）。彗尾的**运行时**生效要求 `CGL_WATCH_F_TRAIL` 与 `CGL_WATCH_F_TICKS` **同时**置位：辉光由分度刻度承载，只置 TRAIL 而不置 TICKS 等于什么都没有。

**API**

| API | 语义 |
|---|---|
| `void cgl_watch_config_default(cgl_watch_config_t *cfg)` | 填入完整可用的参考表盘（演示页的盘面：几何、配色、表面、指针、刻度，起始读数 10:09:00，2026-01-14 星期三）。`CGL_CFG_WATCH_DIAL_LUT = 1` 时把 `style.face.lut` / `well.lut` 指向模块自带的 **Flash** 表；为 0 时留 `NULL`（程序化着色，不占 Flash） |
| `void cgl_watch_config_set_start(cfg, h, m, s)` | 设置起始读数（锚点）。越界值按上一级单位取模 |
| `void cgl_watch_config_set_start_date(cfg, year, month, day, wday)` | 设置锚点日期；月份与日期被**钳位**（不是取模），因为"13 月"或"0 日"是调用者缺陷，静默渲染"0 FEB"只会掩盖它 |
| `void cgl_watch_init(w, name, frame, const cgl_watch_config_t *cfg)` | 创建控件。`cfg` 为 `NULL` 时使用默认配置。它**复制**配置（`w->cfg = *cfg`），不保存指针。控件**不绘制背景**，其 frame 应被裁剪（`cgl_widget_init()` 默认设置 `CGL_WF_CLIP`） |
| `void cgl_watch_frame(cgl_watch_t *w, const cgl_clock_t *clk)` | **每帧一次**：保持时间、运行入场与闪光、老化彗尾，并只标记表盘真正改变了的损坏。`clk == NULL` 是安全的空操作 |
| `void cgl_watch_set_time(w, h, m, s)` | 重新锚定到某个墙钟时间（RTC 挂钩）。请求被暂存，在下一次 `cgl_watch_frame()` 开头生效，因此在首帧之前调用也合法且精确。日期不受影响 |
| `void cgl_watch_set_date(w, year, month, day, wday)` | 重新锚定日历日期，`wday` 由调用者给出（0 = 周日）。越界值被钳位 |
| `const cgl_watch_time_t *cgl_watch_now(const cgl_watch_t *w)` | 当前显示的时间（首帧之后有效；之前是配置的起始读数） |
| `uint32_t cgl_watch_seconds_of_day_now(const cgl_watch_t *w)` | 当前显示读数的当日秒数 |
| `void cgl_watch_reveal(cgl_watch_t *w)` | 播放入场：指针从 12:00 扫到当前时刻，分度环逐格组装。`CGL_WATCH_F_REVEAL` 置位时由 `cgl_watch_init()` 自动播放**一次**；希望每次进入页面都重播的页面在自己的 `on_enter` 中调用它。**设置时间不会重播它** |
| `uint16_t cgl_watch_reveal_value(const cgl_watch_t *w)` / `cgl_watch_pulse_value(...)` | 入场进度 Q8（256 = 完全就位）/ 分钟闪光当前强度 Q8（256 = 峰值，0 = 静止） |
| `void cgl_watch_set_second_mode(w, mode)` / `cgl_watch_set_tick(w, tick_ms, ease)` | 切换扫秒/跳动，以及跳动的抽击时长与曲线 |
| `void cgl_watch_set_flags(w, flags)` / `cgl_watch_set_feature(w, flag, on)` / `bool cgl_watch_has_flags(w, flags)` | 整组/单个元素开关，以及查询 |
| `void cgl_watch_set_center(w, cx, cy)` | 移动表盘：几何、两个表面的中心与控件 frame 按同一增量移动 |
| `void cgl_watch_set_config(w, cfg)` / `const cgl_watch_config_t *cgl_watch_get_config(const cgl_watch_t *w)` | 整体替换配置（设置界面的"应用"）/ 读取当前配置。替换时分针与秒针的两个补间**刻意不同步重置**，否则改配色会让表盘先闪回 12:00 |
| `cgl_color_t cgl_watch_face_color(w, dx, dy)` / `cgl_watch_ring_color(w, dx, dy)` | 表盘/凹槽表面在偏移处的颜色，纯函数，可在首次绘制之前调用 |
| `cgl_color_t cgl_watch_glass_over(w, under, dx, dy)` / `cgl_watch_glass_shade(const cgl_watch_glass_t *gl, under, dx, dy)` | 玻璃罩对某个颜色的作用（把它反射的光合成到 `under` 之上，`under` 可以是表盘、凹槽、刻度、指针）。后者只看参数，因此两者不可能给出不同答案。`CGL_CFG_WATCH_GLASS = 0` 时返回 `under` 本身（参数仍然接受，配置结构保持可移植） |
| `uint32_t cgl_watch_frames(const cgl_watch_t *w)` | 该控件收到的 `cgl_watch_frame()` 调用次数 |

**必须知道的三条契约**

1. **表盘不自驱动。** `cgl_watch_t` 的虚表 `update` 为 `NULL`，因此 `cgl_widget_update_tree()` / `cgl_screen_frame()` **不会**推进它。页面必须在自己的 `on_frame` 中调用 `cgl_watch_frame(&face, clk)`。时间取自框架的帧时钟而不是 `dt`：锚点必须是某个 `clk->now_ms`，这也是"表盘在被覆盖、不被绘制时仍然走时"的原因。相比之下，`cgl_arc_gauge_t` 的虚表带 `update`，其补间由控件树更新推进。
2. **时间是锚点加累计，日期是状态。** 表盘内部保存 `t0`（锚点时刻的墙钟）与 `t0_ms`（锚点时刻的 `clk->now_ms`），每帧推导 `now = t0 + (now_ms - t0_ms)`；该减法是无符号的，因此 32 位毫秒计数回绕是安全的。日期**不能**每帧从锚点重算（否则每天只有一帧显示正确日期），它是逐日累计出来的——这也是没有 RTC 也能显示日期的原因。
3. **损坏纪律。** 增量路径只标记真正变化的区域：秒针（含配重尾）在旧角度与新角度各一次；分针与时针仅在整数针尖端点真的改变时标记；秒环前端在旧读数与新读数各一次；仍带彗尾辉光的刻度。入场或闪光运行期间、以及首帧之前，才整控件标脏。损坏**刻意不**受 `CGL_WATCH_F_*` 开关约束：刚把秒针关掉的表盘仍须擦掉上一帧留下的墨色，多推一条带只是一次重绘，而少推一条就是残影。

### 10.6 其它控件模块

`cgl_panel`、`cgl_label`、`cgl_bar`、`cgl_button`、`cgl_slider`、`cgl_toggle`、`cgl_icon`、`cgl_list`（第 27 章）、`cgl_shadow`（第 23.4 节）、`cgl_arc`、`cgl_watch` 都遵循同一条模式：以 `cgl_widget_t` 为首成员的结构体 + 一张用指定初始化器写的虚表 + 只在像素真的变化时才标记损坏的 setter。新增控件时以 `cgl_panel.c`（最简）与 `cgl_bar.c`（带补间、可配置几何、自带失败计数器）为参考；当控件需要接收输入时再看 `cgl_button.c`（第 21.3 节），两扇输入门和"只消费自己真的处理了的事件"这条规则写在那里。

---

## 11. 显示设备与带呈现流水线

### 11.1 显示实例

```c
typedef struct
{
    const cgl_display_drv_t *drv;
    void *ctx;

    cgl_rect_t damage;                     /* 待重绘区域，屏幕坐标 */

    cgl_color_t band[2][CGL_CFG_SCREEN_W * CGL_CFG_BAND_H];   /* 双缓冲条带 */

#if CGL_CFG_ALPHA
    cgl_color_t alpha[CGL_CFG_ALPHA_LEVELS * CGL_CFG_ALPHA_LEVEL_STRIDE];  /* 组不透明度暂存 */
#endif

    uint32_t frame_id;   /* 已推送到面板的帧数（**不是**帧率） */
    uint32_t bands;      /* 累计推送的条带数（供观测）        */
} cgl_display_t;
```

### 11.2 API

| API | 语义 |
|---|---|
| `int cgl_display_init(d, drv, ctx)` | 绑定驱动；`init` 失败时返回非零。同时把整屏标记为损坏 |
| `cgl_display_damage(d, r)` / `damage_all(d)` / `has_damage(d)` | 损坏累积（矩形并集，**不是**区域列表） |
| `uint16_t cgl_display_present(d, render, user)` | 只处理与屏幕相交的损坏；每条带调用一次 `render`（整条带重绘）；返回推送的条带数 |
| `cgl_display_set_backlight(d, percent)` | 驱动未实现背光时的安全空操作 |

渲染回调：

```c
typedef void (*cgl_render_fn)(cgl_canvas_t *canvas, void *user);
```

### 11.3 呈现流程

`present()` 的流水线：渲染 `band[cur]` → `set_window` → 异步 `write_pixels` → 渲染 `band[!cur]` → 等待上一条带结束……最后一条带以 `wait_idle` 收尾。条带的起始行对齐到 `CGL_CFG_BAND_H` 的整数倍，末尾允许是较矮的残余条带。

`frame_id` 是"已推送的帧数"，`bands` 是累计条带数；两者都不是帧率——帧率在 `cgl_clock` 中。

### 11.4 两条必须维持的约束

1. **整条带必须从控件树根重绘。** `present()` 从不"只重绘损坏部分"：面板没有帧缓冲，推上去的条带必须是完整的。save-under 合成器同样依赖这一点，它的"背景副本"就是本条带已经绘制好的内容。
2. **`d->alpha[]` 只由 CPU 写入，永不进入 DMA。** 它与 `band[]` 不同：当第 N 条带在渲染时，`band[!cur]` 正被 DMA 读取，因此那一块不能用作暂存区。这也是暂存区必须是独立内存（而不是复用另一条带缓冲）的原因。

### 11.5 在 PC 上做逐像素回归

把驱动换成写入内存数组的模拟实现，框架代码本身一行不改，即可在主机上逐像素断言。测试工程正是这样做的：模拟驱动把每个条带按 `set_window` 给出的窗口拷进行缓冲，断言直接读该缓冲。这是验证自绘控件像素级正确性的首选方式。

---

## 12. 时钟与补间

### 12.1 时钟

```c
typedef struct
{
    uint32_t now_ms;      /* 自 cgl_clock_init 起的毫秒数 */
    uint32_t frame;       /* 已开始的帧数（首帧为 1）      */
    uint32_t dt_ms;       /* 本帧 dt，已被 max_dt_ms 钳位  */

    uint32_t step_ms;     /* 每个逻辑步长的毫秒数；0 = 不跑逻辑步 */
    uint32_t accum_ms;    /* 定步累加器（子步余数留在这里）       */
    uint32_t max_dt_ms;   /* 单帧 dt 上限                        */
    uint32_t step_total;  /* 逻辑步总数，**不因 reset 清零**（供观测） */
    uint8_t  max_steps;   /* 单帧步数上限                        */
    uint8_t  steps;       /* 本帧计划执行的步数                  */
    uint8_t  step_index;  /* cgl_clock_next_step() 的迭代游标    */

    uint32_t fps;         /* 最近一个统计窗口的帧率 */
    /* _fps_ms / _fps_frames 为内部字段 */
} cgl_clock_t;

#define CGL_CLOCK_MS_PER_S 1000u
#define CGL_CLOCK_DEFAULT_MAX_DT_MS 100u
```

| API | 语义 |
|---|---|
| `cgl_clock_init(c, step_ms, max_dt_ms)` | `step_ms = 0` 表示只跑帧时间、不跑逻辑步（纯界面场景）。必须在第一次 `cgl_clock_begin()` 之前调用 |
| `cgl_clock_reset(c)` | 清除计数，保留 `step_ms` / `max_dt_ms` 配置。用于重启场景 |
| `cgl_clock_begin(c, dt_ms)` | 开始一帧。**这是整个框架中唯一累积时间的地方。** 超过 `max_dt_ms` 的部分被截断，且之后不会追补 |
| `bool cgl_clock_next_step(c)` | 迭代本帧的定步：返回 `true` 表示还有一步可跑，每次调用消耗一步。步数由 `begin()` 从累加器算出，因此循环体恰好执行应执行的次数，调用者既不能多跑也不能少跑 |
| `uint8_t cgl_clock_steps_left(c)` | 本帧还剩几步（供"仅在最后一步做收尾"的写法） |
| `uint32_t cgl_clock_step_ms(c)` | 一个逻辑步长的毫秒数（即 `on_step` 收到的值） |
| `uint16_t cgl_clock_alpha_q8(c)` | 帧间插值因子 Q8（0..255）：累加器在当前步内推进了多少。本项目不使用（RAM 容不下第二份位置数组），但接口保留，因为这是唯一能取得该比例的地方 |
| `uint32_t cgl_clock_fps(c)` | 最近一个统计窗口的帧率；窗口结束才更新，因此前 500 ms 返回 0 |

设计要点：

- `step_ms` 域（逻辑）固定步长、可重放、与帧率无关，交给 `on_step`；`dt_ms` 域（视觉）跟随帧率、允许丢帧，交给 `on_frame` 与控件 `update`。分辨率不同是刻意的：仿真速度不能取决于 SPI 带宽，而淡入淡出跟随帧率最好看。
- "世界被推进了两次"在结构上不可能：控件根本无步可推，唯一的推进点是页面的 `on_step`。
- 卡顿不会被追补：整步欠账超过上限时一次性丢弃，只保留子步余数。宁可让仿真略微走慢，也不做"卡顿后快进"。

### 12.2 补间

一个 `cgl_anim_t` 就是一条时间线（`from -> to`、时长、缓动、可选延迟）。纯整数 Q8，无浮点、无 libm。

```c
typedef enum
{
    CGL_EASE_LINEAR = 0,  /* 匀速：机械，但最不容易出错 */
    CGL_EASE_IN_QUAD,     /* 慢启动（加速）             */
    CGL_EASE_OUT_QUAD,    /* 快启动后减速；最常用的"自然"曲线 */
    CGL_EASE_IN_OUT_QUAD, /* 两端慢、中间快             */
    CGL_EASE_OUT_CUBIC,   /* 比 OUT_QUAD 更"软"的收尾；页面默认 */
    CGL_EASE_OUT_BACK,    /* 过冲再弹回（Q8 值会超过 256），用于强调 */
    CGL_EASE_COUNT
} cgl_ease_t;

#define CGL_ANIM_ONE_Q8 256
#define CGL_ANIM_F_RUNNING 0x01u   /* 仍在运行（含延迟阶段） */
#define CGL_ANIM_F_DONE    0x02u   /* 已到达 to；值不再变化  */

typedef struct
{
    int32_t  from, to, value;   /* 起点 / 终点 / 当前值 */
    uint32_t dur_ms;            /* 时长；0 表示下一帧直接到 to */
    uint32_t elapsed_ms;        /* 已过时长（不含延迟） */
    uint32_t delay_ms;          /* 剩余延迟；>0 期间值停在 from */
    uint8_t  ease;              /* cgl_ease_t */
    uint8_t  flags;             /* CGL_ANIM_F_* */
} cgl_anim_t;
```

| API | 语义 |
|---|---|
| `cgl_anim_init(a)` | 清为"从未启动"的补间（`value = 0`） |
| `cgl_anim_start(a, from, to, dur_ms, ease)` | 启动；清除延迟与完成标志 |
| `cgl_anim_set_delay(a, ms)` | 延迟启动。必须在 `start()` **之后**调用（`start` 会清除延迟） |
| `bool cgl_anim_tick(a, dt_ms)` | 推进一帧；返回"本帧值是否改变"，调用者据此决定是否重绘。延迟期间与完成之后都返回 `false` |
| `cgl_anim_finish(a)` / `cgl_anim_stop(a)` | 立即跳到终值并置 DONE / 原地停止并清除 RUNNING（不跳到终值） |
| `cgl_anim_value(a)` / `cgl_anim_running(a)` / `cgl_anim_done(a)` | 内联读取当前值 / 是否运行中 / 是否完成 |
| `uint16_t cgl_anim_progress_q8(a)` | 线性进度 Q8（0..256），不含缓动与延迟 |
| `uint16_t cgl_anim_ease(ease, p_q8)` | 缓动函数本身：线性进度 → 缓动后进度。除 `OUT_BACK` 外输出都在 0..256 内，端点精确命中 0 与 256 |
| `int32_t cgl_anim_lerp(a, b, t_q8)` | Q8 线性插值：`t = 0` 返回 `a`，`t = 256` 返回 `b` |

补间也常被当作定时器使用：`cgl_anim_start(&t, 0, 1, delay_ms, CGL_EASE_LINEAR)`，时间到时 `cgl_anim_done(&t)` 为真。

**不要给 Genie / S 形吸入配 `CGL_EASE_OUT_BACK`。** 滑动/覆盖类型正是靠它的过冲（进度短暂超过 256）实现"过冲再弹回"，而 Genie 走的是几何变形路径；当 `p > 256` 时收窄系数大于 256，通道宽度因子变为**负数**，画面会水平镜像并越过吸入口。`cgl_page_nav_set_ease()` 是"全改"，会波及这两种类型；若想"滑动带弹跳、吸入不变"，请用 `cgl_page_nav_set_transition_ease()` 按类型分别配置。

---

## 13. 页面与导航

### 13.1 页面对象与虚表

页面是一个**对象**（而不是数字标识），携带一张虚表；导航器是一个定长栈（`CGL_CFG_PAGE_STACK_MAX`，默认 4，无堆）。

```c
typedef struct
{
    const char *type;

    void (*on_create)(cgl_page_t *p);                    /* 首次进入时构建控件树（仅一次） */
    void (*on_destroy)(cgl_page_t *p);                   /* 真正被丢弃时拆树            */

    void (*on_enter)(cgl_page_t *p, cgl_page_t *from, uint8_t kind);  /* 开始进入 */
    void (*on_exit)(cgl_page_t *p, cgl_page_t *to);                   /* 开始离开 */

    void (*on_pause)(cgl_page_t *p, cgl_page_t *by);     /* 被压在下面（PUSH/REPLACE）  */
    void (*on_resume)(cgl_page_t *p, cgl_page_t *from);  /* 上面的页面弹走，重新露出     */

    void (*on_step)(cgl_page_t *p, uint32_t step_ms);    /* 定步逻辑；仅栈顶页面         */
    void (*on_frame)(cgl_page_t *p, const cgl_clock_t *clk);  /* 每帧一次；仅栈顶页面    */

    bool (*on_event)(cgl_page_t *p, const cgl_event_t *ev);   /* 输入；仅栈顶，转场期间不派发 */
} cgl_page_vt_t;
```

**所有成员都可以为 `NULL`**（用指定初始化器书写，缺省即 `NULL`）。

```c
struct cgl_page
{
    const cgl_page_vt_t *vt;   /* 第一个成员，因此可以像控件一样"继承" */
    const char *name;
    cgl_widget_t *root;        /* 本页控件树根；在 on_create 中绑定 */
    cgl_page_nav_t *nav;       /* 所属导航器；由导航器压栈时填入    */
    void *user;                /* 页面自己的上下文（应用层使用）    */
    void *arg;                 /* 本次压栈的参数，见 cgl_page_nav_request */
    uint16_t flags;

    cgl_page_trans_cfg_t enter;  /* 本页**出现**时的转场偏好（PUSH 的进入页）   */
    cgl_page_trans_cfg_t leave;  /* 本页**消失**时的转场偏好（POP/REPLACE 的离开页） */
};

#define CGL_PAGE_F_CREATED    0x0001u   /* on_create 已执行（内部使用） */
#define CGL_PAGE_F_SHOW_BELOW 0x0002u   /* 本页在栈顶时，下面的页面继续绘制 */
```

页面把自己的控件作为**静态成员**持有，因此"销毁 → 创建"可以在同一块静态内存上反复循环，既不需要堆也不会泄漏。

### 13.2 生命周期顺序

| 动作 | 顺序 |
|---|---|
| PUSH | `on_create`（新页）→ `on_pause`（旧页）→ `on_enter`（新页）→ 转场 → 旧页被隐藏 |
| POP | `on_resume`（下层）→ `on_exit`（顶层）→ 转场 → `on_destroy`（顶层） |
| REPLACE | `on_exit`（旧页）→ `on_create`/挂载（新页）→ `on_enter`（新页）→ 转场 → `on_destroy`（旧页） |
| RESET | 依次对所有旧页 `on_exit` + `on_destroy` → 挂载新页 → `on_enter` → **无转场** |

时间契约：

- `on_step(step_ms)`：只有**栈顶**页面收到，每帧 0..N 次，固定步长。物理/逻辑写在这里。被压住的页面收不到，因此"被暂停的页面时钟仍在走"从结构上不可能发生。
- `on_frame(clk)`：只有栈顶页面收到，每帧恰好一次。补间、状态机、文本刷新写在这里。
- `on_event(ev)`：只有栈顶页面收到，且**转场期间输入被锁定**（否则用户可以在半途叠三层导航）。

### 13.3 页面的转场偏好

```c
typedef struct
{
    uint8_t  trans;   /* cgl_trans_t；CGL_TRANS_AUTO = 未声明类型 */
    uint8_t  ease;    /* cgl_ease_t；CGL_PAGE_FX_KEEP_EASE = 未声明曲线 */
    uint16_t dur_ms;  /* 毫秒；CGL_PAGE_FX_KEEP_MS = 未声明时长 */
} cgl_page_trans_cfg_t;

#define CGL_PAGE_FX_KEEP_EASE CGL_EASE_COUNT   /* 曲线：回落到 nav->ease[] */
#define CGL_PAGE_FX_KEEP_MS   0u               /* 时长：回落到 nav->duration_ms[] */
```

```c
void cgl_page_set_trans_enter(cgl_page_t *p, cgl_trans_t trans, cgl_ease_t ease, uint32_t dur_ms);
void cgl_page_set_trans_leave(cgl_page_t *p, cgl_trans_t trans, cgl_ease_t ease, uint32_t dur_ms);
```

三个参数共同描述**完整**的偏好，而不是"只改传入的那一项"：想保留原类型只改手感，就把原类型再传一次。

```c
/* 类型与手感都声明 */
cgl_page_set_trans_enter(&p->base, CGL_TRANS_COVER_UP, CGL_EASE_OUT_BACK, 180u);

/* 只声明类型，手感回落到类型表 */
cgl_page_set_trans_enter(&p->base, CGL_TRANS_GENIE_IN,
                         CGL_PAGE_FX_KEEP_EASE, CGL_PAGE_FX_KEEP_MS);

/* 撤销声明：回到"听调用者的 / 用动作默认值" */
cgl_page_set_trans_enter(&p->base, CGL_TRANS_AUTO,
                         CGL_PAGE_FX_KEEP_EASE, CGL_PAGE_FX_KEEP_MS);
```

性质与警告：

- **默认是"什么都没声明"**：`cgl_page_init()` 清除两项偏好，因此不碰该机制的页面行为与之前**完全一致**。
- **在 `on_create` 中声明对该次导航有效**：偏好只在导航被提交时（`nav__start()`）读取，而进入页的 `on_create` 在此之前执行。
- **声明在 `destroy -> create` 之后仍然有效**：它是页面的静态配置，不是每帧或每次压栈重算的东西。
- **`dur_ms` 为 0 表示"未声明"**；要表达"本页瞬间切换"必须声明 `trans = CGL_TRANS_NONE`。
- **曲线陷阱**：页面上声明的曲线与最终使用的类型是**分开**解析的。在"类型未声明、调用者最终传了 `GENIE_IN`"的页面上声明 `OUT_BACK` 会撞上 12.3 节末尾的问题——想要弹跳，请把类型也声明成滑动类。
- **`RESET` 永远是瞬间切换**，声明 `enter` 对它无效。
- 越界的 `trans`（≥ `CGL_TRANS_COUNT`）使**整次调用**无效（不会留下"改了一半"的偏好）；越界的 `ease` 被钳位为 `CGL_EASE_LINEAR`；`dur_ms` 被钳位到 65535。

### 13.4 导航动作与转场类型

```c
typedef enum
{
    CGL_NAV_PUSH = 1,  /* 压栈：旧页留在下面（on_pause），返回时 on_resume */
    CGL_NAV_POP,       /* 弹栈：顶层页被丢弃，下面一页重新露出            */
    CGL_NAV_REPLACE,   /* 替换顶层：旧页被丢弃，深度不变                  */
    CGL_NAV_RESET      /* 清空栈只留新页（回主界面）；无转场              */
} cgl_nav_kind_t;

typedef enum
{
    CGL_TRANS_NONE = 0,     /* 瞬间切换。调用者显式传入时**覆盖页面声明**      */
    CGL_TRANS_SLIDE_LEFT,   /* 新页从右侧进入，旧页向左退出                    */
    CGL_TRANS_SLIDE_RIGHT,
    CGL_TRANS_SLIDE_UP,
    CGL_TRANS_SLIDE_DOWN,
    CGL_TRANS_COVER_UP,     /* 只有新页移动，自下而上覆盖旧页（菜单/弹窗语义）  */
    CGL_TRANS_COVER_DOWN,
    CGL_TRANS_FADE,         /* 经背景色淡出淡入：前半段旧页淡出，后半段新页淡入 */
    CGL_TRANS_GENIE_OUT,    /* 旧页被"吸入"吸入口，露出下面一页（macOS 最小化） */
    CGL_TRANS_GENIE_IN,     /* 新页从吸入口"倒出"（macOS 从 Dock 恢复）        */
    CGL_TRANS_S_OUT,        /* 同 GENIE_OUT，但吸入口在右下角，路径为 S 形      */
    CGL_TRANS_S_IN,         /* 同 GENIE_IN，从右下角出来，S 形反向             */
    CGL_TRANS_AUTO,         /* 交给导航器按动作取默认值（推荐）                */
    CGL_TRANS_COUNT
} cgl_trans_t;
```

| 动作 | 默认转场 | 语义 |
|---|---|---|
| `CGL_NAV_PUSH` | `GENIE_IN` | 压栈：旧页保留（`on_pause`），新页从吸入口倒出 |
| `CGL_NAV_POP` | `GENIE_OUT` | 弹栈：当前页被吸入吸入口，露出下面一页 |
| `CGL_NAV_REPLACE` | `GENIE_OUT` | 替换栈顶，深度不变（旧页被吸走） |
| `CGL_NAV_RESET` | `NONE` | 清空栈回到主界面（瞬间切换更自然） |

| 转场 | 效果 |
|---|---|
| `GENIE_OUT` | 离开的页面被"吸入"吸入口，下面一页**在整段动画期间保持可见** |
| `GENIE_IN` | 进入的页面从吸入口倒出，离开的页面留在下面不变 |
| `S_OUT` / `S_IN` | 与 `GENIE_*` 共用同一套漏斗几何，区别只有两点：吸入口移到右下角，且 `cgl_warp_t.s_amp_q8` 由 0 变为非零（横向 S 轨迹） |
| `SLIDE_*` | 两页同时平移（新页进入，旧页退出） |
| `COVER_*` | 只有新页移动，覆盖旧页（菜单/弹窗语义） |
| `FADE` | 前半段旧页淡出到背景色，后半段新页淡入；切换发生在"整屏恰好是背景色"的时刻 |
| `AUTO` | 交给导航器：先问本次"移动"的页面，页面未声明则回落到动作默认值 |

一个转场使用**一个** `cgl_anim_t`（0..256 的进度）驱动两个页面：滑动类把进度变成两页的 `offset`，因此两页不可能失步；`FADE` 使用一个常驻的遮罩控件（挂在宿主之下、始终最上层，非 FADE 转场时不参与绘制）。

### 13.5 谁决定这次转场：页面 → 调用者 → 类型表

三件事（**哪个转场**、**多快**、**哪条曲线**）按同一顺序回落：

| 决策 | 1) 页面声明 | 2) 调用者 | 3) 回落 |
|---|---|---|---|
| 哪个转场 | `page->enter.trans` / `leave.trans` | `cgl_page_nav_request()` 传入的 `CGL_TRANS_*` | 动作默认值：PUSH→`GENIE_IN`，POP/REPLACE→`GENIE_OUT`，RESET→`NONE` |
| 时长 | `page->enter.dur_ms` / `leave.dur_ms` | —— | `nav->duration_ms[最终类型]` |
| 曲线 | `page->enter.ease` / `leave.ease` | —— | `nav->ease[最终类型]` |

**页面声明优先级最高**（包括类型）：把转场写在页面上，调用点即使显式传了别的类型也必须服从页面。若希望调用者对某一次导航强制指定，就不要在该页面上声明该项。

**唯一的例外：调用者显式传入 `CGL_TRANS_NONE`。** `NONE` 不是一种"风格"（它不回答"哪个动画"）而是"不做动画"，因此"页面声明优先"的规则对它不适用——否则就**完全没有办法表达"这次要瞬间切换"**。快照测试需要在"无转场"下取稳定帧，应用初始化也不应在首屏布局前播放动画，这两件事都依赖它。若某个页面想给自己钉死瞬间切换，它自己声明 `trans = CGL_TRANS_NONE` 即可。

**哪个页面有发言权**（即本次"移动"的页面）：

| 动作 | 有发言权的页面 | 读取哪一项 |
|---|---|---|
| PUSH | **进入页**（新页） | `enter` |
| POP / REPLACE | **离开页**（被弹出/被替换的页） | `leave` |
| RESET | —— | 框架强制瞬间切换（回主界面是"重新开始"，不是转场） |

### 13.6 每类型的时长与曲线表

时长与曲线各有一张**按类型索引**的表（`nav->duration_ms[cgl_trans_t]`，每项 16 位；`nav->ease[cgl_trans_t]`，每项 8 位）。

| 类型 | 默认时长 | 默认曲线 |
|---|---|---|
| `NONE` | 0 | `LINEAR`（仅供观测；"全改"不会触碰它） |
| `GENIE_OUT` / `S_OUT` | `CGL_CFG_GENIE_MS`（默认 320 ms） | `CGL_CFG_GENIE_OUT_EASE`（默认 `IN_QUAD`） |
| `GENIE_IN` / `S_IN` | `CGL_CFG_GENIE_MS` | `CGL_CFG_GENIE_IN_EASE`（默认 `OUT_CUBIC`） |
| 其余 | `CGL_CFG_TRANSITION_MS`（默认 220 ms） | `CGL_CFG_TRANSITION_EASE`（默认 `OUT_CUBIC`） |

S 形与竖向吸入在**时间上完全相同**（默认表中时长与曲线同源）：两种吸入的手感差异全部在**几何**（吸入口 + S 路径），不在速度。若想让 S 形单独变慢，使用 `cgl_page_nav_set_transition_duration(nav, CGL_TRANS_S_OUT, 500)`——四种吸入各有自己的表项，互不影响。

运行时接口：

| API | 语义 |
|---|---|
| `cgl_page_nav_set_duration(n, ms)` | 改变**所有**类型的时长（不触碰 `NONE`）；0 = 全部瞬间切换 |
| `cgl_page_nav_set_transition_duration(n, trans, ms)` | 只改**一个**类型；传 `CGL_TRANS_AUTO` 等价于改全部；钳位到 65535 |
| `cgl_page_nav_duration(n, trans)` | 读取某个类型当前的时长（毫秒）。读的是**类型表**，不是"某页最终会用的值" |
| `cgl_page_nav_set_ease(n, ease)` | 改变**所有**类型的曲线（不触碰 `NONE`）；越界值钳位为 `LINEAR` |
| `cgl_page_nav_set_transition_ease(n, trans, ease)` | 只改**一个**类型的曲线；`CGL_TRANS_AUTO` 等价于改全部 |
| `cgl_page_nav_ease(n, trans)` | 读取某个类型当前的曲线 |

时长决定"需要多少帧"：提交请求的那一帧本身消耗一个 `dt`，因此帧数约为 `ms / dt` 向上取整（320 ms @ 17 ms/帧 ≈ 19 帧）。

这两张表是**回落层**：已经用 `cgl_page_set_trans_enter/leave()` 声明了时长的页面，其该类型转场不理会这里。因此"让所有页面变慢"与"只让某个页面变慢"是两个不同的旋钮。

### 13.7 页面注册

```c
typedef struct
{
    cgl_screen_t *screen;     /* 借用：帧时钟、帧率、显示设备          */
    cgl_page_nav_t *nav;      /* 借用：这些页面加入的导航器            */
    void *app;                /* 应用自己的上下文（页面互链表）；框架从不解引用 */
} cgl_page_ctx_t;

typedef struct
{
    const char *name;
    cgl_page_t *page;         /* 首成员为 cgl_page_t 的调用者存储，不得为 NULL */
    void (*attach)(cgl_page_t *page, const cgl_page_ctx_t *ctx);   /* 可以为 NULL */
} cgl_page_desc_t;

uint8_t cgl_page_register(const cgl_page_desc_t *pages, uint8_t count,
                          const cgl_page_ctx_t *ctx);
const cgl_page_ctx_t *cgl_page_ctx(const cgl_page_t *p);
void cgl_page_set_root(cgl_page_t *p, cgl_widget_t *root);
void cgl_page_init(cgl_page_t *p, const cgl_page_vt_t *vt, const char *name, void *user);
```

**"增加一个页面"就是三处改动**：在自己的文件里写一个标准形态的 `void app_page_xxx_attach(cgl_page_t *page, const cgl_page_ctx_t *ctx)`；在应用的页面存储结构里加一个对象成员；在页面表里加一行。

```c
static const cgl_page_desc_t s_pages[] = {
    { "menu",  (cgl_page_t *)&s_app.menu,  app_page_menu_attach  },
    { "info",  (cgl_page_t *)&s_app.info,  app_page_info_attach  },
    { "watch", (cgl_page_t *)&s_app.watch, app_page_watch_attach },
};

(void)cgl_page_register(s_pages, (uint8_t)(sizeof(s_pages) / sizeof(s_pages[0])), &s_ctx);
```

说明：

- `cgl_page_register()` 按顺序遍历，对每一项调用 `attach`；`page` 或 `attach` 为 `NULL` 的行被跳过而不是解引用——"某个构建配置不含这个页面"因此是合法状态。
- 这里只**创建**页面，不压栈。首页由 `cgl_page_nav_reset()`（或 `push()`）安装，那一步才会运行第一次 `on_create`。
- `cgl_page_init(page, &vt, name, (void *)ctx)` 把上下文存进 `cgl_page_t::user`，之后任何回调（包括 `on_create`）都能用 `cgl_page_ctx(p)` 读回它。
- 上下文中的一切都**是借用的**：`screen` / `nav` 由移植层或测试宿主拥有，`app` 指向应用自己的存储。上下文必须比页面活得久——给它静态存储。
- 跨页引用**不通过额外参数传递**：需要兄弟页面的页面从 `ctx->app`（应用自己的链接结构）读取。这样"本构建没有该页面"就是一个合法状态（`links->foo == NULL`，菜单项显示但什么也不做），而不是再多一种构造函数变体。

### 13.8 导航 API 与输入锁

| API | 语义 |
|---|---|
| `void cgl_page_nav_init(n, name, area)` | 初始化。`area` 通常是整屏，作为平移/变形与裁剪的基础 |
| `cgl_widget_t *cgl_page_nav_host(n)` | 页面宿主控件（把它挂到场景根上） |
| `bool cgl_page_nav_request(n, kind, page, trans, arg)` | **只登记请求**，不改变控件树。同一帧内多次调用只有**最后一次**生效；非法请求返回 false 并计入 `req_dropped`；传入具体 `CGL_TRANS_*` 时，只在该页未声明类型时才生效 |
| `cgl_page_nav_push(n, page)` / `_replace` / `_reset` / `_back` | 便捷包装。`_back` 在栈中只有一页时返回 false |
| `void cgl_page_nav_frame(n, clk)` | 帧边界：若上一个转场仍在运行而新请求到来，先**立即跑完**它（`finish` 负责隐藏/销毁/清零 offset 与 warp），然后提交请求、推进转场，并把整屏标记为损坏。**这是导航器修改控件树的唯一入口** |
| `bool cgl_page_nav_event(n, ev)` | 把事件交给栈顶页面（先 `page->on_event`，未消费则走控件树分发）。转场期间返回 false 且不做任何分发——**输入锁**。`CGL_EV_BACK` 在深度 > 1 时由**导航器**直接弹栈 |
| `cgl_page_nav_top(n)` / `depth(n)` / `busy(n)` / `pending(n)` / `transitions(n)` / `dropped(n)` / `warp(n)` | 观测与转发 |
| `cgl_page_nav_set_genie_target(n, x, y)` | 设置吸入口位置，默认是 `area` 底边中点再下移 `CGL_CFG_GENIE_DROP_PX`（屏幕外的"Dock"）。`x` 是吸入口的**中心列**（不是左上角），因此"吸到右下角"应传 `area.x1`。只影响 `GENIE_OUT/IN` |

关于输入锁的设计：

- 转场期间 `screen__drain_input()`**不消费队列头部**，而是等转场结束后再投递。若在这里弹出并丢弃（"分发返回 false 就算了"），用户在 200 ms 转场期间按下的键就会真的丢失。
- 多次请求不丢：同一帧内的多次导航请求只有最后一次生效，快速连按不会丢失，也不会堆栈溢出。
- 一个按键转换为**两个**事件的常见做法（参考示例）：长按先产生 `CGL_EV_KEY_LONG`，再产生 `CGL_EV_BACK`。菜单页的 `on_event` 消费 `KEY_LONG`（解读为"进入选中项"）并顺带消费随后的 `BACK`（栈底无处可去）；不消费 `KEY_LONG` 的页面（`on_event = NULL`）则让随后的 `BACK` 到达导航器并弹栈。于是"长按返回"只写在需要它的地方，每个页面无需各自实现。

### 13.9 半透明覆盖层

默认情况下，PUSH 转场结束时 `nav__finish()` 会对离开的页面调用 `cgl_widget_set_visible(false)`——而"隐藏"意味着整棵子树**不绘制一个像素**。对不透明页面这是免费省下一次绘制；但对半透明覆盖层，下面只剩宿主背景色，`cgl_widget_set_alpha()` 透出的是背景而不是那一页的内容。因此覆盖层必须**同时做两件事**：

```c
/* 在覆盖层的 on_create / *_init 中 */
cgl_page_set_show_below(page, true);           /* 1) 让下面的页面继续绘制 */
cgl_widget_set_alpha(&p->root.base, 208u);     /* 2) 整页按 alpha 合成     */
```

```c
void cgl_page_set_show_below(cgl_page_t *p, bool show);
bool cgl_page_get_show_below(const cgl_page_t *p);
```

注意它**只管是否绘制**：

- 下面的页面**仍然收不到 `on_step`**，物理/逻辑照旧冻结。这是页面模型的核心不变量，不要为了让某个效果成立而改动它。
- 代价由下面页面的内容复杂度决定：覆盖**静态**页面几乎免费（无损坏就没有重绘），覆盖**动画**页面则昂贵。
- 链式关系同样成立：若 A 半透明覆盖 B、C 半透明覆盖 A，则只有 A 也声明之后 B 才会继续被绘制。

### 13.10 Genie 与 S 形吸入的实现要点

真实的 macOS Genie 是网格变形加像素重采样。这里没有全屏缓冲，因此走了等价路线：让每个图元逐行重算自己的落点，画完之后看起来就是被吸进去了。得到的性质：

- 实心矩形照旧填充（每源行算出"被压到哪一行、宽度多少"，然后填一段游程）；
- 文本、点阵与圆盘逐行收窄（字体的列映射同样经过 warp）；
- 代价是每行多两次乘加——实测并不比滑动转场重多少，因为整条带只绘制一次。

形状由三个因子相乘得到（源码中的 `warp__k()`）：

| 因子 | 公式 | 观感 |
|---|---|---|
| `prof` | 二次曲线，远端 1.0 → 靠吸入口一端 `CGL_CFG_GENIE_NARROW_Q8` | 侧面内凹的喇叭口；直线会变成三角锥，不像精灵 |
| `depth` | `1-(1-p)²` | 漏斗深度：早期就开始自下收窄，而远端仍然很宽 |
| `shrink` | `p²` | 整体收窄：稍后整体变细，最终收成一条竖线 |

竖直方向是**向吸入口的比例收缩**（`y' = ty + (y-ty)(1-p)`）：离吸入口越远的行移动越多，因此看起来像"自上而下倒入"，而不是整页等比缩小。

谁被吸、谁在下面露出、层级如何安排，全部由导航器决定（`nav__warp_setup()`）：`GENIE_OUT` 吸走离开的页面并把它抬到最上层，`GENIE_IN` 吸进入的页面。转场结束时 `nav__finish()` 移除 warp、清零 offset 并恢复层级。

S 形（`S_OUT` / `S_IN`）**完全复用**上面的漏斗，只在 `nav__warp_setup()` 中增加两点：吸入口移到右下角，且列映射多了一个横向项

```
x' = cx'(p) + (x - cx)*k(y)/256 + S(y)
S(y) = 3*amp*phase*g(t)/65536,   g(t) = 256*u²(1-u)²,   u = t/256
```

`g` 的形状是关键：**两端与中轴相切（`g'(0) = g'(1) = 0`）**，最大偏移在中点，因此页面向右弓出、在下半段收回来钻进角落，形成 S 路径；`phase`（OUT 取 p，IN 取 1-p）进入 S 的乘子，因此 `p = 0` 时的恒等性质完好（首帧无抖动），两个方向互为精确逆过程。

振幅上限不是调参口味而是**单调性约束**：`|S'| <= 3*(amp/256)*(6/256)`，因此只有 `s_amp_q8 <= 682` 才能保证相邻源行的落点不交叉。`nav__s_amp()` 由"半屏宽"推导振幅，再钳到 `CGL_CFG_S_AMP_MAX_Q8`（默认 160，正是 320 像素面板的推导值）。

需要留意：该上界保证的是"横向偏移本身不会越过邻行"，而**不**保证取整输出的逐行严格单调——列项四舍五入而 S 项截断，因此即使振幅很小，渲染结果在相邻行之间也会出现 1..2 像素的起伏。那是取整而非交叉；真正的折叠会表现为与页面宽度同量级的台阶。另外，S 形要求 `map_rect()` **更密地采样**：极值不在矩形角上（横向偏移在页面内部最大），只取四角会把最鼓的一段剔除掉。

改变吸入形状的旋钮是 `CGL_CFG_GENIE_NARROW_Q8`（窄端宽度）与 `warp__k()` 中的三个因子；改变吸入口用 `cgl_page_nav_set_genie_target()`。

### 13.11 页面栈与观测

| 观测项 | 含义 |
|---|---|
| `cgl_page_nav_depth(n)` | 当前栈深度（1 = 只有主界面） |
| `cgl_page_nav_busy(n)` | 转场进行中（输入被锁，外部不得改树） |
| `cgl_page_nav_pending(n)` | 有尚未提交的导航请求 |
| `cgl_page_nav_transitions(n)` | 已完成的转场次数（一次按键应当 +1） |
| `cgl_page_nav_dropped(n)` | 因目标非法而被拒绝的请求数（非零 = 调用者缺陷） |
| `cgl_page_nav_warp(n)` | 正在播放的变形描述符（无则 `NULL`）；把它交给 `cgl_canvas_map_y()` 即可自行算出"这一帧的页面被吸成了什么样" |
| `cgl_page_is_created(p)` / `cgl_page_root(p)` | 页面是否已创建 / 其控件树根 |

判定"页面切换是否真的生效"的三种方法：

1. 按一次键后 `nav.transitions` 加一，`nav.depth` 在 1/2/3 之间变化；
2. 在被压住的页面上，该页收到的步数（例如 `s_app.smash.steps`）完全不动，而全局 `clock.step_total` 持续增长；
3. 返回后该页步数恢复，且**不会**一次跳几百步（跳变意味着发生了追补）。

---

## 14. 场景

`cgl_screen_t` 把显示设备、时钟、导航器与输入环形队列组合在一起：

```c
typedef struct cgl_screen
{
    cgl_display_t *display;  /* 不拥有 */
    cgl_page_nav_t *nav;     /* 不拥有（由应用层持有） */
    cgl_clock_t clock;       /* 全项目唯一的时钟 */

    cgl_event_t queue[CGL_CFG_INPUT_QUEUE];
    uint8_t q_head, q_tail;
    uint32_t q_dropped;      /* 因队列满而丢弃的事件数（供观测） */
} cgl_screen_t;
```

| API | 语义 |
|---|---|
| `int cgl_screen_init(s, display, nav)` | 绑定显示与导航器、安装损坏汇、用 `CGL_CFG_CLOCK_STEP_MS` 装载时钟。它校验面板几何与 `CGL_CFG_*` 一致，且导航器区域覆盖整屏。参数为 `NULL` 或不一致时返回 -1 |
| `void cgl_screen_frame(s, dt_ms)` | **完整的一帧**（第 3.2 节的七个步骤） |
| `bool cgl_screen_post_event(s, ev)` | 只入队；队列满时返回 false 并递增 `q_dropped` |
| `cgl_screen_clock(s)` / `_fps(s)` / `_top(s)` / `_nav(s)` / `_root(s)` / `_redraw_all(s)` / `_dropped_events(s)` | 只读转发：时钟 / 帧率 / 栈顶页面 / 导航器 / 宿主控件 / 强制全屏重绘 / 丢弃事件数 |

**同一时刻只能有一个活动的 `cgl_screen`**：损坏汇是全局单例（见 3.5）。这是单屏设备的充分条件。

`cgl_screen_root()` 返回导航器宿主控件，覆盖整屏。两种使用方式：

- **直接挂控件**：把控件挂在宿主上，得到一个没有页面模型的界面（快速原型、单屏仪表）。
- **使用页面模型**：控件挂在页面根控件上，由 `cgl_page_*` 管理（推荐）。

---

## 15. 可选扩展模块 `cytgl_ext`

### 15.1 模块构成

该模块位于与框架**并列**的两棵树中：`include/ext/` 是它的公共 API，`src/ext/` 是它的实现。它刻意不属于框架——`src/core`、`src/render`、`src/port` 从不包含它，`libcytgl.a` 也不含它。不链接它的构建在 Flash 与 RAM 上均为零开销，这一点由**选择性链接**保证，而不是靠核心里的 `#ifdef`。

```
cgl_iso2d            位置 + 投影 + 深度排序；不认识刚体
     |
cgl_iso2d_phys2d.h   桥：唯一同时包含两层（全部为内联）
     |
cgl_phys2d           刚体、粗筛网格、求解器、竖直轴
cgl_ext_basis.h      两者共用的 Q12.4 约定与强制内联宏
```

依赖是**单向**的：`cgl_iso2d.h` 里没有 `cgl_phys2d` 的任何类型、标志或宏，它排序的是**位置**（通过 `cgl_iso2d_src_t` 中的一个访问器）。桥是两层唯一汇合的地方，因此也是唯一允许同时包含两者的文件。

模块包含下列效果，每个都按同样方式上下分离（引擎在下，绘制器在上）：

| 效果 | 引擎（框架无关） | 绘制器（认识画布） |
|---|---|---|
| 2.5D 刚体物理与投影 | `cgl_phys2d.[ch]`、`cgl_iso2d.[ch]`、`cgl_iso2d_phys2d.h`、`cgl_ext_basis.h`、`cgl_*_config.h` | 由使用者自行绘制 |
| 粒子云（子弹时间） | `cgl_particles.[ch]`、`cgl_particles_tables.[ch]`、`cgl_particles_config.h` | `cgl_particles_view.[ch]` |
| 碎裂场景 | `cgl_debris.[ch]`、`cgl_debris_config.h` | `cgl_debris_view.[ch]` |
| 重力球 | `cgl_bounce.[ch]`、`cgl_bounce_config.h` | `cgl_bounce_view.[ch]`（含独立小球控件） |
| 可编程粒子发射器 | `cgl_emitter.[ch]`、`cgl_emitter_config.h` | `cgl_emitter_view.[ch]` |

**引擎**只包含 `<stdint.h>` / `<stdbool.h>` / `<stddef.h>`；**绘制器**是唯一包含 `<cytgl/cgl_canvas.h>` 的文件。这条单向规则也写在构建脚本里：绘制器源文件只在框架目标存在于构建图中时才被加入。

模块的公共头文件以 `<ext/...>` 引入，与 `<cytgl/...>` 同属 `include/` 这一个包含根，因此一个 `-I include` 同时服务两者。

### 15.2 定点约定

| | 物理与投影层 | 粒子引擎 |
|---|---|---|
| 格式 | Q12.4（`CGL_EXT_Q4_SHIFT` = 4，`CGL_EXT_Q4_ONE` = 16） | Q8.8（`CGL_PARTICLES_SHIFT` = 8，`CGL_PARTICLES_ONE` = 256） |
| 分辨率 | 1/16 像素 | 1/256 像素 |
| 量程（`int16_t`） | 约 ±2047 像素 | 约 ±127.99 像素（由"世界半跨 ±120 像素"的断言把守） |

两者的取舍相反：Q12.4 量程大但分辨率低，Q8.8 分辨率高但量程小。碰撞世界大而 1/16 像素足够；粒子场景整体只有约 232 像素宽、相机运动是亚像素级的，因此**分辨率重要而量程不重要**。两种约定**从不相遇**：粒子引擎不读任何 `cgl_phys2d` 类型，也不写任何 `cgl_phys2d` 字段。

相机矩阵的系数在物理层是 **Q8**，粒子层是 Q8.8；`cgl_phys2d_to_px()` 是**截断**的 `>> 4`。粒子引擎中所有涉及移位的定点乘法都写成除以 2 的幂（`CGL_PARTICLES_MUL(a,b)` 即 `(a*b)/256`），使取整方向是"向零截断"而不是"向 −∞"——若用 `>>`，负速度的衰减会比正速度略快，爆炸云会可见地弯曲。

### 15.3 `cgl_phys2d`：定点圆盘刚体世界

模型：圆形形状；**转动惯量无穷大（刚体永不旋转）**；点阵与一颗无穷重的"重球"质量相同；**平面内零重力、零摩擦、零恢复系数**；纯平移圆盘动力学 = 均匀网格粗筛 + 圆-圆窄相 + 非弹性冲量 + 无穷重运动学刚体。全部 Q12.4 整数运算。

**2.5D 竖直轴（z）**：每个刚体带 `z` 与 `vz`，受重力积分并在 `z = 0` 落地，但**从不参与碰撞**——求解器始终是 XY 平面内的纯圆盘求解器。原因有二：隐喻的正确性（XY 是地面，因此从上方飞过的碎块仍会撞到它经过的东西）与成本（粗筛、冲量求解与调参都保持不变且可测试）。竖直轴由 `cgl_iso2d` 投影到屏幕 y。碎块在地面上弹跳的效果来自 `cgl_phys2d_step()` 末尾的起飞规则：平面速度超过阈值即离地，落回、回弹，只要仍然够快就再次起飞。

**类型**

```c
#define CGL_PHYS2D_FLAG_KINEMATIC 0x0001u  /* 不受冲量（无穷质量），但仍会移动   */
#define CGL_PHYS2D_FLAG_ACTIVE    0x0002u  /* 参与仿真                        */
#define CGL_PHYS2D_FLAG_SPHERE    0x0004u  /* 渲染为受光球体加地面阴影，而非平面点 */

typedef struct {
    int16_t x, y;      /* 位置，Q12.4                    */
    int16_t vx, vy;    /* 速度，Q12.4/步                  */
    int16_t r;         /* 碰撞半径，Q12.4                 */
    int16_t z;         /* 离地高度，Q12.4（2.5D，不小于 0） */
    int16_t vz;        /* 竖直速度，Q12.4/步               */
    uint16_t flags;
} cgl_phys2d_body_t;   /* 16 字节 */
```

```c
typedef struct {
#if CGL_PHYS2D_USER_STORAGE
    cgl_phys2d_body_t *body;      /* 调用者存储，capacity 项              */
    int16_t *next;                /* 调用者存储，capacity 项              */
    int16_t *cell_head;           /* 调用者存储，CGL_PHYS2D_GRID_CELLS 项 */
    uint16_t capacity;            /* 池容量，由调用者决定                 */
#else
    cgl_phys2d_body_t body[CGL_PHYS2D_MAX_BODIES];
    int16_t next[CGL_PHYS2D_MAX_BODIES];
    int16_t cell_head[CGL_PHYS2D_GRID_CELLS];
#endif
    uint16_t count;           /* 已加入的刚体数（0..容量）      */
    uint16_t active;          /* 仍在仿真域内的刚体数           */
    uint16_t active_dynamic;  /* 其中非运动学的刚体数           */
    uint32_t step;            /* 真正跑过的仿真子步数（深度排序的戳记） */
#if CGL_PHYS2D_MAX_SPRINGS > 0
    cgl_phys2d_spring_t spring[CGL_PHYS2D_MAX_SPRINGS];  /* 约束池 */
    uint16_t spring_count;    /* 存活的约束槽数 */
#endif
#if CGL_PHYS2D_MAX_CAPSULES > 0
    cgl_phys2d_capsule_t capsule[CGL_PHYS2D_MAX_CAPSULES]; /* 障碍池 */
    uint16_t capsule_count;   /* 存活的障碍槽数 */
#endif
    uint16_t time_scale;      /* Q8：0 = 冻结，CGL_PHYS2D_TIME_ONE = 实时（第 25 章） */
    uint16_t time_accum;      /* Q8 子步余数，恒小于 CGL_PHYS2D_TIME_ONE */
} cgl_phys2d_t;
```

其中有两个成员在进入它们那一章之前就值得说明：`step` 计的是**真正跑过的子步**（而不是调用次数），因为 `cgl_iso2d` 把它当作"位置集合的身份"，所以时间缩放为 0 的世界必须不触发重新排序；而两个可选池在 `CGL_PHYS2D_MAX_SPRINGS` / `CGL_PHYS2D_MAX_CAPSULES` 非零之前**根本不存在**（两者默认都是 0），因为参考应用的世界位于一个 union 分支里，链接器要找的是那个分支的总大小——见 25.6 与 26.5。

数组是**公开成员**（不是不透明类型），示例与测试直接索引 `world.body[i]`。

```c
typedef struct {
    cgl_phys2d_body_t *body;   /* capacity 项       */
    int16_t *next;             /* capacity 项       */
    int16_t *cell_head;        /* GRID_CELLS 项     */
    uint16_t capacity;         /* 1..32767         */
} cgl_phys2d_storage_t;                                 /* 仅 CGL_PHYS2D_USER_STORAGE=1 */

#define CGL_PHYS2D_STORAGE_BYTES(cap) /* 池 + next + cell_head 的字节数 */
```

距离约束是**一对**刚体的事，所以它刻意既不是刚体标志、也不是刚体记录的一部分：世界已经有了一对刚体所需要的两样东西（带稳定索引的池，以及一个知道"什么是运动学刚体"的位置修正），缺的只是"对的清单"。

```c
#define CGL_PHYS2D_SPRING_RIGID 0x01u   /* 用位置求解满足长度，而不是施加力 */

typedef struct {
    int16_t a, b;      /* 刚体索引；a < 0 表示空槽            */
    int16_t rest;      /* 静止长度，Q12.4（>= 0）             */
    uint16_t k_q8;     /* 软弹簧刚度，Q8/步：256 = 1.0，0 = 惰性 */
    uint8_t damp_q8;   /* 软弹簧阻尼，Q8：每步去掉的相对法向速度比例。
                          0 = 永远振铃，255 = 一步内基本静止 */
    uint8_t flags;     /* CGL_PHYS2D_SPRING_RIGID */
} cgl_phys2d_spring_t;                                                     /* 10 字节 */
```

| API | 语义 |
|---|---|
| `int cgl_phys2d_spring_add(cgl_phys2d_t *w, const cgl_phys2d_spring_t *s)` | 加入一条约束，返回槽号；请求被**拒绝**时返回 **-1**（池满、本构建没有池、`a == b`、`rest < 0`、索引超出 `w->count`）。拒绝会被**计数** |
| `bool cgl_phys2d_spring_set(w, i, s)` / `bool cgl_phys2d_spring_remove(w, i)` | 原地改写一个槽（同样校验）/ 释放一个槽。释放空槽返回 `false`，且**不算**拒绝 |
| `uint16_t cgl_phys2d_spring_count(w)` / `const cgl_phys2d_spring_t *cgl_phys2d_spring_at(w, i)` | 存活的槽数 / 读一个槽（空槽或越界返回 `NULL`） |
| `uint32_t cgl_phys2d_spring_rejected(void)` | 累计被拒绝的 `_add()` / `_set()` 次数；正常为 0 |
| `void cgl_phys2d_set_time_scale(w, q8)` | 0 = 冻结，`CGL_PHYS2D_TIME_ONE`（256）= 实时。超过 256 会被钳制**并计数**（`cgl_phys2d_time_clamped()`） |
| `uint16_t cgl_phys2d_time_scale(w)` / `cgl_phys2d_time_accum(w)` | 当前缩放 / 子步余数（恒小于 256）。用于诊断 |
| `uint8_t cgl_phys2d_advance(w)` | 推进**一帧**被缩放的时间：喂累加器并跑 0 或 1 个子步，返回真正跑了几个。缩放为 256 时它就是 `step()` 加两次加法，测试逐字节钉住了这一点 |

上面每一个约束函数在**所有**构建里都会编译进去，包括默认那个根本没有池的构建；在那个构建里它们拒绝并计数，而不是链接失败——所以打开这个开关是改一个值，而不是改调用点。

**胶囊**是"带半径的线段"——一条粗线扫过的形状，也是这个世界对"胶囊刚体"的回答，但它本身不是刚体：它按构造就是静态的，不进粗筛网格，它的 pass 是一个带精确 AABB 剔除的刚体循环（推理在第 26 章，这里只说 API 的形状）。槽位 `r < 0` 表示空闲，和弹簧的 `a < 0` 完全对应。

```c
typedef struct {
    int16_t x0, y0;    /* 线段端点 P0，Q12.4                                     */
    int16_t x1, y1;    /* 线段端点 P1，Q12.4；P1 == P0 就是半径 r 的圆           */
    int16_t r;         /* 胶囊半径，Q12.4；**为负表示空闲槽**                    */
} cgl_phys2d_capsule_t;                                                    /* 10 字节 */

#define CGL_PHYS2D_CAPSULE_LIMIT_Q4 ((int16_t)(1 << 14))  /* 端点：±1024 px */
#define CGL_PHYS2D_CAPSULE_MAX_R_Q4 ((int16_t)(1 << 12))  /* 半径：≤ 256 px */
```

| API | 语义 |
|---|---|
| `int cgl_phys2d_capsule_add(cgl_phys2d_t *w, const cgl_phys2d_capsule_t *c)` | 加入一个障碍，返回槽号；被拒绝时返回 **-1**（池满、本构建没有池、`r < 0`、`r > CGL_PHYS2D_CAPSULE_MAX_R_Q4`、端点超出 `CGL_PHYS2D_CAPSULE_LIMIT_Q4`）。拒绝会被**计数**。与弹簧不同，它不引用任何刚体，所以可以在刚体之前、之后或完全没有刚体时加入 |
| `bool cgl_phys2d_capsule_set(w, i, c)` / `bool cgl_phys2d_capsule_remove(w, i)` | 原地改写一个槽（同样校验）/ 释放一个槽。释放空槽返回 `false`，且**不算**拒绝 |
| `uint16_t cgl_phys2d_capsule_count(w)` / `const cgl_phys2d_capsule_t *cgl_phys2d_capsule_at(w, i)` | 存活的障碍数 / 读一个槽（空槽或越界返回 `NULL`） |
| `uint32_t cgl_phys2d_capsule_rejected(void)` | 累计被拒绝的 `_add()` / `_set()` 次数；正常为 0 |

表里的两个边界是拒绝而不是钳制，理由与模块其他地方一样：窄相位要对坐标差与半径和求平方，而处在 `int16_t` 边缘的胶囊会让接触测试所用的 `int32` 乘积溢出。世界实际只会看面板周围 ±40 px，所以拒绝之外的部分本就一无所失。

| API | 语义 |
|---|---|
| `uint16_t cgl_phys2d_capacity(const cgl_phys2d_t *w)` | 池容量。运行时模式下返回 `capacity`，否则返回编译期的 `CGL_PHYS2D_MAX_BODIES`。它是函数而不是成员：在嵌入式形态下成员会变成一个常驻 RAM 的常量，而 `sizeof(cgl_phys2d_t)` 是模块公布的资源成本的一部分 |
| `void cgl_phys2d_storage(cgl_phys2d_storage_t *st, body, next, cell_head, cap)` | 【仅用户存储模式】把调用者声明的存储打包成描述符 |
| `bool cgl_phys2d_init_storage(cgl_phys2d_t *w, const cgl_phys2d_storage_t *st)` | 【仅用户存储模式】该模式下获得可用世界的唯一途径。空数组、零容量或超出 `int16_t` 索引范围时返回 false，并把世界留在**不可用**状态（随后的 `step()` 什么也不做） |
| `void cgl_phys2d_reset(cgl_phys2d_t *w)` | 清空世界（保留存储）：把 `count`、`step`、两个可选池与时间累加器都归零，并把**时间缩放设回实时**（世界没有独立的初始化函数，而 `0` 已经表示"冻结"，所以放着不管会让一个零初始化的世界静静地不动）。对刚体它**只把 `count` 归零**：不释放任何东西，也不通知任何人"你的索引现在属于别人了" |
| `int cgl_phys2d_add(cgl_phys2d_t *w, x, y, vx, vy, r, flags)` | 加入一个刚体，返回其索引；池满时返回 **-1** |
| `void cgl_phys2d_step(cgl_phys2d_t *w)` | 积分一步，求解全部接触，然后是刚性连杆，最后是障碍。它**恰好是一步**，且**忽略时间缩放**；何时发生完全由调用者决定。它计的是"真的动了"，不是"谁叫了它"（第 25 章） |
| `int16_t cgl_phys2d_to_px(int16_t q)` | 定点转像素（**截断**） |

编译期一致性闸门（都在 `cgl_phys2d.h` 末尾，用 `_Static_assert`）：网格单元 1..256 像素、池容量 1..32767、世界边界不超 32767、网格 W/H 为正、约束池与胶囊池 0..32767（槽索引是 `int16_t`）、胶囊恰好是 10 字节（这是公布的成本），以及**参考几何的锚点**——`CGL_PHYS2D_CELL_Q4 == 8 * ONE`、`WORLD_W == 400 * ONE`、`WORLD_H == 256 * ONE`、`GRID_W == 50`、`GRID_H == 32`。理由是物理调参（5 邻域粗筛扫描、`cgl_phys2d__resolve()` 中"只有邻居会被提交"这一假设）是在 400×256 世界、50×32 网格上测出来的；一个悄悄改掉网格的宏**不会响亮地失败**，而是让碰撞停止发生，唯一症状是"球直接穿过点阵"。有意改世界尺寸时，必须同时重新推导这些闸门。（胶囊不需要重新推导其中任何一条——第 26 章。）

### 15.4 `cgl_iso2d`：投影与深度排序

投影（世界 Q12.4 → 屏幕像素，全整数）：

```
ground_x = ((m00 * x + m01 * y) >> 12) + ox
ground_y = ((m10 * x + m11 * y) >> 12) + oy      <- 同时也是深度键
screen_y = ground_y - ((kz * z) >> 12)
```

**深度键为什么不是 y**：等轴测下"按 y 排序"是错的，相机深度是投影后的地面 y，即 `m10*x + m11*y`。参考点阵是一长条（106 × 14 格）：x 相差 300 像素而 y 只差几十像素，只按 y 排序会让同一行内相距 300 像素的两个点看起来等距，遮挡关系变得随机。统一取 `ground_y` 作为键，既在等轴测风格下自动是两个世界轴的加权和，又在平面风格下（`m10 = 0`）退化为 `y`，因此一段代码对两种相机都正确。

**为什么用计数排序**：深度键是有界的屏幕坐标（0..171），桶排序是 O(n + 256)，完全确定——无比较、无递归、无 2 KB 的比较排序暂存、无最坏情况。结果按**远 → 近**排列（桶 0 = 屏幕顶端 = 最远），直接顺序绘制：不需要 z 缓冲（条带渲染本来也无处安放它）。

**排序每个物理步只做一次，不是每条带一次**：渲染器每 4 像素条带被调用一次（320×172 屏为 43 条带），按条带排序等于浪费 43 倍工作量。排序结果携带**戳记**（`s->stamp == src->stamp` 时立即返回），因此谁触发这一步无关紧要。戳记具体是什么由调用者决定：对物理世界是 `world->step`，对精灵列表就是调用者所谓的"一次更新"。

**类型**

```c
typedef struct {
    int16_t m00, m01;  /* 屏幕 x 系数，Q8（与世界 Q12.4 坐标 >>12 相乘得到像素） */
    int16_t m10, m11;  /* 深度（= 地面屏幕 y）系数，Q8，同时是排序键          */
    int16_t kz;        /* 高度抬升系数，Q8                              */
    int16_t ox, oy;    /* 屏幕偏移，像素                                */
} cgl_iso2d_cam_t;

typedef enum {
    CGL_ISO2D_STYLE_ISO = 0,          /* 斜视地面；两个世界轴的竖向压缩分别求解，目标是让点阵
                                         投影后的最小间距最大（"最透气的点阵"）。工程默认 */
    CGL_ISO2D_STYLE_ISO_UNIFORM = 1,  /* 教科书 30 度：m10 == m11。方世界下的最优解
                                         （等边三角点阵）；世界越狭长，它压得越扁 */
    CGL_ISO2D_STYLE_FLAT = 2          /* 单位矩阵：XY 一比一铺在屏幕上（旧的平面外观，无伪 3D） */
} cgl_iso2d_style_t;

typedef struct { int16_t x, y, z; } cgl_iso2d_pos_t;   /* 世界 Q12.4；z 不小于 0 */

typedef struct {
    bool (*read)(const void *ctx, uint16_t i, cgl_iso2d_pos_t *out);  /* false = 第 i 个元素不在场景中 */
    const void *ctx;      /* 原样回传给 read：调用者自己的状态（例如物理世界） */
    uint16_t count;       /* 提交给 read 的元素数：0..count-1 */
    uint32_t stamp;       /* 当前位置集合的身份标识 */
} cgl_iso2d_src_t;

typedef struct {
    int16_t order[CGL_ISO2D_MAX_POINTS];      /* 元素索引，远 -> 近，直接顺序绘制 */
    uint16_t bucket[CGL_ISO2D_DEPTH_BUCKETS];
    uint16_t count;   /* order 中有效元素的个数 */
    uint32_t stamp;   /* 上次排序对应的 src->stamp */
    bool valid;       /* 为 false 时下一次排序保证重排 */
} cgl_iso2d_sorter_t;

typedef struct { cgl_iso2d_cam_t cam; cgl_iso2d_sorter_t sorter; } cgl_iso2d_view_t;
```

`read` 的契约：必须从元素 `i` 填充 `*out` 并返回 `true`，或在该元素不属于场景时返回 `false` 以跳过。只在 `i ∈ [0, count-1]` 上、按递增顺序、**每次排序两遍**（一遍统计每桶数量，一遍放置）被调用，且"两遍必须给出相同答案"。

| API | 语义 |
|---|---|
| `void cgl_iso2d_cam_fit(cam, style, wx0, wy0, ww, wh, vx, vy, vw, vh)` | 让世界矩形恰好落进视口矩形（两者都居中）并推导投影系数。**保证**：返回后世界矩形四角的投影一定落在 `[vx, vx+vw-1] × [vy, vy+vh-1]` 内——函数内部会测量自己的结果并持续收缩，因为定点取整会把"计算上刚好装下"变成"漏出一两个像素"。唯一无法修复的情况是视口比单位尺度下的世界还小：此时它停止收缩并**返回它能给出的最小相机**，而不是失败 |
| `void cgl_iso2d_cam_set(cam, m00, m01, m10, m11, kz, ox, oy)` | 低层入口：直接交出矩阵，便于在真实硬件上试角度 |
| `void cgl_iso2d_project_rect(cam, wx0, wy0, ww, wh, *x0, *y0, *x1, *y1)` | 世界矩形（z = 0）投影后的屏幕包围盒。四角都要投影再取最小/最大：该投影下矩形变成平行四边形，不能只看对角线 |
| `int32_t cgl_iso2d_ground_x(cam, wx, wy)` / `ground_y(...)` | 地面投影（**不含** `ox`/`oy`）。`ground_y` 就是深度键：越大越靠近观察者 |
| `void cgl_iso2d_project(cam, wx, wy, wz, *sx, *sy)` | 世界 Q12.4 → 屏幕像素，内部会加上 `cam.ox`/`cam.oy` |
| `void cgl_iso2d_sorter_reset(s)` | 强制下一次 `sort()` 重排。**世界重建或相机改变之后必须调用** |
| `void cgl_iso2d_sort(s, cam, src)` | 按深度把 `src` 排成绘制顺序（远 → 近）。同一 `src->stamp` 再次调用是**空操作**，因此一帧的每条带都可以安全调用。超过 `CGL_ISO2D_MAX_POINTS` 的元素被**忽略**（表装不下） |
| `void cgl_iso2d_view_init(v)` | 初始化相机 + 排序器这对组合：每个场景拥有一次，可被多个控件共享 |

**桥 `cgl_iso2d_phys2d.h`**（全部内联）：

```c
_Static_assert(CGL_PHYS2D_MAX_BODIES <= CGL_ISO2D_MAX_POINTS,
   "the cgl_phys2d pool is larger than the cgl_iso2d sort table: raise CGL_ISO2D_MAX_POINTS "
   "(cgl_iso2d_config.h) or lower CGL_PHYS2D_MAX_BODIES (cgl_phys2d_config.h)");
/* 诊断文本为源码原文（英文）；含义：cgl_phys2d 的池比 cgl_iso2d 的排序表大 */

bool cgl_iso2d_phys2d_read(const void *ctx, uint16_t i, cgl_iso2d_pos_t *out);
void cgl_iso2d_phys2d_src(cgl_iso2d_src_t *src, const cgl_phys2d_t *w);
void cgl_iso2d_sort_bodies(cgl_iso2d_sorter_t *s, const cgl_iso2d_cam_t *cam,
                           const cgl_phys2d_t *w);
```

`read` 中：元素 `i` 就是刚体 `i`；带 `CGL_PHYS2D_FLAG_ACTIVE` 时参与；`i >= w->count` 或刚体不活跃时返回 false。`src` 的 `stamp = w->step`——物理步数**就是**位置集合的身份。`sort_bodies()` 在栈上构造 `src` 并调用 `cgl_iso2d_sort()`。

### 15.5 `cgl_particles`：Q8.8 粒子云与环绕相机

三条承诺：**无浮点**（所有时变量都是 Q8.8 或小整数，目标文件中没有 `sinf`/`cosf`/`sqrtf` 调用）；**热路径无除法、无 libgcc 辅助函数**（透视除法是一张倒数表加一次线性插值，三角是 64 项 0..90° 正弦表经象限折叠，128 字节 Flash 覆盖整圈）；**每个粒子 12 字节**。

为什么不扩展 `cgl_iso2d`：它是矩阵一次拟合、此后永不改变的固定正交投影，且它的逆（屏幕 → 世界）不存在，因此"绕场景走动相机"无法表达；把它改成通用 3D 相机会让整个应用付出 Flash 与 RAM 预算，并破坏模块已公布的契约。

**定点工具**

```c
#define CGL_PARTICLES_SHIFT 8
#define CGL_PARTICLES_ONE   256
#define CGL_PARTICLES_PX(v) ((int32_t)(v) * CGL_PARTICLES_ONE)      /* 仅用于编译期常量 */
#define CGL_PARTICLES_MUL(a, b) ((int32_t)(((int32_t)(a) * (int32_t)(b)) / CGL_PARTICLES_ONE))
#define CGL_PARTICLES_ANGLE_FULL 65536u

int32_t cgl_particles_cell_x(int i);
int32_t cgl_particles_cell_y(int j);
int16_t cgl_particles_clamp_i16(int32_t v);
uint8_t cgl_particles_clamp_u8(int32_t v);
int16_t cgl_particles_sin_q8(uint8_t a);      /* Q8.8，-256..256；a 是 16 位角度的最高字节 */
int16_t cgl_particles_cos_q8(uint8_t a);      /* = sin_q8(a + 0x40) */
int32_t cgl_particles_recip_q16(int32_t d8);  /* 1/深度，Q16.16；查表 + 一次线性插值 */

extern const uint8_t  cgl_particles__sin_q8[64];
extern const uint16_t cgl_particles__recip[385];
```

角度约定：一整圈 = 65536（`uint16_t`），64 单位 = 90°。正弦表把 `sin(90°)` 钳到 **255** 而不是 256——256 装不进 `uint8_t`；若不加钳位会被写成 `0x100` 并在数组里截断为 0，使 `sin(90°)` 变成**零**（奇异相机矩阵，而不是取整误差）。倒数表按深度自身索引（`cgl_particles__recip[d] = round(65536/d)`），前 128 项（深度 0..127）从不读取，存在的目的是让"深度 → 索引"成为**恒等映射**，从而在内层循环里省掉一次减法或移位：它花 256 字节 Flash，换取每个粒子每条带少一条指令。

**世界与相机常量**

| 宏 | 默认 | 含义 |
|---|---|---|
| `CGL_PARTICLES_GRID_W` / `_GRID_H` | 106 / 14 | 参考点阵的格数（调用者据此写单元格坐标回调） |
| `CGL_PARTICLES_CELL_PITCH_Q8` | 560 | 格距 = 2.1875 像素。参考徽标 106 格 × 3 像素 = 318 像素，装不进 Q8.8 的 ±120 像素窗口，因此整个场景缩放到 240/318 = 0.755，2.1875 是仍能把整格留在窗口内的最近格距 |
| `CGL_PARTICLES_WORLD_HALF_SPAN_Q8` | `PX(120)` | 世界半跨，安全闸门（不是相机参数）：Q8.8 在 `int16_t` 中只能表达 ±127.99 像素 |
| `CGL_PARTICLES_NEAR_Q8` / `_FAR_Q8` | 128 / 383 | 近、远裁剪面；`recip_q16()` 中的钳位**就是**近远平面 |
| `CGL_PARTICLES_BUCKETS` | 128 | 计数排序桶数：128..383 像素的深度窗口被分成 2 像素分辨率，比粒子画出的 3 像素点更细，因此量化不可能可见地重排两个粒子 |
| `CGL_PARTICLES_MAX` | 500 | 池中粒子数，每个 12 字节——**决定 RAM 的大头**（500 个 = 6.0 KB），同时决定爆炸能喷出多少碎屑 |
| `CGL_PARTICLES_CAM_PITCH_A` | 21 | 固定俯仰角，21/256 圈 = 29.5° |
| `CGL_PARTICLES_CAM_DIST_PX` / `_FOCAL_PX` | 210 / 235 | 相机距离与焦距，两者共同决定投影尺度，并由两条 `_Static_assert` 约束在"既不出视口、也不是中间一小团"的区间内 |
| `CGL_PARTICLES_CAM_DOLLY_Q8` | 40 | 推拉振幅 |
| `CGL_PARTICLES_TRIGGER_TICKS` | 78 | 触发时刻，单位是**逻辑步**（不是毫秒；引擎没有时间概念，它只数步数并通过 `cgl_particles_tick()` 报告） |
| `CGL_PARTICLES_DOT_SPAN_Q8` / `_DOT_BASE_Q8` | 384 / 256 | 点的直径随透视尺度从 1.0 像素长到 2.5 像素，并钳到 1..3 像素 |

**类型**

```c
typedef struct {
    int16_t x, y, z;    /* 位置，Q8.8，世界空间（原点 = 徽标中心） */
    int8_t  vx, vy, vz; /* 速度，Q8.8/逻辑步                     */
    uint8_t life;       /* 剩余寿命（步）；0 = 空槽               */
    uint8_t bucket;     /* 本帧深度桶，0 = 离相机最远              */
    uint8_t hit;        /* 0 = 停在原格上，1 = 已释放              */
} cgl_particle_t;       /* 恰好 12 字节（有 _Static_assert 把守） */
```

速度用 `int8_t` 而非 `int16_t`：位置必须站在世界中心 ±116 像素处，因此需要 int16；速度不需要，因为爆发中的最大速度远低于 0.5 像素/步。把三个速度降到 8 位使整个云从 7.5 KB 降到 6.0 KB——省下页面 RAM 的四分之一。`hit` 并不浪费：对齐是 2（因为 int16 成员），11 字节本来也会被填充到 12。**停放的粒子（`hit = 0`）被 `step()` 完全跳过**——不受重力、不消耗寿命——这正是未触及的那部分点阵能精确留在原地的原因。**字段顺序是承重的**：位置在前、三个速度字节其次、标量最后，编译器没有机会插入空洞。

```c
typedef struct {
    int16_t m00, m01, m02;   /* 相机 x = (m00*x + m01*y + m02*z) / 256 */
    int16_t m10, m11, m12;   /* 相机 y */
    int16_t m20, m21, m22;   /* 相机 z——**排序键** */
    int32_t dist_q8;         /* 沿视轴的相机距离，Q8.8 */
    int32_t orbit_q8;        /* 推拉的额外深度偏移 */
    int32_t focal_q8;        /* 焦距 */
    int32_t ox_q8, oy_q8;    /* 投影原点（屏幕中心），Q8.8 */
} cgl_particles_cam_t;

typedef struct {
    int32_t origin_x_q8, origin_y_q8;   /* 徽标格中心的 Q8.8 坐标 */
    int16_t pitch_q8;                   /* 格距 */
    uint16_t max_active;
} cgl_particles_world_t;

typedef struct {
    cgl_particle_t particle[CGL_PARTICLES_MAX];
    uint16_t order[CGL_PARTICLES_MAX];       /* 排序后的索引，远 -> 近 */
    uint16_t bucket[CGL_PARTICLES_BUCKETS];  /* 桶计数，随后复用为前缀和 */
    uint16_t active, max_active;
    uint32_t seed;      /* xorshift 状态：不使用 libc rand，确定性 */
    uint8_t tick;       /* 本轮已仿真的逻辑步数 */
    bool sorted;
} cgl_particles_t;

typedef union {
    cgl_particle_t align_particle;
    uint16_t align_u16;
    uint32_t align_u32;
    uint8_t bytes[CGL_PARTICLES_STORAGE_BYTES(CGL_PARTICLES_MAX)];
} cgl_particles_storage_t;

#define CGL_PARTICLES_STORAGE_BYTES(n)   /* n == CGL_PARTICLES_MAX 时恰为 sizeof(cgl_particles_t) */
```

`ox_q8` / `oy_q8` 必须是 `int32_t`：320 像素面板的中心需要 160 × 256 = 40960，装不进 `int16_t`，会静默回绕成负数，症状是投影原点左移 160 像素（云画在屏幕外，而深度排序完全正常）。

`cgl_particles_storage_t` 这个 **union 类型**存在的理由是让使用者有一个正确对齐的载体：引擎会把存储强转为 `cgl_particles_t`，其中 `uint32_t seed` 要求 4 字节对齐，而"尺寸正确但对齐错误的强转"是未定义行为。

| API | 语义 |
|---|---|
| `cgl_particles_t *cgl_particles_init(void *storage, uint32_t storage_bytes)` | 把引擎绑到调用者存储；**不分配任何内存**，存储只绑定一次并比引擎活得久。存储必须至少 `CGL_PARTICLES_STORAGE_BYTES(CGL_PARTICLES_MAX)` 字节且按 4 字节对齐。缓冲过小会被**拒绝**（返回 `NULL`）而不是越界写入 |
| `void cgl_particles_build(s, dot_count, is_lit, cell_x, cell_y)` | 构建处于**静止**状态的一轮：点阵每个点亮格一个粒子，精确落在自己的格上，其余备用粒子停在中心待用。它通过两个回调访问位图，而不是包含位图头文件——这使引擎保持自包含、可宿主测试，也让测试可以喂给它一张合成网格 |
| `void cgl_particles_burst(s, impact_x, impact_y, impact_z)` | 引爆：给每个停放粒子一个向外的速度，如同球在 `impact_x/y/z`（Q8.8）处撞击并朝 +x 行进。同时也是调用者"子弹时间"倒计时开始的地方 |
| `uint16_t cgl_particles_impact(s, ball_x_q8, ball_r_q8)` | 把重球的**扫掠**推进一个逻辑步：释放球的**前缘**已经到达的每个粒子，并**返回释放了几个**（0 = 球还没碰到那片区域）。逐点释放而非整体引爆，是因为整体引爆会让球还没碰到大部分点时那些点就飞走，读作"徽标在球到达之前就溶解了" |
| `void cgl_particles_reset(s)` | 丢弃全部粒子（`life = 0`） |
| `const cgl_particles_world_t *cgl_particles_world(s)` | 世界常量（原点、格距） |
| `void cgl_particles_step(s)` | 一个**逻辑**步：重力、阻尼、积分、剔除。步是单位化的，它不知道毫秒是什么；页面拥有时间尺度并每固定步调用它 0..N 次，这正是"时间几乎停止"的整数表达法 |
| `int16_t cgl_particles_pos(s, i, axis)` / `int8_t cgl_particles_vel(s, i, axis)` | 读位置/速度（axis：0 = x，1 = y，2 = z），供测试使用，无需了解结构布局 |
| `uint16_t cgl_particles_sort(s, cam)` | 针对一个相机做深度排序（远 → 近），**返回仍存活的粒子数**。相机变化时必须重排——本页环绕运行时就是每帧 |
| `uint16_t cgl_particles_order_at(s, k)` | 第 k 个绘制顺序的粒子索引（0 = 最远） |
| `void cgl_particles_cam_look(cam, yaw_u8, orbit_q8, frame)` | 生成相机矩阵。`yaw_u8` 是 16 位角度的最高字节（0..255 = 一圈）；`orbit_q8` 是沿视轴的推拉偏移（保持 `\|orbit_q8\| < 64`，否则深度钳位会吃掉场景的远端）；`frame` 决定投影中心 |
| `uint16_t cgl_particles_active(s)` / `max_active(s)` / `uint8_t cgl_particles_tick(s)` | 观测 |
| `uint16_t cgl_particles_view_draw_band(s, cam, c, band_y0, band_y1, color)` | 把落在 `[band_y0, band_y1)` 内的粒子画进画布。**必须按条带递增顺序每带调用一次**；排序**必须已经用传入的相机做过**（它自己不排序）。返回实际绘制的粒子数 |

`cgl_particles_cam_t` 里的 `ox_q8`/`oy_q8`、`cgl_particles_rect_t`（与 `cgl_rect_t` 形状相同但**刻意是不同类型**，把两者混用是编译期错误）、以及 `cgl_particles_view_frame()` 这个唯一的类型转换入口，共同构成"引擎不认识框架、绘制器搭桥"的边界。

### 15.6 `cgl_debris`：碎裂场景

场景职责：`cgl_debris_init()` 绑定世界 + 相机 + 位图 + 视口并构建第一轮；`cgl_debris_step()` 在**调用者已经步进物理之后**观察世界、推进循环、在残骸静止后重建；`cgl_debris_restart()` 立即重建。

**它从不步进物理。** `cgl_phys2d_step()` 是应用自己的调用——因为"谁推进世界"在一个项目中必须只有一个答案；一个替使用者步进物理的控件或场景助手会让"有 N 个东西各调用一次，世界就跑快 N 倍"重新成为可能。本模块只**观察**。

```c
typedef struct { int16_t x0, y0, x1, y1; } cgl_debris_rect_t;

typedef struct {
    int grid_w, grid_h;              /* 横向/纵向格数，> 0 */
    bool (*is_lit)(int i, int j);    /* 格 (i, j) 是否点亮；未点亮的格直接跳过 */
} cgl_debris_src_t;

typedef enum { CGL_DEBRIS_PHASE_SMASH = 0, CGL_DEBRIS_PHASE_SETTLE = 1 } cgl_debris_phase_t;

typedef struct {
    cgl_phys2d_t *world;         /* 刚体池；由调用者声明并步进 */
    cgl_iso2d_view_t *view;      /* 相机 + 深度排序器；NULL = 什么都不画（纯物理测试传它） */
    const cgl_debris_src_t *src; /* 位图（调用者的） */
    cgl_debris_rect_t frame;     /* 相机拟合进的视口 */
    void (*on_change)(void *user);  /* 模块唯一的向外调用："需要重绘"；可以为 NULL */
    void *on_change_user;
    uint16_t dot_count;   /* 上次构建放置的点数 */
    uint16_t ball_index;  /* 池中重球的索引 */
    uint16_t active;      /* 仍在仿真域内的点数 */
    uint8_t  phase;       /* cgl_debris_phase_t */
    uint8_t  style;       /* 当前相机风格 */
    uint16_t settle_ms;   /* SETTLE 阶段累计的毫秒 */
    uint32_t restarts;    /* 已完成轮数 */
} cgl_debris_t;
```

结构体中的每个指针都是**借用**的，必须比它活得久。位图是调用者的——用两个成员加一个回调，而不是包含一个位图头文件，这正是让模块保持为模块的原因。

| API | 语义 |
|---|---|
| `void cgl_debris_init(d, world, view, src, frame)` | `world` 与 `src` **必需**；`view` **可以为 `NULL`**（什么都不画，物理照跑）。`frame` 是下次相机拟合使用的视口，本调用会执行一次拟合 |
| `void cgl_debris_restart(d)` | 重建点阵并把重球放回起点，**然后重置深度排序器**（重建后的世界 `step` 归零，过期的排序戳记会让下一帧拿到旧顺序） |
| `void cgl_debris_step(d, step_ms)` | 一个物理步之后的收尾：观察世界、推进 SMASH/SETTLE、静止计时结束后重建。调用者**必须**已经调用过 `cgl_phys2d_step()`。`settle_ms` 由 `step_ms` 累加，因此 `CGL_DEBRIS_SETTLE_MS` 保持"毫秒"语义，不受时钟步长影响 |
| `void cgl_debris_set_style(d, style)` | 运行时切换相机风格（按当前 frame 重新拟合） |
| `bool cgl_debris_cell_world(d, i, j, *x, *y)` | 格 (i, j) 的世界坐标（Q12.4），与重建时使用的那一套完全一致。**为渲染测试而设**：把每个格的世界坐标用当前相机投回去并读像素，机器即可判定投影后点阵是否仍可辨认。越界时返回 false |
| `uint16_t cgl_debris_dot_count(d)` / `active_dots(d)` / `ball_index(d)` | 观测 |

绘制器：

```c
typedef struct {
    cgl_color_t floor;       /* 比背景亮一档 */
    cgl_color_t grid;        /* 地面网格线   */
    cgl_color_t shadow;      /* 比地面暗一档 */
    cgl_color_t dot;         /* 普通（点阵）刚体 */
    cgl_color_t ball;        /* 本场景的重球 */
    cgl_color_t ball_other;  /* 世界中的其它球体（用不同颜色画，使"是哪颗球撞散了点阵"始终可见） */
} cgl_debris_palette_t;

uint16_t cgl_debris_view_draw(const cgl_debris_t *d, cgl_canvas_t *c,
                              int16_t band_y0, int16_t band_y1,
                              const cgl_debris_palette_t *pal);
```

`cgl_debris_view_draw()` 绘制地面、网格以及落在本条带内的全部刚体，**按条带递增顺序每带调用一次**。`pal == NULL` 意味着"没有颜色"，即什么都不画（函数不发明默认值，忘记调色板的调用者得到空画面而不是意外结果）。返回实际绘制的刚体数。

地面属于模块而不是应用：碎屑会得到一像素的地面阴影，而在深色背景上阴影只有在有东西可落时才看得见。地面是让"这个点在空中"这句话可读的前提。

**一渲染器规则**：刚体按 `cgl_iso2d_sort()` 产生的**唯一**深度顺序绘制，远者先、近者后，后者覆盖前者。控件树按插入顺序绘制子控件，无法表达"这两个点应该在那两个点之间"，因此**一次 `cgl_debris_view_draw()` 调用必须画出世界的全部刚体**。若一个控件画点阵、另一个画球，球会永远盖住点阵，球飞到点阵之后时遮挡立即出错。

### 15.7 `cgl_bounce`：重力球

该模块存在的意义是消除四个反复出现的缺陷：`vy += g` 必须在积分**之前**（半隐式欧拉，稳定），放到之后（显式欧拉）会在每个弧顶获得高度；只反射速度不够——位置也必须夹回，否则球会"从它从未到过的地方弹起"，读作卡顿；世界不记得你的刚体（`cgl_phys2d_reset()` 只把 `count` 归零，不释放、不通知），因此本模块按**身份**（半径 + 球体标志）重新建立自己的刚体，而不是按索引；恢复系数有下限——参考场地每次弹跳损失 `(1 - e²)`，低于默认值太多会让球两三次之后粘在地面上。

调用形态：

```
cgl_bounce_init()        绑定世界与活动区域，抛出球
cgl_bounce_pre_step()    vy += g        —— 在 cgl_phys2d_step() 之前
cgl_bounce_post_step()   四面墙           —— 在 cgl_phys2d_step() 之后
cgl_bounce_restart()     立即回到出生点
```

两个半程必须成对且**每步恰好一次**：漏掉 `pre_step` 是漂浮的球，漏掉 `post_step` 是跑出区域、只在有人读位置时才被夹回来的球。它们分成两个入口而不是一个 `cgl_bounce_step()`，是因为唯一的那次 `cgl_phys2d_step()` 必须夹在中间。

```c
typedef struct { int16_t x0, y0, x1, y1; } cgl_bounce_rect_t;
#define CGL_BOUNCE_NO_INDEX 0xFFFFu   /* 球不在池中时 cgl_bounce_t::index 的取值 */

typedef struct {
    cgl_phys2d_t *world;
    uint16_t index;          /* 池中索引或 CGL_BOUNCE_NO_INDEX。**绝不要直接读取并使用它**：
                                它只在下一次 cgl_phys2d_reset() 之前有效；
                                每次使用前 cgl_bounce__ensure() 会重建刚体；显示请用 cgl_bounce_index() */
    uint16_t bounces;        /* 累计撞墙次数（HUD 读数，也是测试断言的对象） */
    uint16_t max_speed_q4;   /* 历史最大速度，Q12.4（仅供观测） */
    uint16_t area_rejected;  /* 因不可能的区域而被拒绝的次数 */
    uint8_t  has_area;       /* 1 = 有场地，0 = 没有（初始化时区域非法或未给） */
    int16_t left_q4, right_q4, top_q4, bot_q4;                  /* 活动区域，Q12.4 */
    int16_t start_x_q4, start_y_q4, start_vx_q4, start_vy_q4;   /* 出生参数 */
    void (*on_change)(void *user);   /* 模块唯一的向外调用："需要重绘"；可以为 NULL */
    void *on_change_user;
} cgl_bounce_t;
```

活动区域是"**球心可以占据的屏幕像素闭区间矩形**"——用球心范围而不是"球能装进去的盒子"，是因为两个夹取与两次反射比较的就是它，于是模块里没有任何地方需要给边界加/减半径，碰撞区域与绘制区域也不可能漂移。绘制范围是这个矩形每边向外扩 `CGL_BOUNCE_RADIUS_PX`。球心落在边界上算**在内**（墙是闭区间）。`has_area` 使"被拒绝"意味着**惰性**而不是"留在某个默认状态"：四个边界全为 0（原点处的一像素见方场地）是完全合法的区域，否则惰性球会把自己加进世界并在屏幕角落弹跳。

| API | 语义 |
|---|---|
| `bool cgl_bounce_init(b, world, area)` | 绑定并抛出球；出生点与速度由 `CGL_BOUNCE_SPAWN_*` 从区域推导，因此"左上方、向右抛出"在调用者把场地放到哪里都成立。返回 false 的条件：没有世界，或区域被**拒绝**（反向/空，或越出物理仿真域）。失败时不抛球，此后每次调用都是空操作，球保持**惰性**——继续调用安全，继续步进也安全 |
| `bool cgl_bounce_set_area(b, area)` | 移动**墙**而不动球：在新区域外的球会被下一次 `cgl_bounce_post_step()` 夹回；在里面的保持位置与速度。出生点**不**重算。区域被拒绝时返回 false，且**原区域继续生效** |
| `void cgl_bounce_set_spawn(b, x_px, y_px, vx_q4, vy_q4)` | 设置**下一次**抛出的起点与速度，不移动正在飞行的球。位置以像素给出，速度以 Q12.4 给出 |
| `void cgl_bounce_pre_step(b)` / `post_step(b)` | 重力 / 四面墙反射 + 恢复系数衰减 + 撞墙计数 + 速度观测 |
| `void cgl_bounce_restart(b)` | 从出生点重新抛出并清空计数器 |
| `bool cgl_bounce_position_px(b, *x, *y)` | 球心屏幕坐标，**总是被夹在活动区域内**。夹取正是这个函数的要点：一步是"先积分、后反射"，而反射紧接在 `cgl_phys2d_step()` 之后，因此**在这两个时刻之间**球完全可能越界。与其依赖调用者的读取顺序，不如在读取点强制不变量。它会自愈：若一次 `cgl_phys2d_reset()` 把球从池中抹掉，它会把球加回去。参数**不是 const** |
| `bool cgl_bounce_draw_position_px(const cgl_bounce_t *b, *x, *y)` | 给绘制器使用的 const 版本。唯一区别是它**不自愈**：绘制器不得向世界添加刚体（它在 `draw` 回调里运行，在那里加入的刚体会在没人计划的时刻进入池子）。球被抹掉且此后没有步进时返回 false |
| `uint16_t cgl_bounce_bounces(b)` / `bool cgl_bounce_area_px(b, *area)` / `uint16_t cgl_bounce_max_speed_q4(b)` / `cgl_bounce_index(b)` / `cgl_bounce_area_rejected(b)` | 观测。`area_px()` 把生效的区域换算回像素返回，使调用者可以绘制场地、在其中布局，或（如参考测试那样）断言球从未离开它，而不必重新推导算术并与之漂移 |

绘制器与独立控件：

```c
cgl_bounce_rect_t cgl_bounce_view_area(cgl_rect_t frame);   /* frame 每边内缩半径 */
uint16_t cgl_bounce_view_draw(const cgl_bounce_t *b, cgl_canvas_t *c,
                              int16_t band_y0, int16_t band_y1, cgl_color_t color);

typedef struct {
    cgl_widget_t base;      /* 必须是第一个成员 */
    cgl_bounce_t ball;      /* 引擎；ball.world 是调用者的，借用 */
    cgl_color_t color;
} cgl_bounce_widget_t;

bool cgl_bounce_widget_init(cgl_bounce_widget_t *w, const char *name, cgl_rect_t frame,
                            cgl_phys2d_t *world, cgl_color_t color);
void cgl_bounce_widget_set_color(cgl_bounce_widget_t *w, cgl_color_t color);
```

`cgl_bounce_view_draw()` 通过读取位置时用的同一个夹取来取球心，因此"一步把球积分到墙外"不可能画出游乐场之外的一个像素。它按**条带**裁剪（该效果只有一个元素，提前返回比任何逐图元测试都便宜），返回 1 表示画了、0 表示被裁掉或球不在池中——0/1 的返回值让测试可以断言"这条带画了球"而不必读像素。

**二选一的规则**（来自头文件）：**单独漂浮的球**用 `cgl_bounce_widget_t`（z 不是问题）；**在有序场景内**用 `cgl_bounce_view_draw()`（每个世界只有一个绘制者）。独立控件把引擎的 `on_change` 接到 `cgl_widget_invalidate()`，因此步进之后没有任何需要记住的东西；但它**不推进自己的物理**，调用者必须在中间驱动步进：

```c
cgl_bounce_pre_step(&ball.ball);   /* 1) vy += g            */
cgl_phys2d_step(&world);           /* 2) 唯一的一次积分      */
cgl_bounce_post_step(&ball.ball);  /* 3) 四面墙              */
```

### 15.8 构建、链接与关闭开关

**三种消费方式**

```bash
# A) 作为 CytGL 的一部分（CMake 目标）
cmake -B build -DCYTGL_BUILD_EXT=ON
# 然后在 CMake 里：target_link_libraries(my_app PRIVATE cytgl::ext)   # 会连带链接 cytgl::cytgl

# B) 独立构建：src/ext 本身就是一个工程，完全不需要框架
cmake -B build src/ext && cmake --build build      # -> libcytgl_ext.a
# 或：add_subdirectory(third_party/CytGL/src/ext)

# C) 作为两个普通源文件，完全不用构建系统
cc -std=c11 -O2 -Iinclude my_app.c src/ext/cgl_phys2d.c src/ext/cgl_iso2d.c -o my_app
```

**方式 B 的构建只包含框架无关的一半**（物理对、粒子引擎、发射器、碎裂场景、重力球与生成的表）。绘制器（`cgl_particles_view.c`、`cgl_emitter_view.c`、`cgl_debris_view.c`、`cgl_bounce_view.c`）包含 `<cytgl/cgl_canvas.h>`，因此只在框架目标存在于构建图中时才被加入目标——独立构建若试图编译它们会失败，这是承诺被遵守而不是限制。

`src/ext/CMakeLists.txt` 发布一个包含根（仓库的 `include/`），因此 `<ext/...>` 与 `<cytgl/...>` 在同一个 `-I` 下并列。安装规则把 `libcytgl_ext.a` 放进 `lib/`，把模块头文件放进 `<前缀>/include/ext/`（刻意**不在** `include/cytgl/` 内）。核心不生成 `find_package` 配置，模块同样不生成：通过 `add_subdirectory()` / `FetchContent()` 以 `cytgl::ext` 使用。

**关闭某个效果**（`CGL_CFG_PARTICLES` / `CGL_CFG_EMITTER` / `CGL_CFG_DEBRIS` / `CGL_CFG_BOUNCE`，默认均为 1）

不链接它们是不付代价的常规方式，且不需要宏：`libcytgl.a` 从不列出该模块，不引用它的构建在 Flash 与 RAM 上都是 0 字节。宏针对的是一个特定场景——**按目录收集源文件**的构建（本仓库的固件构建就是这样）无论有没有人调用都会编译 `src/ext/` 下的每个 `.c`：

```bash
cc -DCGL_CFG_PARTICLES=0 ... src/ext/cgl_particles.c src/ext/cgl_particles_view.c   # 两个都变成空
cc -DCGL_CFG_DEBRIS=0    ... src/ext/cgl_debris.c    src/ext/cgl_debris_view.c      # 同上
cc -DCGL_CFG_BOUNCE=0    ... src/ext/cgl_bounce.c    src/ext/cgl_bounce_view.c      # 同上
cc -DCGL_CFG_EMITTER=0   ... src/ext/cgl_emitter.c   src/ext/cgl_emitter_view.c     # 同上
```

要让 **RAM** 真的回来，应用侧必须配合：页面作为静态成员声明的存储，在引擎被编译掉之后依然存在。用 `CGL_PARTICLES_STORAGE_BYTES(n)` 给粒子池定量（或降低 `CGL_PARTICLES_MAX`），不想要某个页面就把它也从构建里去掉。

**这些宏是构建级的**：一个编译单元看到 0、另一个看到 1 的两个编译单元不能共享同一个 `cgl_particles_t`。把它们放进构建系统，而不是某个文件内部的局部定义。`CGL_PHYS2D_USER_STORAGE`、`CGL_PHYS2D_MAX_SPRINGS` 与 `CGL_PHYS2D_MAX_CAPSULES` 更是如此——三者都会**改变 `cgl_phys2d_t` 的内存布局**，同一个二进制里混用两种布局是未定义行为。两个池与那些效果开关有一点不同，值得记住：`0` 是它们的**默认值**，而且只有在这个取值下世界才完全不付代价（第 25.6 节与第 26.5 节）。

### 15.9 契约、保证与限制

**保证**

- **从不用堆。** 每个字节要么在调用者声明的结构里，要么在调用者的栈上。
- **没有可变全局状态。** 两个独立世界无法互相干扰；模块自身的 RAM 开销为 0。
- **无浮点、无 libm、无 64 位除法辅助函数。** 内核循环全是整数。
- **确定性。** 相同输入状态与相同步数给出逐位相同的输出：没有时间源、没有随机性（粒子用的是引擎内的 xorshift 状态）、不依赖调用者添加刚体的顺序。
- **深度排序是稳定全序。** 桶排序 O(n + buckets)，无比较、无递归，等深度元素保持输入顺序；`sorter.count` 就是场景中实际元素数，因此被剔除的刚体绘制代价为零。
- **相机拟合兑现承诺**（见 15.4）。
- **被拒绝的状态是惰性而非半活**：初始化失败后继续调用安全、继续步进安全。
- **链接面很小**：`cgl_phys2d_reset/add/step`、`cgl_iso2d_cam_set/cam_fit/project_rect/sorter_reset/sort/view_init` 九个函数，加上若干强制内联访问器。

**调用者的义务**

- **每个世界只有一个绘制者**（一渲染器规则，见 15.6）。
- **世界重建后必须重排**：`cgl_phys2d_reset()` 把 `step` 归零，因此重建后要调用 `cgl_iso2d_sorter_reset()`，否则首帧可能用旧顺序绘制。
- **位置变化必须换戳记**：`cgl_iso2d_sort()` 在 `src->stamp` 未变时是空操作；任何位置改变都必须伴随不同的戳记。粒子引擎更严格——**相机**变化就必须重排（旋转相机在没有任何粒子移动时也会改变画家顺序）。
- **排序表按场景定量**：`CGL_ISO2D_MAX_POINTS` 是不小于 `CGL_PHYS2D_MAX_BODIES` 的硬性闸门（由桥中的 `_Static_assert` 把守），也必须不小于真实元素数，否则多出的元素被静默忽略——表现为"某些精灵永远不出现"。
- **调用者存储必须比世界活得久**，且**一份存储只能属于一个世界**（两个世界共用一份存储会静默互相破坏）。
- **只有一处推进世界**：`cgl_phys2d_step()` 属于应用；碎裂场景只观察；重力球控件不推进自己的物理。
- **重力球的两个半程必须成对**，每步恰好一次，且唯一的那次 `cgl_phys2d_step()` 夹在中间。
- **不要缓存 `cgl_bounce_t::index`**，也不要直接对它采取行动。
- **条带协议**：每个条带绘制器必须按条带递增顺序每带调用一次；粒子绘制器要求排序已经用传入的相机做过。

**有意不做的（非目标）**

- **形状**：只有圆。没有方块、没有旋转、没有力矩（转动惯量无穷大）。
- **碰撞**：只在 XY 平面。`z` 是表现轴：从上方飞过的碎块仍会与它经过的东西碰撞，这正是隐喻读起来正确的原因。
- **手感**：平面内没有重力也没有摩擦，恢复系数为零；竖直轴有重力、起飞规则与落地恢复系数，都是可调项。因此"在平面内落下的球"不是引擎的职责——`cgl_bounce` 是补上它的那一层。
- **没有堆，也没有场景图**：排序在模块内解决，直到出现第二个无关的消费者要求框架级的深度键。
- **一份存储一个世界**，池索引类型是 `int16_t`（因此池最多 32767 个刚体，构建期把关）。
- **不负责计时**：模块没有时钟，`cgl_phys2d_step()` 一次就是一步。

### 15.10 完整示例

以下示例把模块作为整体使用：建世界、步进、拟合相机、深度排序、投影，并把全部刚体经**一次**绘制调用渲染进画布条带。

```c
#include <cytgl/cgl_types.h>
#include <cytgl/cgl_canvas.h>
#include <cytgl/cgl_widget.h>

#include <ext/cgl_phys2d.h>
#include <ext/cgl_iso2d.h>
#include <ext/cgl_iso2d_phys2d.h>
#include <ext/cgl_bounce.h>
#include <ext/cgl_bounce_view.h>
#include <ext/cgl_debris.h>
#include <ext/cgl_debris_view.h>

#define GRID_W 12
#define GRID_H 5

/* ---- 1. 位图：调用者提供 is_lit，模块不认识位图头文件 ---- */
static const char *const s_glyph[GRID_H] = {
    "...####.....", "..##..##....", ".##....##...", "..##..##....", "...####....."
};

static bool glyph_is_lit(int i, int j)
{
    if ((i < 0) || (i >= GRID_W) || (j < 0) || (j >= GRID_H)) { return false; }
    return s_glyph[j][i] == '#';
}

/* ---- 2. 场景状态：全部为静态存储 ---- */
typedef struct
{
    cgl_widget_t base;       /* 必须是第一个成员：本结构体就是一个控件 */
    cgl_phys2d_t world;      /* 默认容量下约 12.4 KB                   */
    cgl_iso2d_view_t view;   /* 相机 + 深度排序器，每个场景一份          */
    cgl_debris_t scene;      /* 借用 world + view + src                */
    cgl_debris_src_t src;
    cgl_debris_palette_t pal;
    cgl_bounce_t ball;       /* 同一个世界里的第二个刚体                 */
} demo_t;

static void demo_draw(cgl_widget_t *w, cgl_canvas_t *c)
{
    demo_t *d = (demo_t *)w;
    const int16_t band_y0 = c->origin_y;
    const int16_t band_y1 = (int16_t)(c->origin_y + c->height);

    /* 世界的唯一绘制者：地面、网格与**全部**刚体（含重力球，用 ball_other 配色）
       在一次调用里按同一深度顺序画出。绝不要用第二个控件再画一遍这个世界。 */
    (void)cgl_debris_view_draw(&d->scene, c, band_y0, band_y1, &d->pal);
}

static const cgl_widget_vt_t s_demo_vt = {
    .type = "demo", .draw = demo_draw, .update = NULL, .event = NULL
};

static void demo_init(demo_t *d, cgl_rect_t frame)
{
    cgl_widget_init(&d->base, &s_demo_vt, "smash", frame);

    d->src.grid_w = GRID_W;
    d->src.grid_h = GRID_H;
    d->src.is_lit = glyph_is_lit;

    d->pal.floor      = CGL_COLOR_DARK;
    d->pal.grid       = CGL_COLOR_DIM;
    d->pal.shadow     = CGL_COLOR_BLACK;
    d->pal.dot        = CGL_COLOR_CREAM;
    d->pal.ball       = CGL_COLOR_AMBER;
    d->pal.ball_other = CGL_COLOR_CYAN;

    /* 绑定 world + view + 位图 + 视口，按 CGL_DEBRIS_SCENE_STYLE 拟合相机，构建第一轮 */
    cgl_debris_init(&d->scene, &d->world, &d->view, &d->src,
                    cgl_debris_view_frame(frame));

    /* 同一个世界里的一个重力球；碎屑绘制器也会画它。
       cgl_bounce 在任何重建之后按身份重新建立自己的刚体。 */
    (void)cgl_bounce_init(&d->ball, &d->world, cgl_bounce_view_area(frame));
}

static void demo_step(demo_t *d, uint32_t step_ms)
{
    cgl_bounce_pre_step(&d->ball);        /* 1) vy += g        */
    cgl_phys2d_step(&d->world);           /* 2) 唯一的一次积分   */
    cgl_bounce_post_step(&d->ball);       /* 3) 四面墙          */
    cgl_debris_step(&d->scene, step_ms);  /* 观察并推进循环      */
}

/* ---- 3. 显式排序与投影（绘制器内部做的就是这件事） ---- */
static uint16_t demo_project(demo_t *d, int16_t *sx_out, int16_t *sy_out, uint16_t cap)
{
    uint16_t k, n;

    cgl_iso2d_sort_bodies(&d->view.sorter, &d->view.cam, &d->world);  /* 一步之内是带戳记的空操作 */
    n = (d->view.sorter.count < cap) ? d->view.sorter.count : cap;

    for (k = 0u; k < n; k++)                      /* 远 -> 近 */
    {
        const cgl_phys2d_body_t *b = &d->world.body[d->view.sorter.order[k]];
        int16_t sx, sy;
        cgl_iso2d_project(&d->view.cam, b->x, b->y, b->z, &sx, &sy);   /* 世界 Q12.4 -> 屏幕像素 */
        sx_out[k] = sx;
        sy_out[k] = sy;
    }
    return n;
}
```

要点复核：

- `cgl_debris_init()` 内部会执行一次相机拟合，因此首次排序之前不需要显式 `cgl_iso2d_cam_fit()`。
- `cgl_bounce_init()` 在 `cgl_debris_init()` **之后**调用，以免球被场景重建抹掉；此后的重建由 `cgl_bounce_post_step()` 的自愈恢复它。
- 每步顺序严格遵循重力球头文件规定的形态，`cgl_debris_step()` 是物理之后调用者的观察调用。
- 绘制路径遵守一渲染器规则：每条带恰好一次 `cgl_debris_view_draw()`，按条带递增顺序；同一个世界上**不**再调用 `cgl_bounce_view_draw()`。
- `demo_t.base` 是第一个成员，与 `cgl_bounce_widget_t` 记录的同一条规则一致。

---

## 16. 扩展配方

### 16.1 新增一个控件

参考实现有三个，回答三个不同的问题：

- **应用自己的控件**：只需满足 9.6 节的七条规则，完全不碰框架。最小的完整示例是 `cgl_panel.c`（约 30 行）与 `cgl_label.c`。
- **框架自己的控件**：`src/core/cgl_bar.c` 是范例——它需要 `cgl_anim`、可配置几何与自己的失败计数器，并且必须自带逐像素规格测试。`src/core/cgl_arc.c` 展示了更复杂的情形（自带光栅器 + 颜色表 + 仪表）。
- **要接收输入的控件**：`src/core/cgl_button.c`（21.3 节）是范例——两扇输入门（触摸按 frame 命中测试、含子树 offset；按键只在 focused 时响应）、"只在自己真的处理了的时候才消费事件"这条规则、"释放才动作"因此滑出即取消，以及用**推导**出来的禁用态而不是再加两个颜色字段。`src/core/cgl_slider.c` 在此之上加了拖拽，`src/core/cgl_toggle.c` 加了补间。

动手写新控件之前先看 22.4 节：滑条、开关和手势识别器都已经存在，而"开/关"与"两个限值之间的一个值"覆盖了新控件大多数时候真正的用途。

### 16.2 把一个"东西"整体做成半透明

**一行**，不需要改动控件：

```c
cgl_widget_set_alpha(&veil.base, 128u);   /* 0..255 */
```

| 想要的效果 | 用什么 | 代价 |
|---|---|---|
| 一整层纯色变暗/变亮（遮罩） | `cgl_canvas_fill_rect_blend_q8()` | **0 额外 RAM**，约 28 周期/像素 |
| **半透明文字 / 图标 / 面板** | `cgl_widget_set_alpha(&w.base, a)` | 每条带每层一份暂存区 |
| 一个容器加若干子控件作为整体半透明，且子控件之间互相重叠 | 同上（这正是它的强项：重叠处不会被混合两次） | 同上 |
| 只需要几个像素半透明、不需要"组"语义 | 自行逐行调用 `cgl_canvas_fill_rect_blend_q8()` | 0 额外 RAM，但 pan/clip/warp 要自己处理 |

三个陷阱：

1. **没有暂存区时 alpha 被忽略**（按不透明绘制）而不是报错。用 `cgl_widget_alpha_dropped()` 观察，正常应为 0。
2. **半透明层下面必须有东西**：本框架没有全屏帧缓冲，混合只能透出"同一条带遍历中更早绘制的像素"。它无法透出上一帧，也无法透出被 `CGL_WF_VISIBLE` 关闭的页面（那是导航器层面的问题，不是混合器的问题）。
3. **不要为了 alpha 清除 `CGL_WF_CLIP`**：那会把隔离区域从"自己的 frame"扩大到"整个裁剪窗口"——正确但更贵。若某个覆盖层必须伸出父控件 frame 又想要节省，请把它挂到更高的祖先之下。

### 16.3 新增一个页面

见 13.7。三次改动：一个 `*_attach()` 函数、`app_ui_t` 里一个对象成员、页面表里一行。要让用户能到达该页面，把它加入菜单的名称表与目标解析函数，并把菜单项数量加一。

### 16.4 新增/调整一个转场

- **让某个页面使用某种转场（最常见）**：在该页面自己的 `*_attach()` 中写 `cgl_page_set_trans_enter/leave()`，一个管进入、一个管离开。
- **改变"所有页面"的默认转场**：`cgl_page.c` 中按键于 PUSH/POP/REPLACE/RESET 的那个 `switch`（`nav__default_trans()`）。若应用层想对某一次导航强制类型，给 `cgl_page_nav_request()` 传一个具体 `CGL_TRANS_*`（只在页面未声明类型时生效）。
- **改变吸入口**：`cgl_page_nav_set_genie_target(nav, x, y)`。例如"吸进左下角的 Dock"是 `(24, 屏幕高度 + 6)`。
- **改变形状**：`CGL_CFG_GENIE_NARROW_Q8`（窄端宽度）以及 `warp__k()` 的三个因子。
- **变快/变慢，或只改某一类**：页面级用 `cgl_page_set_trans_enter/leave()` 的 `dur_ms`；类型级用 `cgl_page_nav_set_transition_duration(nav, trans, ms)`；全局用 `cgl_page_nav_set_duration(nav, ms)`。页面声明会覆盖类型表，因此"只让信息页更慢"和"让所有 COVER_UP 更慢"是两个不同的旋钮。
- **换节奏**：页面级用 `ease`，类型级用 `cgl_page_nav_set_transition_ease()`，全局用 `cgl_page_nav_set_ease()`。默认是"滑动 `OUT_CUBIC`，吸走 `IN_QUAD`，倒出 `OUT_CUBIC`"。
- **警告**：不要给 `GENIE_IN` / `GENIE_OUT` 配 `CGL_EASE_OUT_BACK`（见 12.2 末尾）。

### 16.5 新增一种输入设备（触摸 / 编码器 / 远程）

只需产生一个 `cgl_event_t` 并投递：可以在移植层的 `poll_input` 钩子里（每帧一次，带该帧的 `dt`——需要去抖的东西的正确位置），也可以在事件产生处调用 `cgl_port_post_event()`。触摸只需实现 `cgl_widget_hit_test()` 加 `CGL_EV_TOUCH_*` 分发（`cgl_page_nav_event()` 已经会转发它们）；编码器侧键投递 `CGL_EV_BACK`。

**只有一个生产者**时最省事：一处扫描全部输入、一处投递，并由 `poll_input` 每帧携带当帧 `dt` 驱动。

### 16.6 更换显示设备 / 更换总线

- **更换面板控制器**：实现一个 `cgl_display_drv_t`，然后替换移植描述符 `s_port` 中的 `display` 字段（应用层从不指名任何驱动）。
- **更换传输方式（并口 / 软件模拟 SPI / 仿真器）**：实现一条总线虚表（参考工程中的 `lcd_bus_t`），面板驱动一行不改。
- **在 PC 上验证**：实现一个把条带写入内存数组的驱动，即可逐像素断言真实框架代码，无需硬件。

### 16.7 更换字体

用第 18.6 节的生成工具从 TTF 生成字形表，填入一个 `cgl_font_t` 并把它传给控件；或直接手写一张符合 8.1 节布局的表。

---

## 17. 资源占用与裁剪

### 17.1 参考构建

参考构建是随附的示例应用，运行在 STM32G431CB（Cortex-M4 @ 170 MHz，128 KB Flash / 32 KB RAM）上，`-O2` 编译，效果开关全部打开：

| 项目 | 数值 | 占比 |
|---|---|---|
| Flash（`text` + `data`） | 62 192 B | 128 KB 的 47.5% |
| 其中静态数据（`.data` + `.bss`） | 30 856 B | 32 KB 的 94.2% |
| 栈预留（链接脚本中 `_Min_Stack_Size` = 0x540） | 1 344 B | 32 KB 的 4.1% |
| RAM 使用量（`data` + `bss` + 预留） | 32 200 B | 32 KB 的 98.3% |
| **剩余未分配** | 568 B | 32 KB 的 1.7% |

Flash 与静态数据是 `arm-none-eabi-gcc` 14.3 的实测值；栈预留取自链接脚本，因此后三行是"该实测值 + 当前实际生效的预留"。**物理可用栈 = 32 KB − 静态数据**，全效果开启时为 1 912 B（与"剩余未分配"不是同一个量：栈从 RAM 顶部向下生长，预留本身也是栈）。

**RAM 才是瓶颈，不是 Flash。** 关掉两个动画页面（碎裂与子弹时间）并因此让物理世界与粒子池无人引用之后，同一套源码约为 46.7 KB Flash / 16.0 KB RAM，可用栈从约 1.9 KB 升到约 18 KB。

库本身在两者中都只占一小部分；大部分是示例应用的物理世界（480 个刚体加碰撞网格）、表盘，以及配置启用的 5 KB 条带缓冲加 5 KB 不透明度暂存区。

帧率的上限由总线决定：42.5 MHz SPI 推送 320×172×2 字节 = 110 080 字节约需 20.7 ms，即约 48 fps 的推送上限；实际帧率还受 CPU 光栅化限制。半屏或部分条带重绘会相应提高有效帧率。

### 17.2 裁剪清单

| 旋钮 | 效果 |
|---|---|
| `CGL_CFG_ALPHA 0` | 完全移除不透明度暂存区：参考几何下**回收约 5 KB RAM**；`cgl_widget_set_alpha()` 退化为被计数的空操作 |
| `CGL_CFG_BAND_H` | 条带缓冲 RAM = `2 × W × BAND_H × 2`。减半省约 2.5 KB，代价是更多 SPI 开窗命令 |
| `CGL_CFG_LABEL_MAX_TEXT` | 每个标签 32 字节；示例有约 25 个标签，每减 8 字节省约 200 字节 |
| `CGL_CFG_PAGE_STACK_MAX` | 每项 4 字节 |
| `CGL_CFG_WATCH_TRAIL 0` | 移除表盘的彗尾状态（60 字节 + 累加器），以及每帧的彗尾损坏标记 |
| `CGL_CFG_WATCH_DIAL_LUT 0` | 移除 578 字节的默认盘面查找表，改为程序化着色（每像素约三倍 CPU，零 Flash） |
| `CGL_CFG_WATCH_GLASS 0` | 移除玻璃罩通道（纯 Flash，但每帧少一次整盘绘制） |
| `CGL_CFG_WATCH 0` | 连同表盘、日历与损坏模型一起移除（要求 `CGL_CFG_ARC` 同时为 0） |
| `CGL_CFG_ARC 0` | 移除整个径向工具箱（要求 `CGL_CFG_WATCH 0`） |
| `CGL_PHYS2D_MAX_BODIES` | 刚体池每个 16 字节加网格链表的 2 字节。示例场景需要 480 点 + 2 球，528 留了约 9% 余量。**不要降到 500 以下**：重力球会借用同一个世界再加一个刚体，容量不足时 `cgl_phys2d_add()` 开始返回 -1（表现为点阵静默缺格） |
| `CGL_PARTICLES_MAX` | 每个粒子 12 字节，示例为 500（6.0 KB）。用 `CGL_PARTICLES_STORAGE_BYTES(n)` 给存储定量 |
| `CGL_ISO2D_MAX_POINTS` / `CGL_ISO2D_DEPTH_BUCKETS` | 排序表每项 2 字节；桶每项 2 字节。注意 `MAX_POINTS` 必须不小于 `PHYS2D_MAX_BODIES`，且小于真实元素数会让多出的元素静默消失 |
| `-DCGL_CFG_PARTICLES=0` / `-DCGL_CFG_DEBRIS=0` / `-DCGL_CFG_BOUNCE=0` | 把对应效果的编译单元清空（用于按目录收集源文件的构建）。**RAM 要靠应用侧同时移除静态存储才能回来** |
| 应用侧效果开关 | 去掉整个页面及其拥有的存储。示例应用的 `APP_FX_SMASH` / `APP_FX_PARTICLES` 就属于这一类，且前者是回收物理世界的开关 |

### 17.3 估算方法

- **条带缓冲**：`2 × CGL_CFG_SCREEN_W × CGL_CFG_BAND_H × 2` 字节。
- **不透明度暂存**：`CGL_CFG_ALPHA_LEVELS × CGL_CFG_ALPHA_LEVEL_STRIDE × 2` 字节（也可直接读 `CGL_CFG_ALPHA_BYTES`）。
- **标签**：每个 `CGL_CFG_LABEL_MAX_TEXT` 字节。
- **物理世界**：`CGL_PHYS2D_MAX_BODIES × (sizeof(cgl_phys2d_body_t) + sizeof(int16_t)) + CGL_PHYS2D_GRID_CELLS × sizeof(int16_t)`，用 `CGL_PHYS2D_STORAGE_BYTES(n)` 可直接得到。
- **粒子云**：`CGL_PARTICLES_STORAGE_BYTES(n)`。
- **栈**：物理可用栈 = 32 KB − `.data` − `.bss`。**"剩余未分配"不等于"栈余量"**：链接脚本预留的 `._user_heap_stack` 是空地址空间，栈从 RAM 顶部向下生长进入其中，因此真正的安全性由"物理可用栈"与"静态最坏调用路径"之差决定。静态最坏路径的测法是把所有编译单元都加 `-fstack-usage -fcallgraph-info=su` 编译，然后取调用图中最长的一条路径之和（要计入 DMA 中断与 36 字节的异常帧）。链接脚本里的 `_Min_Stack_Size` 把"控件树变深"变成链接失败而不是运行时踩踏；控件树每深一层约 +136 字节。
- `arm-none-eabi-size` 会把 `._user_heap_stack` 折进 `.bss`，因此 `bss` 那一行**不等于**静态数据量。"RAM used"（`data + bss`）与"static data"（`.data + .bss`）是两个不同的量，差值就是栈预留。

**增量测量（"这次改动花了多少"）**

1. 用 `git worktree` 检出父提交，在**同一目录风格**下用同一个编译器与同一个链接脚本各构建一次，只比较 `size` 的**差值**。
2. 直接比较两个构建的绝对值会被编译开关误导：IDE 构建启用 `-fno-inline` / `-fno-omit-frame-pointer`，比纯 `-O2` 多约 1.5 KB 代码。
3. 想解释每一个字节的来去，做**符号级对账**：`arm-none-eabi-nm --print-size --size-sort --radix=d <elf>`，去掉地址列后排序逐项比对，谁增谁减一目了然。
4. `text` 段大小**依赖路径**（HAL 源码中嵌有 `__FILE__`），因此不要跨目录比较，也不要与历史快照混用。

**历史快照的处理**：早期测量点（例如"只链接框架时的 38.6 KB / 29.9 KB"）与当前数值属于不同配置，**不要混用**；需要引用时明确标注测量点。

---

## 18. 构建、测试与工具

### 18.1 CMake 选项与目标

| 选项 | 默认 | 作用 |
|---|---|---|
| `CYTGL_BUILD_TESTS` | `OFF` | 构建宿主（PC）回归测试并注册到 CTest |
| `CYTGL_BUILD_EXAMPLES` | `OFF` | 加入 `examples/` 子目录；其中的固件目标只在具备 ARM 工具链与项目设置的检出中存在，否则只是一个提示性的空目标 |
| `CYTGL_BUILD_EXT` | `OFF` | 构建可选扩展模块（`cytgl_ext` / `cytgl::ext`，`libcytgl_ext.a`） |
| `CYTGL_PORT_TEMPLATE` | `ON` | 把 `src/port/cgl_port_template.c` 作为语法检查编译进库 |

语言标准为 C11 且关闭编译器扩展（`CMAKE_C_EXTENSIONS OFF`）；未指定构建类型时默认 `Release`；库目标 `cytgl`（别名 `cytgl::cytgl`），公开的唯一使用要求是包含目录 `include/`；GCC/Clang 下启用 `-Wall -Wextra -Wpedantic -Wshadow -Wcast-align -Wstrict-prototypes -Wmissing-prototypes -Wundef -Wno-sign-conversion`，MSVC 下为 `/W4`。安装规则把 `libcytgl.a` 放进 `lib/`、`include/cytgl/` 放进 `include/`；不生成 `find_package` 配置，消费方式是 `add_subdirectory()` / `FetchContent()`。

`CMakePresets.json`（需要 CMake 3.21+）把"人们真正会用这个仓库做的四件事"命名下来，这样它们不必再被记成一组 `-D` 开关。预设只是上面那些 `CYTGL_*` 选项的组合——并不存在第二套构建系统——每个预设写进自己的 `build/<preset>/` 目录：

| 预设 | 配置 | 用途 |
|---|---|---|
| `minimal` | 全部 `OFF` | 只有 `libcytgl.a`；用来量 Flash 占用就是这一个 |
| `with-physics` | `CYTGL_BUILD_EXT=ON` | 核心 + 可选 2.5D 模块（`cytgl::ext`） |
| `with-all-ext` | 全部 `ON` | 所有可选件，含示例目标（它们是 `EXCLUDE_FROM_ALL`，因此配置阶段不需要 ARM 工具链） |
| `host-test` | `CYTGL_BUILD_TESTS=ON`、`CYTGL_BUILD_EXT=ON` | PC 回归套件——改了光栅化相关代码之后提交前该跑的就是它 |

```bash
cmake --list-presets
cmake --preset host-test && cmake --build --preset host-test && ctest --preset host-test
```

### 18.2 命令

```bash
# 构建库
cmake -B build/host
cmake --build build/host

# 在 PC 上构建并运行完整回归套件
cmake -B build/host -DCYTGL_BUILD_TESTS=ON -DCYTGL_BUILD_EXT=ON
cmake --build build/host
ctest --test-dir build/host --output-on-failure

# 只跑一个测试，或按名字筛选
ctest --test-dir build/host -R alpha_test --output-on-failure
ctest --test-dir build/host -R "alpha|page" --output-on-failure
ctest --test-dir build/host -E "render|bar" --output-on-failure

# 可选扩展模块：独立构建
cmake -B build/ext src/ext && cmake --build build/ext

# 交叉编译到 Cortex-M（直接使用 gcc；推荐用工程自带的构建系统）
arm-none-eabi-gcc -mcpu=cortex-m4 -mthumb -mfpu=fpv4-sp-d16 -mfloat-abi=hard \
    -std=c11 -O2 -ffunction-sections -fdata-sections -fno-common -Wall -Wextra \
    -Iinclude -c src/core/*.c src/render/*.c src/port/cgl_port.c
```

MSVC 为多配置生成器，需要传 `--config Release` 与 `ctest -C Release`。测试可执行文件就是普通的可执行文件，也可以直接运行；**快照写出使用相对路径**，因此直接运行时请把构建目录作为工作目录（CTest 已把每个测试的工作目录设为 `${CMAKE_BINARY_DIR}`）。

### 18.3 回归测试清单

测试编译并运行**真实的框架源码**，只把显示驱动替换为写入内存数组的模拟驱动——在 `Devices/st7789.c` 与 `src/render/cgl_display.c` 之间只有一个 `cgl_display_drv_t` 虚表，因此主机上的逐帧断言与目标板行为一致。

| 测试 | 验证内容 |
|---|---|
| `alpha_test` | 组不透明度的逐像素规格：重叠处不双重混合、跨 10 条带正确、还原后逐位一致、超出 `CGL_CFG_ALPHA_LEVELS` 的嵌套被计数 |
| `page_test` | 页面 + 时钟 + 补间 + 子树平移：定步执行、卡顿后不追补、按类型与按页面的转场表、Genie 变形几何（`p = 0` 恒等、逐行步长不超过 1、漏斗无空洞），以及第 28 章新增的**组合描述符**（描述符的运动 + 淡出 + 曲线 + 时长都生效、页面自己的声明仍然优先、越界的乱数据是被降级而不是被照做、`CGL_TRANS_FADE` 就是"没有运动的那个通道"）与**中途反向**（PUSH 期间的 BACK 会把补间重新瞄准并**撤销**这次导航：翻转瞬间几何连续、栈与生命周期都回到原样、`transitions` 不动而 `reversals` 动、POP 期间的 BACK 仍被拒绝、无关请求仍走"先跑完再提交"的老路） |
| `widget_test` | 截图无法裁决的规则：`CGL_CFG_WIDGET_MAX_CHILDREN` 被强制执行并计数、默认标志恰为 `VISIBLE\|CLIP`、命中测试遵守 `CGL_WF_CLIP`、变形子树不被命中 |
| `bar_test` | 条形控件逐像素：值到填充的映射、四舍五入、自清除绘制、边框与分段、损坏纪律、补间。写出 `build/bar_test.ppm` / `.bmp` |
| `gradient_test` | 颜色渐变：两端**精确**、走位单调（单调性断言在 4×4 块均值上——那是眼睛积分的尺度，也是有序抖动工作的尺度；逐像素只允许沉 1 级）、无除法的两色标路径与带除法的多色标路径一致到文档承诺的 1 个 LSB 以内、行指针快路径与逐像素 warp 路径都严格尊重 pan 与 clip、径向渐变真的是圆、退化宽度/半径不除以零、以及抖动的四条承诺——平色填充逐位不变、最长同色行不超过 4（关掉抖动时反过来断言色带确实回来了）、4×4 块均值回到精确颜色、以及垂直渐变的**行均值**不带任何随相位变化的锯齿（唯一躲得过所有逐像素与块断言的那一类缺陷；换成 Bayer 表在那里实测 72/256 级，本表 6）。写出 `build/gradient_test.ppm` / `.bmp` |
| `layout_test` | 一次性布局引擎：gap 算在条目之间而不算在最后一项之后、六种对齐组合、等分的行末齐平且槽位相差不超过 1 像素、网格与跨行列、溢出与拒绝被**计数**而不是被吸收。写出 `build/layout_test.ppm` / `.bmp` |
| `button_test` | 按钮：含圆角的整 frame 自清除、按下/释放是"状态"而不是"一帧"、"按下期间释放才产生点击"（滑出后松手不点击）、按键只到达获得焦点的按钮、禁用按钮忽略一切、setter 只在像素真的会变时才标记损坏。写出 `build/button_test.ppm` / `.bmp` |
| `slider_test` | 可拖拽滑条：值→像素→值的往返（画出滑柄、点它被画到的那个像素、拿回同一个值）、两端精确且两端都钳制、"`on_change` 响应用户而不是响应调用者自己的写入"、圆头描边不越出 frame、自清除，以及纵向/反向/禁用是同一个控件而不是三种特例。写出 `build/slider_test.ppm` / `.bmp` |
| `toggle_test` | 带动画开关：状态立刻翻转而像素随后跟上、同一个补间同时驱动旋钮与轨道、吸附与动画终点是同一批像素、"释放才动作且只在内部"、按键需要焦点、自清除含胶囊外的四个角。写出 `build/toggle_test.ppm` / `.bmp` |
| `icon_test` | 1 位图标，先查比特序：一张不对称的"L"掩码若被镜像或转置地读，会点亮 frame 的另一个角，所以逐像素断言哪些是墨、哪些不是；还有每行字节步长（12 px 宽的掩码跨两个字节）、自清除、三种缩放下墨量**恰好**为 `置位数 * scale^2`、三种对齐的精确边缘、比 frame 还宽的字形被钳到左边缘（且裁掉的部分不留痕）、禁用色恰好等于 `cgl_color_lerp_q8(fg, bg, 96)`、拒绝被计数、无副作用的 setter 不标记损坏，以及公开光栅器遵守 4x4 裁剪窗口。写出 `build/icon_test.ppm` / `.bmp` |
| `list_test` | 滚动列表——一个手势两个意思：视图算术精确且被钳制（`ceil` 的可见行数、`count - visible` 的滚动范围）、`cgl_list_select()` 只滚动**刚好**让该行可见的量、游标跟着手指**按下**走而回调在**抬起**时触发且只在行程不足半行时触发、抬到列表外就取消、33 px 的拖动正好走两行且不选中任何东西、拖过端部会钳制并随手指回来而恢复、任何按键事件都不被消费、`cgl_list_select()` 从不触发 `on_select` 而 `cgl_list_activate()` 总是触发、未聚焦游标与禁用配色恰好是框架自己的混合值、更短的条目集是把游标钳制而不是重置，而 NULL 数组被拒绝并计数、行的图标落在行的内缩位、滚动条滑块的几何在两端都精确。写出 `build/list_test.ppm` / `.bmp` |
| `showcase_test` | 四个演示页，在 `APP_FX_SHOWCASE=1` 下构建——整个套件里唯一打开这个开关的目标。它们由标准的"一个形状一次调用"契约创建；gallery 页的**按键模型**在这一轮被实测改写：按钮真的拿到了焦点（没有它，轻触落进控件树之后没有任何控件接它），而同一个轻触既把游标推进一行、又通过**框架自己的按键路径**（`cgl_widget_dispatch_event`）按下那个聚焦按钮——于是 `on_click` 真的跑了，两次轻触 = 开关开又关；repeat 与 600 ms 之后的释放都不动游标（它们到不了这一页），六次轻触绕列表一圈。整棵树真的画得出来（没有一个哨兵像素存活，强调色选中板与文字墨都在）；showcase 子菜单用它声明的**组合**转场打开一个演示（一次导航里同时 `SLIDE_LEFT` **与** `FADE_THROUGH`），而中途的 BACK 会把它反向，`transitions` 不动而 `reversals` 变成 1；并且**三个演示页都要用这一个按键走到**：反复"轻触打开 -> 返回"，游标靠 `on_resume` 逐次前移，依次打开 gallery、fx、rigid——这是"被压入的页面收不到 repeat"那条硬件事实的另一半；rigid 页的**胶囊围栏关得住**（600 步、十个刚体、一个都没跑掉），刚性连杆的长度在随后 600 步里从不漂移（断言的 Q24.8 平方半径误差上界）、刚发射的单摆扫过 56 px、三次按键到达时间缩放 0 而随后 200 步**连一个刚体一个单位都没动**、没有任何缩放被钳制；粒子页的**脚本手指**真的产出了 TAP、它真的走到了 `cgl_emitter_emit()`，且池从未溢出、没有描述符被拒 |
| `perf_probe` | **不是断言，是一台仪器**（`NOTEST`，不注册进 CTest）：用真实导航器把页面压进去，面板驱动只**数**像素不拷贝，于是每帧推出去的像素数就是总线的代价 `px × 16 / f_spi`（与宿主无关）；每个画笔再走一遍呈现器自己的循环（每个带一条 320×4 画布、裁到该带），于是"径向渐变 vs 线性渐变"能在**同一个矩形**上比；`CGL_WF_VISIBLE` 一次藏一棵子树再重测，于是"这一帧的 CPU 是谁花的"有答案。它印出三张表：页面（转场 + 稳态）、画笔、以及在 POP 默认的**吸入**（warp）转场下的同一批画笔——第 28.6 节的每个数字都出自这里。`showcase_test` 旁边那三个演示页只在它里面开 `APP_FX_SHOWCASE=1`。|
| `blur_test` | 软边与带内模糊，全部靠测量而不是看：羽化矩形与同尺寸的硬矩形**一样重**（以整行求和为度量，容差就是屏幕自身的颜色截断误差）、斜坡关于图形边界对称（半像素那个坑）、软圆盘的墨量是 `pi r^2` 且保持为圆、盒式模糊让常量场和自己的矩形**精确**不变、**不凭空造出通道**（红蓝棋盘必须保持绿通道为零——打包 RGB565 求平均就是在这里被抓到的）、带限制用整屏画布做对照实测（只在水平方向变化的细节差 0，只在垂直方向差 19/63，二维细节差 10），以及阴影控件在一条**只含光晕**的带里仍然被绘制。写出 `build/blur_test.ppm` / `.bmp` |
| `touch_test` | 手势识别器：slop 边界两侧的点按与拖拽、"滑动需要速度而不只是距离"（同样位移分别用 150 ms 与 2 s 完成）、四个方向、`LONG_PRESS` 在手指按住期间到达且只到达一次、从不调用 `tick()` 时的降级、32 位毫秒回绕、单指隔离、"按键不会被手势识别器消费"，以及导航辅助函数真的发出了导航请求 |
| `arc_test` | 径向图元与抗锯齿：全部 65536 个角度对比 libm、`isqrt` 对比 `sqrt`、圆/线/弧几何、条带一致性与 pan。写出 `build/arc_test.ppm` / `.bmp` |
| `watch_test` | `cgl_arc` 与 `cgl_watch` **作为模块**使用：默认配置就是一只可用的表、日历进位、角度约定、烘焙表与出货烘焙器一致、"增量损坏的一帧 == 全量重绘" |
| `logo_test` | 20 秒（1250 步）物理长跑：周期、点数、包围盒、无 `int16` 溢出、`z` 在范围内、重球把点撞飞 |
| `bounce_test` | 弹跳球与逐页定步，走真实的 `cgl_screen_frame(17 ms)` 路径：步数与控件数量无关、被覆盖后不追补、不穿墙 |
| `bullet_test` | 粒子引擎与页面：引擎存储与页面世界是同一段字节、正弦折叠/倒数表/定点乘法、绘制顺序随相机变化、时间真的停止 |
| `bullet_frames` | 帧转储：驱动真实的子弹时间页面走完一整轮 |
| `clock_frames` | 帧转储：表盘入场、若干时刻、分钟跳变、彗尾 |
| `clock_test` | 表盘页面实测：时基（含 32 位毫秒回绕）、跨午夜与闰年的日历、角度约定、入场组装、彗尾、数字滚动、被覆盖页面仍走时但收不到帧、无残影 |
| `clock_tick_test` | 同一页面在"机械跳动"秒针走法下的全部断言 |
| `clock_tick_frames` | 上述走法的同一组快照 |
| `cgl_iso2d_test` | 投影公式；深度键必须是 `x+y` 而不是 `y`；200 个刚体的排序是真排列且单调；每步只排一次；三种相机风格都留在视口内 |
| `ext_smoke_test` | 模块"作为模块"可用：只包含 `<ext/...>` 并链接 `cytgl_ext`；一步使刚体位移恰为速度×步数；同一步内重复排序被戳记短路 |
| `emitter_test` | 可编程发射器，全部靠测量而不是看：速率**精确**（含分数速率——256/256 走 100 步恰好 100 个，64/256 走 16 步恰好 4 个）、寿命精确且其渐变参数在最后一个存活步恰好到 **255**、沿轴发射的光束其另一轴速度**精确为零**（8 位正弦表给不出这个）、湍流在两个轴上都关于零对称、阻尼永不反号、反弹**把粒子留在它来的那一侧**（地板刻意摆成入射瞬间最近的面是远侧——正是"按最近面反弹"会把火星向下弹出地板的那种情形）、触发器每粒子只报一次而 `IGNORE` 会持续上报、粘住的粒子不再被测试、红→蓝渐变在中点的**绿通道精确为 0**（按打包字插值会得到 32）、十三个非法描述符被拒绝且不改变在用描述符、两个同种子的发射器走 30 步后逐位相同、绘制器遵守带余量并跳过全透明粒子。写出 `build/emitter_test.ppm` / `.bmp` |
| `cgl_bounce_test` | 重力球契约：`vy += g` 恰在积分**之前**、900 步内能量衰减、按身份自愈、非法场地得到惰性球、两个世界逐位独立 |
| `user_storage_test` | 调用者存储形态：`CGL_PHYS2D_STORAGE_BYTES(n)` 与结构体逐字节一致、超容量时 `add()` 返回 -1、被拒绝的存储使世界惰性。该测试**不能**链接 `cytgl_ext`（宏改变结构体布局） |
| `phys2d_time_test` | 世界自己的时钟，且在**默认**配置下：实时档的 `advance()` 与 `step()` 在 200 帧碰撞场景上逐字节相同；九种缩放下子步数恰为 `s*F/256` 且余数留在累加器里；缩放 200 的前五帧就是手写模式 `0,1,1,1,0`；冻结的世界与"从未步进过"逐字节相同且 `step` 戳记不动；位置严格跟随子步数；越界缩放被钳制并计数；重建后累加器为空且回到实时；在池被编译掉的构建里两个可选 API（约束与胶囊）都会拒绝并计数。链接 `cytgl_ext`，只包含 `<ext/...>` |
| `phys2d_spring_test` | 距离约束，在它**自己的**配置下（`-DCGL_PHYS2D_MAX_SPRINGS=8`）：惰性（`k = 0`）约束与没有约束逐字节相同；锚点端与双体端给出**完全相同的距离序列**（并断言峰值速度低于速度上限，因为该等价性只在上限之下成立）；软弹簧单调地拉近、无阻尼时越过静止长度、有阻尼时落在静止长度上；已满足的刚性连杆是逐字节的 no-op；一次位置求解就把 56 px 连杆落到 24 px；40 px 连杆在 400 步里半径保持在 2 px 内并真的绕了一圈（是摆，不是轨道）；连杆在它被求解的那一步里胜过碰撞；被剔除或重合的另一端会被跳过而不是除以零；即使 `k = 4000` 速度上限也成立；`k = 256` 在 500 步里不增长；同一个约束的两个世界逐字节相同。自己持有模块源码的一份拷贝（池是编译期布局开关） |
| `phys2d_capsule_test` | 静态胶囊（障碍），在它**自己的**配置下（`-DCGL_PHYS2D_MAX_CAPSULES=8`）：正对着线段中部冲过去的刚体恰好停在线外 `body.r + capsule.r` 处、法向速度**恰好为零**而切向速度**逐位不变**（无弹性且无摩擦，两者都是等式断言）；在墙上静置 200 步不会漂移一个单位；"最近特征"的三个分支靠**刚体最后停在哪里**分辨（靠近端点时沿线段轴向被推开、在中部时沿垂线、而恰好沿线段滑动的刚体速度完全不变）；`P1 == P0` 的胶囊与同半径的**运动学圆**在 60 步里**逐字节相同**（正是这条断言迫使墙体冲量按接触求解器自己的冲量式写，而不是用代数等价的那种写法）；没有任何刚体能碰到的胶囊让仿真**一个字节都不变**；运动学刚体直接穿墙；四段胶囊围成的封闭盒子把十二个刚体关住 600 步，且"**任何**一步结束时都没有刚体在墙里"是每步都查的；校验是拒绝加计数（半径为负、半径过大、端点越界、池满）。自己持有模块源码的一份拷贝（池是编译期布局开关） |
| `ext_example` | 扩展模块的完整调用序列（9 个刚体、20 步、一次相机拟合、深度排序、绘制到 96×48 字符屏幕），并向 stdout 打印 ASCII 图 |
| `render_test` | 真实场景的逐像素断言：投影后徽标仍可辨认、`COVER_UP` 的新旧页面区域、`GENIE_OUT/IN` 的漏斗轮廓、RESET/栈/暂停。写出 `frame00..frame25` 的 `.ppm` 与 `.bmp` |

**警告不是失败**：只有编译或运行的非零退出码算 FAIL。运行完整套件时若未打开 `CYTGL_BUILD_EXT`，扩展模块的测试不会被注册（构建系统会打印明确的跳过提示）。

**不在表中的一项**：`anim_frames`（见 18.6 节）由同一套件构建，但**刻意不注册到 CTest**。它是录制器而不是断言：跑一次就会为每个场景写出几百帧 PPM，那是动图的输入，不该出现在"通过/失败"式套件里。

### 18.4 快照与检查

渲染类测试会写出可直接打开的图像。写出接口只有两个函数：

```c
void img_dump_ppm(const char *path_fmt, int index, const uint16_t *buf, int width, int height);
void img_dump_bmp(const char *path_fmt, int index, const uint16_t *buf, int width, int height);
```

输入为 **RGB565 行优先**缓冲。PPM 为 `P6` 二进制格式；BMP 为 24 位未压缩、自下而上、BGR、行按 4 字节对齐，宽度超过 1024 时拒绝写出。RGB565 到 8 位通道按高位对齐扩展，因此导出的图像比面板的真实精度略亮——用于检查布局与动画足够。

检查方式：

- `.bmp` 可双击打开（画图、照片查看器）；
- `.ppm`（P6）用 GIMP、IrfanView 或相应的编辑器扩展打开；
- 终端/CI 环境使用 `tools/ppm_view.ps1` 把 PPM 降采样成**字符画**（亮度阶梯 `' .:-=+*#%@'`，亮度取 `0.299R + 0.587G + 0.114B`）：

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File tools/ppm_view.ps1
powershell -NoProfile -ExecutionPolicy Bypass -File tools/ppm_view.ps1 -File build/frame02.ppm
powershell -NoProfile -ExecutionPolicy Bypass -File tools/ppm_view.ps1 -Threshold 200   # 只显示亮点（单像素点阵）
powershell -NoProfile -ExecutionPolicy Bypass -File tools/ppm_view.ps1 -Sample 3 -Width 200
```

参数：`-File`（留空则扫描 `<仓库>/build` 下的全部 `frame*.ppm`）、`-Sample`（每字符对应几个像素，默认 2）、`-Width`（最大字符宽度，默认 170）、`-Threshold`（0..255；大于 0 时只显示块内**最亮**像素达到阈值的块，使单像素点不会被平均掉）。注意 CTest 运行的快照落在 `<构建目录>/build/`，与脚本默认扫描的 `<仓库>/build` 不同，需要 `-File` 指定或先复制。

### 18.5 在硬件上观测

显示设备、场景与导航器是移植层文件内静态变量 `s_board` 的成员；页面及其世界在应用的文件内静态变量 `s_app` 中。调试器可以直接按名字找到两者。

| 观测点 | 含义 |
|---|---|
| `s_board.ctx.screen.clock.now_ms` / `frame` / `dt_ms` | 单调时间 / 帧号 / 本帧 dt（已钳位到 100 ms） |
| `...clock.steps` | 本帧的逻辑步数（正常为 1，卡顿时为 2..4） |
| `...clock.step_total` | 累计逻辑步（不因换页清零） |
| `...clock.accum_ms` | 定步累加器余数（正常 0..15） |
| `...clock.fps` | 最近统计窗口的帧率（前 500 ms 为 0） |
| `s_board.ctx.display.frame_id` / `bands` | 已推送的帧数 / 累计条带数（**整屏一次是 43 条带**） |
| `s_board.ctx.screen.q_dropped` | 因队列满而丢弃的输入事件数（非零 = 事件过于密集） |
| `s_board.nav.depth` / `trans.active` / `trans.trans` | 栈深度 / 转场是否进行中 / 当前转场类型 |
| `s_board.nav.warp.progress_q8` | 变形进度（0 = 原样，256 = 吸成一点） |
| `s_board.nav.transitions` / `req_dropped` | 已完成转场数 / 被拒绝的导航请求数 |
| 页面的 `steps` / `frames` / `paused` | 该页收到的逻辑步数 / 帧数 / 是否被覆盖 |
| 各计数器的读取函数 | `cgl_screen_fps()`、`cgl_screen_dropped_events()`、`cgl_page_nav_depth/transitions/dropped()`、`cgl_widget_alpha_dropped()`、`cgl_widget_children_dropped()`、`cgl_bar_range_rejected()`、`cgl_button_clicks()`、`cgl_gradient_stops_dropped()`、`cgl_layout_overflow()`、`cgl_layout_rejected()`、`cgl_arc_range_rejected()`、`cgl_bounce_bounces()`、`cgl_bounce_area_rejected()`、`cgl_debris_dot_count()`、`cgl_debris_active_dots()`、`cgl_particles_active()`、`cgl_particles_max_active()`、`cgl_particles_tick()`、`cgl_watch_frames()`、`cgl_emitter_rejected()`、`cgl_blur_rejected()`、`cgl_blur_band_clipped()`、`cgl_phys2d_spring_rejected()`、`cgl_phys2d_time_clamped()`、`cgl_phys2d_capsule_rejected()`、`cgl_icon_rejected()`、`cgl_list_rejected()`、`cgl_page_nav_reversals()` |

### 18.6 资源生成工具

**字形表**（TTF → `cgl_font_data.c`）

```bash
python tools/mkfont.py --sizes 8x16 12x24 --threshold 45 \
    --out src/core/cgl_font_data.c --license-out licenses/LICENSE_DEJAVU.txt
python tools/mkfont.py --dry-run          # 只预览，不写文件
```

参数：`--sizes`（`宽x高` 列表，默认 `8x16 12x24`）、`--font`（输入 TTF，缺省自动查找 DejaVu Sans Mono）、`--threshold`（覆盖率百分比，越低笔画越粗，默认 45）、`--out`（默认 `src/core/cgl_font_data.c`）、`--license-out`（默认 `licenses/LICENSE_DEJAVU.txt`）、`--dry-run`。默认值已经指向本仓库中的真实位置，因此上面两条参数可以省略，写出来只是为了明确写入目标。生成 95 个 ASCII 字形（`0x20..0x7E`），4 倍超采样后盒式降采样，位序为 **bit0 = 最左像素**；写完后会重新读回并校验尺寸、字节数与置位数，不一致时以退出码 1 结束。

**点阵徽标**（文字或图片 → 点阵头文件）

```bash
python tools/mklogo.py --text "CytStudio" --font tools/DelaGothicOne-Regular.ttf \
    --size 160 --tracking 2 --align left --dot-threshold 40 --pad-x 12 --out App/logo_bitmap.h
python tools/mklogo.py --image logo.png --invert
python tools/mklogo.py --text "SMASH" --dry-run
```

输出 `logo_bitmap.h`，包含 `LOGO_GRID_W`、`LOGO_GRID_H`、`LOGO_ROW_BYTES`、`LOGO_DOT_COUNT`、`logo_bitmap[]` 与 `logo_bitmap_get()`。位序为 **MSB 优先**，与 `cgl_font_data.c` **相反**，不要混用。工具会读取固件源码中的约束（面板尺寸、`CGL_PHYS2D_MAX_BODIES` 等），超出预算时按 0.94 的步长收缩网格，并做读回校验。

**粒子表**（生成正弦表与倒数表）

```bash
python tools/mkparticletables.py --out include/ext/cgl_particles_tables.h \
                                --src src/ext/cgl_particles_tables.c
```

`--out` 必须显式给出；`--src` 缺省按镜像树推导（`include/ext/x.h` → `src/ext/x.c`）。生成 `cgl_particles__sin_q8[64]` 与 `cgl_particles__recip[384]`（合计 578 字节 Flash），两者都做范围检查。

**表盘默认表**（C 程序，生成后手工粘贴）

```bash
cc -std=c11 -DCGL_CFG_WATCH_DIAL_LUT=0 -Iinclude tools/mkwatchlut.c \
   src/core/cgl_arc.c src/core/cgl_watch.c src/core/cgl_math.c \
   src/core/cgl_canvas.c src/core/cgl_widget.c src/core/cgl_anim.c \
   src/core/cgl_font.c src/core/cgl_font_data.c \
   -o build/mkwatchlut && build/mkwatchlut
```

无参数，向 stdout 打印 `cgl_watch_face_lut_default[CGL_ARC_FACE_LUT_N]` 与 `cgl_watch_well_lut_default[CGL_ARC_RING_LUT_N]` 两个数组，粘贴覆盖 `src/core/cgl_watch_dial.c` 中的对应数组即可。`-DCGL_CFG_WATCH_DIAL_LUT=0` 是必需的（否则默认配置会指向正在生成的这两个数组）。它只是框架自身 `cgl_arc_surface_bake()` 的一层包装，`watch_test` 在运行时用同一个烘焙器逐项复核，因此"表与生成器漂移"不可能发生。

**动图 GIF**（逐帧录制 → 一个 GIF）

18.4 节的快照是那些"关键帧"：每个里程碑一张图并配一句说明；GIF 恰好相反——它要的是中间那些帧，而且要节奏均匀。`tests/anim_frames.c` 负责录制这些帧：它按固件节拍（`CGL_CFG_CLOCK_STEP_MS` = 16 ms）驱动同一套真实页面、跑在同一块模拟面板上，每帧写一个 PPM，并额外写一份 `scene.txt` 清单（帧数、每帧延时、章节标记）。

```powershell
tools/make_gifs.ps1                                    # 构建 + 录制 + 编码全部场景
tools/make_gifs.ps1 -Scenes clock,bullet -Scale 2      # 只录两个场景，用 NEAREST 放大 2 倍
tools/make_gifs.ps1 -Scenes trans -KeepFrames          # 编码后保留 PPM 帧

build/host/anim_frames.exe bullet build/host/gifs/bullet      # 直接录一个场景
python tools/ppm2gif.py build/host/gifs/bullet -o bullet.gif  # 一个帧目录 -> 一个 GIF
```

`anim_frames` 接收"场景名 + 输出目录"：`menu`（滑动选择条，由真实的 `CGL_EV_KEY_UP` 事件驱动）、`trans`（转场陈列：S_IN/S_OUT、GENIE_IN/OUT、COVER_UP）、`clock`（入场揭示与走动的秒针）、`flip`（翻页时钟：六张卡片同翻、逐秒翻一位、`:09→:10` 与短按整屏翻页）、`smash`（徽标被砸碎的一整轮）、`bullet`（子弹时间：撞击、冻结斜坡、环绕）、`overlay`（信息页作为半透明覆盖层）。它由测试套件构建，但**不注册到 CTest**：它是录制器，每个场景几百帧，不能让一次 `ctest` 变成几十 MB 的图片转储；`tools/make_gifs.ps1` 同样因此在编码后删除帧目录（`-KeepFrames` 可保留）。

一个场景要么逐帧录制（`stride 1`），要么隔帧录制（`stride 2`，观感 30 fps）；两段素材之间的空档用"跑帧但不录制"跳过——于是一个帧目录拼出来的是若干段连续镜头加硬切，而不是变速拉伸，切点位置就写在清单的章节标记里。`tools/ppm2gif.py` 是唯一依赖第三方库（Pillow）的部分，也是唯一知道 GIF 存在的部分：延时默认取自 `scene.txt`（`--delay-cs` 可覆盖），调色板由抽样帧生成**全局共用**一张（逐帧调色板在两百帧的 GIF 上开销比像素本身还大），并依赖 Pillow 的帧间差分优化——这也意味着完全相同的连续帧会合并成一张更长延时的帧，而总播放时长不变。它可以指向任意帧目录，所以 `render_test` 的快照也能变成动画：

```powershell
python tools/ppm2gif.py build/host/build -o transitions.gif --pattern "frame*.ppm" --delay-cs 8
```

常用参数：`--colors`（默认 128）、`--dither none|fs|ordered`（默认 `none`；在表盘上实测平均通道误差为 0.45/255 对 0.59/255，而抖动要多花约 25% 体积，因此只有在大面积渐变出现明显色带时才需要开启）、`--scale`（整数 NEAREST 放大）、`--every`/`--start`/`--end`、`--loop`、`--list-chapters`。

### 18.7 构建系统陷阱

1. **包含路径规则**：不要同时把 `src/core` 与 `include/` 加入全局包含路径（公共头与私有头同名）。框架源码以纯文件名包含自己的头文件，因此只需 `include/` 一个根，它同时服务 `<cytgl/...>` 与 `<ext/...>`。也不要单独加 `-I include/ext` 或 `-I include/cytgl`。
2. **按目录收集源文件是非递归的，移动文件会静默失败**。以目录列表驱动的构建（IDE 工程文件、固件构建脚本）中，一个 `.c` 若移出已列出的目录，构建**完全没有错误**，只是链接不再看到它。必须一起修改的入口有：顶层 `CMakeLists.txt`、IDE 工程文件的源路径与包含路径、固件构建脚本、`tests/CMakeLists.txt`、徽标生成工具。头文件同理（模块源码通过 `<ext/...>` 依赖 `include/ext/`）。**检测手段是逐字节的 `size` 对比，而不是"构建成功"**。
3. **必须跨编译单元一致的宏**：`CGL_CFG_PARTICLES` / `CGL_CFG_EMITTER` / `CGL_CFG_DEBRIS` / `CGL_CFG_BOUNCE`、`CGL_PHYS2D_USER_STORAGE`（改变结构体布局）、`CGL_CFG_ALPHA*`、`CGL_CFG_SCREEN_W/H`。把它们放进构建系统，而不是某个文件里的局部定义。
4. **编译期断言**：`cytgl_config.h` 校验不透明度层数与预算、表盘与径向工具箱的依赖关系；`cgl_phys2d.h` 校验参考几何锚点；`cgl_iso2d.h` 与桥校验排序表容量；粒子与重力球各自校验尺寸与参数（例如恢复系数超过 256 会 `#error`）。这些断言的作用是把"参数被设成不可能的值"变成一句构建错误，而不是"效果看起来有点怪"。
5. **数值一致性**：`CGL_PHYS2D_MAX_BODIES` 与 `CGL_ISO2D_MAX_POINTS` 必须匹配；`CGL_CFG_SCREEN_W/H` 必须与面板驱动的几何表、`cgl_screen_init()` 的校验以及位图生成工具一致；`CGL_CFG_CLOCK_STEP_MS` 决定物理速度；字号与条高会影响页面布局与徽标视口推导。
6. `text` 段大小**依赖路径**（HAL 源码里嵌有 `__FILE__`），因此跨目录比较固件体积没有意义，只能在同一目录内比较不同配置。

### 18.8 固件构建、烧录与调试

**参考固件的构建设置**

| 项目 | 取值 |
|---|---|
| 编译器 | `arm-none-eabi-gcc` 14.3（Arm GNU Toolchain，硬浮点，`-mcpu=cortex-m4 -mfpu=fpv4-sp-d16`） |
| 优化 | `-O2` |
| 警告 | `-Wall -Wextra -Wpedantic -Wcast-align`，目标是 **0 错误 / 0 警告** |
| 其他 | `-std=c11`、`-fno-common`、`-fno-strict-aliasing`、`-ffunction-sections`、`-fdata-sections` |
| 宏 | `USE_HAL_DRIVER`、`STM32G431xx` |
| 产物 | `build/CytGL_Demo.elf` / `.bin` / `.hex` / `.srec` / `.map` |

源文件与包含路径都是**目录列表**：生成代码（`Core/Startup`、`Core/Src`、HAL 驱动源码）、本工程目录与 `BSP`、两个示例共用的 `../common/{App,BSP,Devices}`，以及框架的 `src/core`、`src/render`、`src/port` 与可选模块的 `src/ext`。包含路径中只有一个 `include/` 根，它同时服务 `<cytgl/...>` 与 `<ext/...>`。`tests/` 与 `tools/` **不参与固件构建**，它们是宿主侧资源。

**三种构建模式**

| 模式 | 作用 |
|---|---|
| `translate` | 单文件语法检查，最快；改一行代码后的第一道门 |
| `build` | 增量构建 |
| `rebuild` | 全量构建；改动包含路径、宏或链接脚本之后使用 |

命令行等价形式：

```bash
arm-none-eabi-gcc ... -c <每个源文件>              # 文件清单来自工程的源路径设置
arm-none-eabi-gcc ... -T <链接脚本> -o build/CytGL_Demo.elf
arm-none-eabi-size build/CytGL_Demo.elf            # 查看 Flash / RAM 占用
```

**烧录与调试流程**

```
1. 构建                          -> 产出 build/CytGL_Demo.elf
2. 通过 SWD 烧写 .elf            -> flash
3. 连接调试会话（复位并停在入口）  -> attach / start session
4. 运行                          -> run
```

典型调试配置项（以参考工程为例）：调试接口 `SWD`，调试驱动 `DAPLink`（J-Link 亦可），速率 40000 kHz，启动时运行到 `main`，并加载芯片的 SVD 文件以获得外设寄存器视图。

**在硬件上定位问题**时，先在可疑位置下断点看四个数：`frame_id` 是否在增长（总线是否真的在推送）、`bands` 的增量是否为 43（整屏）、`dt_ms` 是否被钳位、`steps` 是否为 1（大于 1 说明本帧发生了卡顿并补步）。第 18.5 节列出了完整的观测点清单。

---

## 19. 完整示例：一个可运行的应用骨架

本节给出一个"从零到可用"的完整骨架：板级端口 + 页面 + 菜单 + 主循环。它省略了芯片外设的初始化细节（那些属于 CubeMX 生成的代码），其余部分可以直接照抄。

### 19.1 板级端口（`cgl_port.c`）

```c
#include "cgl_port.h"                 /* 本板工程自己的头文件；**不要**与本框架的 cgl_port.h 同名头文件冲突 */
#include <cytgl/cytgl.h>
#include <cytgl/cgl_port.h>

/* ---- 1. 面板驱动：实现 cgl_display_drv_t ---- */
static int  panel__init(void *ctx);
static void panel__set_window(void *ctx, uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1);
static void panel__write_pixels(void *ctx, const cgl_color_t *px, uint32_t count);
static void panel__wait_idle(void *ctx);
static void panel__set_backlight(void *ctx, uint8_t percent);

static const cgl_display_drv_t s_panel_drv = {
    .name = "my-panel",
    .init = panel__init,
    .set_window = panel__set_window,
    .write_pixels = panel__write_pixels,   /* 必须异步：启动传输后立即返回 */
    .wait_idle = panel__wait_idle,         /* 阻塞到传输完成，然后释放 CS   */
    .set_backlight = panel__set_backlight, /* 可以为 NULL                  */
    .width = CGL_CFG_SCREEN_W,             /* 必须与编译期配置一致           */
    .height = CGL_CFG_SCREEN_H,
};

/* ---- 2. 时钟：单调毫秒 ---- */
static uint32_t port__tick_ms(void) { return (uint32_t)HAL_GetTick(); }

/* ---- 3. 输入：扫描按键并只投递事件 ---- */
static void port__poll_input(void *user, uint32_t dt_ms);

/* ---- 4. 上电钩子：引脚、总线时钟、背光 PWM ---- */
static int port__board_init(void *user) { board_lcd_init(); return 0; }

static const cgl_port_t s_port = {
    .name = "my-board",
    .display = &s_panel_drv,
    .display_ctx = &g_panel,
    .tick_ms = port__tick_ms,
    .poll_input = port__poll_input,
    .input_ctx = NULL,
    .board_init = port__board_init,
    .board_ctx = NULL,
};

/* ---- 5. 板级对外接口 ---- */
static cgl_port_ctx_t s_ctx;
static cgl_page_nav_t s_nav;

int cgl_port_board_init(void)
{
    /* 应用自己持有导航器：页面必须注册到一个已知的导航器上 */
    cgl_page_nav_init(&s_nav, "pages",
                      cgl_rect_wh(0, 0, CGL_CFG_SCREEN_W, CGL_CFG_SCREEN_H));

    if (cgl_port_bind(&s_port, &s_ctx, &s_nav) != 0) { return -1; }
    board_key_init();
    return 0;
}

void cgl_port_board_frame(void) { (void)cgl_port_frame(&s_ctx); }

cgl_display_t *cgl_port_board_display(void) { return cgl_port_display(&s_ctx); }
cgl_screen_t *cgl_port_board_screen(void) { return cgl_port_screen(&s_ctx); }
cgl_page_nav_t *cgl_port_board_nav(void) { return &s_nav; }
uint32_t cgl_port_board_tick_ms(void) { return port__tick_ms(); }
bool cgl_port_board_post_event(const cgl_event_t *ev) { return cgl_port_post_event(&s_ctx, ev); }
void cgl_port_board_set_backlight(uint8_t percent) { cgl_port_set_backlight(&s_ctx, percent); }
```

**绝对不要**把 `cgl_port_ctx_t` 里的 `display` / `screen` 拷贝出来：那会复制约 5 KB 的条带缓冲并制造第二个损坏汇。始终通过 `cgl_port_display()` / `cgl_port_screen()` 取用。

工程自己的 `cgl_port.h` **必须使用自己的包含保护宏**（例如 `CGL_BOARD_PORT_H`），不要用 `CGL_PORT_H`——后者属于框架，若同名会使 `<cytgl/cgl_port.h>` 展开为空，`cgl_port_t` / `cgl_port_ctx_t` 随之消失。

### 19.2 输入：一次长按变成两个事件

```c
static void port__poll_input(void *user, uint32_t dt_ms)
{
    (void)user;
    board_key_event_t k = board_key_poll(dt_ms);   /* 去抖与长按计时用传入的 dt */
    cgl_event_t ev = { 0 };

    if (k == BOARD_KEY_NONE) { return; }

    ev.key = 0u;
    ev.hold_ms = board_key_hold_ms();

    switch (k)
    {
    case BOARD_KEY_DOWN:   ev.kind = (uint8_t)CGL_EV_KEY_DOWN;   break;
    case BOARD_KEY_REPEAT: ev.kind = (uint8_t)CGL_EV_KEY_REPEAT; break;
    case BOARD_KEY_UP:     ev.kind = (uint8_t)CGL_EV_KEY_UP;     break;
    case BOARD_KEY_LONG:
    default:               ev.kind = (uint8_t)CGL_EV_KEY_LONG;   break;
    }
    (void)cgl_port_post_event(&s_ctx, &ev);

    /* 长按再补一个"返回"：消费 KEY_LONG 的页面把它当作确认，
       不消费的页面让随后的 BACK 到达导航器并弹栈 */
    if (k == BOARD_KEY_LONG)
    {
        ev.kind = (uint8_t)CGL_EV_BACK;
        (void)cgl_port_post_event(&s_ctx, &ev);
    }
}
```

按键状态机完全由传入的 `dt_ms` 驱动（参考实现使用"时长"而非采样计数）：原始电平需稳定 `BOARD_KEY_DEBOUNCE_MS`（20 ms）才被采信；按住时累计时长，达到 `BOARD_KEY_LONG_MS`（600 ms）发出一次长按，此后每 `BOARD_KEY_REPEAT_MS`（200 ms）发出一次重复。因此短按要等到 `UP` 才被判定。

### 19.3 页面与页面表

```c
/* ---------- 页面存储：全部静态；页面持有自己的控件 ---------- */
typedef struct
{
    cgl_page_t  base;
    cgl_panel_t root;
    cgl_label_t title;
    cgl_label_t hint;
} app_page_home_t;

/* 第二个页面同构：首成员为 cgl_page_t，其余为本页控件 */
typedef struct
{
    cgl_page_t  base;
    cgl_panel_t root;
    cgl_label_t text;
} app_page_second_t;

typedef struct
{
    app_page_home_t   home;
    app_page_second_t second;
} app_storage_t;

static app_storage_t  s_app;
static cgl_page_ctx_t s_ctx;

/* ---------- 一个页面 ---------- */
static void home__create(cgl_page_t *page)
{
    app_page_home_t *p = (app_page_home_t *)page;
    const cgl_page_ctx_t *ctx = cgl_page_ctx(page);

    (void)ctx;

    cgl_panel_init(&p->root, "home.root",
                   cgl_rect_wh(0, 0, CGL_CFG_SCREEN_W, CGL_CFG_SCREEN_H),
                   CGL_CFG_BG_COLOR, CGL_CFG_BG_COLOR);
    (void)cgl_widget_add_child(&p->root.base, &p->title.base);   /* 顺序即绘制顺序 */
    (void)cgl_widget_add_child(&p->root.base, &p->hint.base);

    cgl_page_set_root(page, &p->root.base);
}

static void home__attach(cgl_page_t *page, const cgl_page_ctx_t *ctx)
{
    app_page_home_t *p = (app_page_home_t *)page;

    cgl_page_init(page, &s_home_vt, "home", (void *)ctx);

    cgl_label_init(&p->title, "home.title", cgl_rect(16, 20, 260, 44),
                   &cgl_font_12x24, "CytGL", CGL_CFG_FG_COLOR, CGL_CFG_BG_COLOR, false);
    cgl_label_init(&p->hint, "home.hint", cgl_rect(16, 60, 300, 76),
                   &cgl_font_8x16, "long press: next", CGL_CFG_ACCENT_COLOR,
                   CGL_CFG_BG_COLOR, false);
}

static bool home__event(cgl_page_t *page, const cgl_event_t *ev)
{
    app_page_home_t *p = (app_page_home_t *)page;

    if (ev->kind == (uint8_t)CGL_EV_KEY_LONG)
    {
        /* 只登记请求；真正生效在帧边界的 cgl_page_nav_frame() 中 */
        (void)cgl_page_nav_request(p->base.nav, CGL_NAV_PUSH,
                                   (cgl_page_t *)&s_app.second, CGL_TRANS_AUTO, NULL);
        return true;
    }
    return false;   /* BACK 交给导航器处理 */
}

static const cgl_page_vt_t s_home_vt = {
    .type = "home",
    .on_create = home__create,
    .on_event = home__event,
};
```

```c
/* ---------- 页面表：新增页面 = 一行 ---------- */
static const cgl_page_desc_t s_pages[] = {
    { "home",   (cgl_page_t *)&s_app.home,   home__attach   },
    { "second", (cgl_page_t *)&s_app.second, second__attach },
};

int app_init(void)
{
    cgl_screen_t *screen;

    if (cgl_port_board_init() != 0) { return -1; }

    screen = cgl_port_board_screen();
    s_ctx.screen = screen;
    s_ctx.nav = cgl_port_board_nav();
    s_ctx.app = NULL;                 /* 页面互链表（如有） */

    (void)cgl_page_register(s_pages,
                            (uint8_t)(sizeof(s_pages) / sizeof(s_pages[0])), &s_ctx);

    /* 首页：RESET 没有转场，因此首帧就是稳定的主界面 */
    (void)cgl_page_nav_reset(cgl_port_board_nav(), (cgl_page_t *)&s_app.home);

    (void)cgl_port_board_frame();     /* 一帧：提交 RESET 并画满整屏 */
    cgl_port_board_set_backlight(100u);
    return 0;
}

void app_run(void)
{
    uint32_t last = cgl_port_board_tick_ms();

    for (;;)
    {
        uint32_t now = cgl_port_board_tick_ms();

        if (now == last) { continue; }     /* 每毫秒推进一帧 */
        last = now;
        cgl_port_board_frame();
    }
}
```

`app_run()` 只做节拍控制：它不计算 dt、不做钳位（卡顿保护是时钟的职责，因为时钟还要保护定步累加器），也不包含任何 HAL 头文件——它向**端口**要时间。

### 19.4 上电顺序

移植层与框架的上电顺序只有一条正确路线：

1. 芯片与外设初始化（时钟、引脚、SPI、DMA、可选 PWM），由生成代码提供；
2. `app_init()` → `cgl_port_board_init()`：
   a. 用整屏矩形初始化导航器（应用自持导航器时）；
   b. `cgl_port_bind()` → 依次执行 `board_init` 钩子、绑定显示驱动（几何不符即失败）、创建场景并安装损坏汇；
   c. 复位按键状态机；
3. `cgl_page_register()` 按表创建页面（此时不压栈，也不运行 `on_create`）；
4. `cgl_page_nav_reset()` 安装首页（这一步运行第一次 `on_create`）；
5. **推进一帧**，让 RESET 与首屏绘制生效；
6. 打开背光——放在这一步可以避免用户看到复位与初始化序列。

### 19.5 页面导航的常见形态

- **导航只能由事件触发**：没有空闲定时器、没有脚本。页面在自己的 `on_event` 中登记请求，用 `CGL_TRANS_AUTO` 把转场交给目标页面自己声明。
- **菜单页**通常维护一个名称表与一个目标解析函数，把索引映射到页面指针；目标从 `ctx->app`（互链表）解析，因此"本构建没有该页面"是合法状态（菜单项显示但什么也不做）。
- **返回** 不需要每个页面实现：`CGL_EV_BACK` 在栈深度大于 1 时由导航器直接弹栈。需要"长按返回"的板子只需在移植层把长按翻译成一对 `KEY_LONG` + `BACK`。
- **覆盖层**（半透明卡片、信息页）两步都要做：`cgl_page_set_show_below(page, true)` 加 `cgl_widget_set_alpha(&root.base, a)`。

---

## 20. 故障排查速查表

### 20.1 显示与移植

| 现象 | 可能原因 |
|---|---|
| `cgl_port_bind()` 立即失败 | 驱动报告的 `width/height` 与 `CGL_CFG_SCREEN_W/H` 不一致；或 `board_init` / 驱动 `init` 返回非零；或导航器区域不是整屏 |
| 图像整体固定偏移 | 面板可见区位于更大的 GRAM 内，需要在 `set_window` 中补偏移 |
| 图像撕裂、有移动的水平接缝 | `write_pixels` 实际是同步的，或 CS 释放过早 |
| 颜色错误/通道互换 | 字节序：RGB565 是本机序，检查是否做了多余的字节交换，以及 `COLMOD` 是否为 16 位 |
| 颜色反相 | IPS 面板通常需要 `INVON` |
| 全屏单色（通常是背景色） | 损坏区为空：没有控件调用 `cgl_widget_invalidate()`。调用 `cgl_screen_redraw_all()` |
| 只画了顶部若干行 | 几何不一致：驱动按竖向报告而配置为横向（或相反） |
| 帧率约为总线能力的一半 | `write_pixels` 同步执行，CPU 与总线不再重叠 |
| 缺少约一条带，或图像跳动 | 交给 `write_pixels` 的缓冲在 `wait_idle()` 之前被复用：DMA 未真正结束 |
| 首帧卡住、`frame_id` 停在 1 | SPI 的 DMA 请求/通道配置错误 |
| 随机横向条纹 | 某次推送的条带没有被完整重绘（推给面板的条带必须是完整的） |
| 背光不亮 | 初始背光等级、`set_backlight` 是否为 `NULL`、或 PWM 通道未启动 |
| 按键需要按特别久 | 20 ms 去抖 + 600 ms 长按；短按要等到 `UP` 才判定 |
| 编译期 `_Static_assert` 报 `CGL_CFG_ALPHA_BUDGET` | 分组不透明度所需 RAM 超过预算：降低 `CGL_CFG_ALPHA_LEVELS` / `CGL_CFG_BAND_H`，或有意提高预算 |
| 链接失败并提示某个 `cgl_arc_*` / `cgl_watch_*` 符号缺失 | `CGL_CFG_WATCH=1` 而 `CGL_CFG_ARC=0`（正常应被断言拦下）；或源码列表漏掉了 `src/core/cgl_arc.c` / `cgl_watch.c` / `cgl_watch_dial.c` |

### 20.2 绘制

| 现象 | 可能原因 |
|---|---|
| 文字乱码 | 字形位序读反：框架要求 bit0 = 最左像素，而点阵徽标头文件是 MSB 优先，两者相反 |
| 在平移的子树里矩形跟着动、文字不动 | 使用了 `cgl_canvas_row()` 的快速路径却忘记自行加 `pan` |
| 半透明没有生效 | 没有暂存区（`CGL_CFG_ALPHA=0`）或嵌套层数用尽。查 `cgl_widget_alpha_dropped()` |
| 半透明层透出的是背景而不是下面的页面 | 覆盖层没有 `cgl_page_set_show_below(page, true)` |
| 半透明区域不刷新，残留旧内容 | 该控件清除了 `CGL_WF_CLIP` 并画到 frame 之外，改 alpha 后需要自行再标记一次损坏 |
| 某个控件没显示 | 父控件子数达到 `CGL_CFG_WIDGET_MAX_CHILDREN`，`cgl_widget_add_child()` 返回了 false。查 `cgl_widget_children_dropped()` |
| 残留上一帧内容 | 控件没有填满自己的 frame（框架不清背景） |
| 抗锯齿边缘有硬边或"没有完全覆盖的像素" | 1 像素宽的抗锯齿笔画不存在完全覆盖的像素；需要看起来实心时用 2 像素索取 |
| 笔画两端超出盒子 | 圆头端帽使笔画在两端各多出 `thickness / 2` 像素，需要自行缩短几何 |

### 20.3 页面、转场与时间

| 现象 | 可能原因 |
|---|---|
| 页面切换后画面缺一块 | 控件树在 `cgl_page_nav_frame()` 之外被改动 |
| Genie 吸入时页面只剩上半截 | 剔除用了源 frame 而不是 `cgl_canvas_map_rect()` 的保守包围盒 |
| 漏斗轮廓之外有零散像素 | 裁剪必须落在源空间（`src_clip`） |
| 变形首帧有抖动 | 取整方式错误：行向下取整、列四舍五入 |
| 吸入转场只有几帧/极慢 | 自行逐行扫描的绘制器没有把行走范围绑定到条带的原像（用 `cgl_canvas_src_window()`） |
| 转场期间按键无效 | 输入被锁定，事件被保留到转场结束后投递，并未丢失 |
| 同一帧多次导航只生效一次 | 这是设计：同帧请求只有最后一次生效 |
| 被覆盖的页面仍在步进 | 检查它是否真的是栈顶；只有 `cgl_page_nav_top()` 会收到 `on_step` |
| 返回后物理突然跳几百步 | 出现了追补：确认世界只在一处被步进，且时钟没有被绕过 |
| 页面切换完全没有动画 | 调用者显式传了 `CGL_TRANS_NONE`（它会覆盖页面声明），或该类型的时长为 0 |
| 页面上声明的转场没有生效 | `dur_ms` 为 0 表示"未声明"；要表达瞬间切换必须声明 `trans = CGL_TRANS_NONE` |
| 给吸入配了 `OUT_BACK` 后画面镜像 | `OUT_BACK` 会让进度超过 256，而 Genie 走几何变形路径；滑动类才能用它 |
| 表盘不走时 | 表盘的虚表 `update` 为 `NULL`，页面必须在 `on_frame` 中调用 `cgl_watch_frame(face, clk)` |
| 表盘被覆盖后时间停了 | 不应发生：时间来自 `clk->now_ms`。若确实停了，检查页面是否仍在栈顶（不在栈顶时收不到 `on_frame`） |
| `set_time()` 之后指针没有立刻变化 | 时间设置被暂存，在下一次 `cgl_watch_frame()` 开头生效 |

### 20.4 扩展模块

| 现象 | 可能原因 |
|---|---|
| 徽标模糊/糊成一片 | `CGL_DEBRIS_DOT_PX` 大于投影后的最小点距（相机风格与点径必须成对调整） |
| 点阵碎裂后消失 | `CGL_DEBRIS_DOT_R_Q4` 大于 `CGL_DEBRIS_STEP_Q4 / 2` |
| 伪 3D 无法辨认 | 相机风格与点径不匹配（`ISO_UNIFORM` 下最小点距约 2.16 像素） |
| 球穿过点阵 | 粗筛网格与世界尺寸被改动而未重新推导一致性闸门 |
| 刚体静默缺失 | 池容量不足：`cgl_phys2d_add()` 返回 -1。或 `CGL_ISO2D_MAX_POINTS` 小于真实元素数 |
| 首帧遮挡顺序错误 | 世界重建后没有调用 `cgl_iso2d_sorter_reset()` |
| 位置变了但绘制顺序没变 | 位置变化没有换戳记（`cgl_iso2d_sort()` 在戳记未变时是空操作） |
| 球会盖住它背后的东西 | 有序场景里出现了第二个绘制者：一次 `cgl_debris_view_draw()` 必须画出世界的全部刚体 |
| 粒子飞向屏幕外 | 相机过宽：`CGL_PARTICLES_CAM_EXTENT_Q8` 的上下闸门；或相机推拉振幅过大让深度钳位吃掉远端 |
| 粒子出现"环绕飞回" | 世界坐标超出 Q8.8 的 ±128 像素窗口 |
| `cgl_particles_init()` 返回 `NULL` | 存储小于 `CGL_PARTICLES_STORAGE_BYTES(CGL_PARTICLES_MAX)`，或对齐不足 4 字节 |
| 球粘在地上不再弹 | `CGL_BOUNCE_RESTITUTION_Q8` 过低（每次弹跳损失 `1 - e²`） |
| 球在角落抖动 | 恢复系数大于 256，每次弹跳都在加能量 |
| 球在弧顶越来越高 | `vy += g` 加在了积分之后（应为半隐式欧拉） |
| 球的绘制位置与碰撞位置不一致 | 球被 `cgl_phys2d_reset()` 抹掉后由自愈重建；绘制必须使用不自愈的 const 版本 `cgl_bounce_draw_position_px()` |
| 只链接了模块却没有效果 | 只链接不引用是零开销；要让效果出现必须真正调用它，并注意引擎与页面的存储是否真的一致 |

### 20.5 构建与测试

| 现象 | 可能原因 |
|---|---|
| 编译报 `cgl_screen.h` 之类的符号歧义 | 同时把 `src/core` 与 `include/` 加进了全局包含路径。只保留 `include/` |
| `<cytgl/cgl_port.h>` 展开为空、`cgl_port_t` 未定义 | 工程自己的 `cgl_port.h` 使用了 `CGL_PORT_H` 作为包含保护宏 |
| 移动源文件后固件"构建成功"但行为变了 | 按目录收集源文件的构建是非递归的；移动文件不会报错。用逐字节的 `size` 对比检测 |
| 多个编译单元对某个结构体布局理解不一致 | `CGL_PHYS2D_USER_STORAGE` / `CGL_CFG_PARTICLES` 等构建级宏在不同单元取值不同 |
| CTest 一个测试都没跑 | 多配置生成器（MSVC）需要 `--config` 与 `ctest -C` |
| 找不到快照文件 | 快照写在 `<构建目录>/build/`，而字符画脚本默认扫描 `<仓库>/build`。用 `-File` 指定或复制 |
| 改了字库但界面没变 | 生成的文件不是构建实际编译的那一份：确认 `mkfont.py` 的 `--out` 指向 `src/core/cgl_font_data.c`（默认即是），并确认构建真的重新编译了该文件 |

---

## 21. 颜色渐变、一次性布局与按钮

这三个模块是一起出现的，因为它们是一条链：**渐变**让一个矩形看起来像一个"面"，**布局**决定这些矩形摆在哪里，**按钮**是第一个同时需要前两者、并且接收输入的控件。三者都是"页面可以完全不用"的可选件，且都不改变带渲染器、控件树或事件模型中的任何东西。

### 21.1 颜色渐变 `cgl_gradient`

渐变是一个**画布图元**（函数名是 `cgl_canvas_*`），像 `cgl_arc` 一样自成翻译单元：它往 `cgl_canvas_t` 里画，不知道控件的存在，因此 pan / warp / clip / `src_clip` 全部由常规坐标路径处理，没有任何特例。

两种描述方式，一个描述符结构：

```c
/* 最常见的情况：两个颜色，一次调用。 */
cgl_canvas_fill_rect_gradient(c, r, colour_a, colour_b, CGL_GRAD_H);   /* 或 CGL_GRAD_V */

/* 其他一切：建一张表（最多 CGL_CFG_GRADIENT_STOPS = 4 项）。 */
cgl_gradient_init(&g, CGL_GRAD_V);
cgl_gradient_add_stop(&g,   0u, CGL_RGB565(255, 255,  64));
cgl_gradient_add_stop(&g,  96u, CGL_RGB565(255, 128,   0));
cgl_gradient_add_stop(&g, 192u, CGL_RGB565(176,  32,   0));
cgl_gradient_add_stop(&g, 256u, CGL_RGB565( 24,   8,   8));
cgl_canvas_fill_rect_gradient_stops(c, r, &g);
```

位置是 Q8：0 是近端、256 是远端。`cgl_gradient_at()` 可以在任意位置采样；采样就是采样——第一个色标之下与最后一个色标之上都是**保持**而不是外推，因此调用者不可能走出自己表的范围。

径向渐变用同一个描述符，参数换成"距离 ÷ 半径"：两色用 `cgl_canvas_disc_gradient()`，多色标用 `cgl_canvas_disc_gradient_stops()`（经典"受光球体"就是一个两色径向渐变）。

有六件事决定开销，选方向之前值得先知道：

| | 垂直（`CGL_GRAD_V`） | 水平（`CGL_GRAD_H`） |
|---|---|---|
| 工作量 | **每行**一个颜色 | **每像素**一个颜色 |
| 路径 | 每行一次 `cgl_canvas_hline()` | 行指针；有 warp 时退回 `cgl_canvas_pixel()` |
| 分数 | `cgl_math_frac_q8()`，精确 | Q24 增量累加器，每个矩形一次除法 |
| warp | 免费正确 | 退回逐像素通道 |

累加器是最有意思的一处。`cgl_math_frac_q8()` 精确，但要九次迭代；逐像素跑它，代价会比像素本身还高。所以水平走位每个矩形只算一步 Q24 步长，然后做加法：

```
step_q24 = (2^24 + span/2) / span          span = width - 1
t        = (acc + 2^15) >> 16              acc += step_q24
```

两端仍然精确，漂移上界是 `span / 2^17` 个 Q8 单位——对本框架面向的面板宽度而言远小于 1 个 LSB。由此带来的结论是被写下来而不是被藏起来的：**同样两个颜色的水平渐变与垂直渐变，在同一分数处可能相差 1 个 LSB/通道**，这与 `cgl_color_lerp_q8()` 本身截断带来的量级相同。

还有一条从 `cgl_canvas_fill_rect()` 继承的规则：这些是**填充**，不是混合。它们覆盖写入，并且覆盖该形状的每一个像素，因为框架从不替控件画背景。

#### 色带与有序抖动

RGB565 每个通道只有 32/64/32 级。一条只跨越其中少数几级的渐变——暗色背景是最常见的情形——画出来不是渐变，而是一摞平色带：演示页的天空（150 行的三色标垂直渐变）只有 **18** 种颜色，其中一种覆盖了**连续 18 行**。这就是肉眼看到的横向条纹，而且它不是算术 bug：每一行的答案都对，只是答案不够多。

修法是把 `cgl_color_lerp_q8()` 截断时丢掉的**亚 LSB 余量**花掉。每个通道保留为"1/256 级"的分子，截断前先加一个来自 4×4 阈值表的阈值（以**屏幕像素**为索引），于是落在两级之间的值就变成这两级的一处混合，而不是其中一级。两条性质使它既便宜又安全：

- **已经落在某一级上的值完全不受影响**（阈值最多伸进下一级 255/256），因此平色填充、渐变两端以及所有单色形状逐位不变——抖动开着也不会把纯色撒成斑点；
- 阈值是（屏幕 x, 屏幕 y）的**纯函数**，不带任何状态。这是带渲染器唯一能用的形状：一条带只有 `CGL_CFG_BAND_H` 行、控件树每条带重绘一次，任何把余量从一行传到下一行的方案（误差扩散）都依赖带渲染器没有的状态，同一行会因落在哪条带里而抖动得不一样。

**表的排布不是随便挑的，这一条是后来才补上的。** 垂直渐变的每一行是同一个颜色，所以一行的四个 x 相位就是表的**一整行**，"这一行的平均亮度"因此恰好等于 `sum(表的一行) / 4`。经典 4×4 Bayer 矩阵**列**平衡、**行**不平衡（四行之和是 352 / 608 / 416 / 672，均值 88 / 152 / 104 / 168 对理想值 128），于是垂直渐变的行均值被叠上一条**周期 4 的锯齿，峰峰值 ±0.16 级**——正是"看起来还有一点条纹"的来源，而且它躲得过这份文件里所有别的断言：每一行在自己的尺度上都对，4×4 块均值精确，也没有任何像素偏离它自己那一行超过一级。水平渐变看不到它，因为水平方向每列读的是表的一**列**，而 Bayer 的列全都等于 512。

表因此是一块 **4 阶全完美魔方**：每行、每列、两条对角线、**每个 2×2 子块**之和都相等。2×2 那一项不能省——若想让各行均值相等而给每行同一套阈值，表里就只能装下 16 个阈值中的 4 个，行均值会退化成每级 4 个 1/4 级台阶，等于用一条真实的平色带换掉锯齿（实测：那种"每行同一多重集"的构造连 16 个阈值的置换都凑不出来）。加上 2×2 平衡才既保住局部密度均匀、又让两个轴的行列均值相等；它甚至比 Bayer 更强，因为 Bayer 的 2×2 子块之和在 416…608 之间摆动，这张表完全不变。

代价：**16 B flash**（`static const` 矩阵，`CGL_CFG_GRADIENT_DITHER = 0` 时连同读它的代码一起消失）、**0 B RAM**，每像素一次查表加三次加法。实测整机：H563（showcase 页开着，渐变真正进固件）**+660 B flash**；G431（`APP_FX_SHOWCASE = 0`，渐变模块整体被 `--gc-sections` 回收）**0 B**。换成魔方与 Bayer 体积**完全一样**——同样的 16 个阈值（`8 + 16k`，阶梯不变，所以"已经落在某一级上的值不受影响"照旧），只是换了位置。

这两条性质不是只写在注释里，而是有断言守着的：`tests/gradient_host_test.c` 第 10 节把同一条渐变画两遍——一遍按整屏一条带，一遍按 43 条 `CGL_CFG_BAND_H` 行带（绑定方式与 `cgl_display_present()` 逐项一致：指向带首行的缓冲、带首行的**屏幕行号**、带矩形作裁剪），要求两幅图**逐字节相同**。这里有一条容易骗过人的边界值得记下：**4×4 矩阵的高恰好等于 `CGL_CFG_BAND_H`**，而带内行号与屏幕行号在一个带高为 4 的倍数的带里恒等模 4，所以"相位误绑带内行号"这类 bug 在出厂几何下**正好不可见**；抓住它的是同一节点里那条**带高 1 行**的绑定——它不是播放器会用到的形状，而是同一条性质的极端。另有一条同尺度的边界：抖动的强制项加在**移位之前**，所以一个像素相对它所在行的截断值最多上移一级、永不下一级（分子最大 `63*256`，加阈值 248 仍不足 `64*256`，因此不需要 clamp，也不可能出现杂色噪点或色相翻转）。

写在这个渐变之上时有两件事值得先知道：抖动填充的像素**不等于** `cgl_gradient_at()` 在该位置的返回值（差至多一级，4×4 邻域平均回来才是它）——断言请写在邻域上或带 1 级容差；以及 `cgl_gradient_at()` 本身永不抖动（它没有坐标），需要自己逐像素画的自定义控件若想要抖动，走的是光栅器而不是采样函数。

第 11 节补的是**表本身的排布**：同一条演示天空渐变，64 px 宽（16 个整周期）、172 行（43 个整周期）铺开，对每行取 64 个像素的**行均值**，用**弦**去趋势（`v[i] - v[0] - i*(v[n-1]-v[0])/(n-1)`，乘 `n-1` 保持整数）后按 `y & 3` 折叠，测各相位均值的峰峰值。整条流程不用一个浮点。实测：**本表 6（0.023 级）**、**Bayer 72（0.281 级）**、关抖动 39——所以界取 **24**，比发布值宽 4 倍、比它要抓的那个值小 3 倍。关抖动时断言反过来写（那时的相位依赖**就是**量化本身，即"未抖动渐变本就是一摞平色带"的另一面），两种配置都必须过。

### 21.2 一次性布局 `cgl_layout`

每个控件都由绝对 `cgl_rect_t` 定位，这是有意的：带渲染器没有布局阶段。代价是**总得有人**算出这些矩形，而在这个模块出现之前，那个人是每个页面自己——同一套"加上间距、维护一个游标"的算术被复制进每一个控件超过两个的页面里。

它不是一个约束求解器，也不是第二套几何模型。没有 measure 阶段、没有脏标记传播、没有逐帧工作：布局函数读取 box 和控件**当前的**尺寸，用 `cgl_widget_set_frame()` 写入 frame，然后返回。绘制、事件、剔除、命中测试一概不变，控件也分辨不出自己的 frame 是页面写的还是这个模块写的。

在 `on_create()`（或"每次进入都要重排"的页面的 `on_frame()`）里调用，**一次**。逐帧调用既没意义又很贵，因为 `cgl_widget_set_frame()` 会把旧矩形和新矩形都标记为损坏。

```c
cgl_widget_t *row[3] = { &a.base, &b.base, &c.base };

/* 打包，保留各条目自己的尺寸。 */
cgl_layout_stack(row, 3, cgl_rect_wh(8, 8, 300, 26), CGL_LAYOUT_ROW, 6, CGL_LAYOUT_CENTER);

/* 或者把 box 均分成等宽槽位，并把交叉轴拉伸满。 */
cgl_layout_stack_equal(row, 3, cgl_rect_wh(8, 8, 300, 26), CGL_LAYOUT_ROW, 6);

/* 网格：第 i 个条目落在第 i % cols 列、第 i / cols 行。 */
cgl_layout_grid(items, 6, cgl_rect_wh(8, 40, 300, 120), 3, 2, 4, 4);

/* 跨列：一个横跨两列的标题。 */
cgl_widget_set_frame(title, cgl_layout_cell(box, 2, 3, 4, 4, 0, 0, 2, 1));
```

对齐是 `CGL_LAYOUT_START / CENTER / END`，而且**故意不是** `cgl_align_t`：后者回答"一行文字在自己盒子里靠哪边"，名字与书写方向有关；前者回答"一个盒子在盒子里靠哪边"，两个轴都适用。三种对齐 × 两种轴 = 六种组合，而 END 在列布局里是下边缘、在行布局里是右边缘。

三件这个模块拒绝保持沉默的事：

- **溢出被计数，不被裁剪。** 没有任何东西会缩放去适应；越出 box 的条目计入 `cgl_layout_overflow()` 并按算术结果绘制。悄悄把自己挤进去的布局，会在它被写的那个面板上看起来"几乎对"，而在下一个面板上错。
- **退化网格被整体拒绝。** `cols == 0`、`rows == 0`、间距宽过 box、或条目数多于格子数：该调用计入 `cgl_layout_rejected()`（`cgl_layout_cell()` 还会返回 `cgl_rect_none()`）。条目多于格子时**整个调用**被拒绝而不是先放前几个——一个"只有一半按钮存在"的页面，比一个"一个都不存在"的页面更糟。
- **等分一定齐平。** 除法余数按"累积除法"一次一个地摊到前面的槽位上，因此任何两个槽位相差不超过 1 像素，而整行仍然与 box 的远端齐平。另一种做法（把余数全给最后一个槽位）会在 box 不是整数倍时让最后一个按钮明显更宽。

### 21.3 按钮 `cgl_button`

框架中第一个**接收输入**的内置控件。它和别的控件一样遵循 16.1 的配方（首成员是 base、一张虚表、`draw` 填满自己的 frame、setter 只在像素真的会变时才标记损坏），并在此之上加了三个状态和两扇输入门。

| 状态 | 填充 | 标题 |
|---|---|---|
| 释放 | `bg`；挂了渐变时用 `grad` | `fg` |
| 按下 | `bg_press`；挂了渐变时用 `grad_press` | `fg`，并按 `press_shift` 像素偏移 |
| 禁用 | `bg` 向 `corner` 淡入一半 | `fg` 向该填充色淡入 |

`pressed` 是控件自己的**状态**，不是"一帧的瞬时量"：手指按下期间按钮一直保持按下，直到配对的释放事件到来。正是这一点让"滑出按钮再松手"变成取消点击而不是触发点击——手写触摸处理里最常见的一个 bug。

**输入：框架没有焦点管理器。** 没有键盘、没有 tab 顺序，也没有一个"当前控件"的概念——一个页面可能同时持有表盘、列表和三个按钮。所以按钮从两处取输入，由页面决定哪一处在生效：

```c
/* 触摸：按按钮的 frame 做命中测试（含 offset）。自成一体。 */
/* 按键：只在该按钮 focused 为真时响应——由页面搬动这个标志，它就是"光标"。 */
cgl_button_set_focused(&ok, true);
```

两扇门都只在自己**真的**处理了事件时才返回 true（"已消费"），否则 `cgl_widget_dispatch_event()` 继续往下走。没有按下在飞的释放事件不算自己的；落在 frame 之外的 `TOUCH_DOWN` 也不算自己的。

回调在**按下期间释放**时触发：

```c
static void on_ok(cgl_button_t *b, void *user)
{
    cgl_page_nav_request(&app->nav, CGL_NAV_POP, CGL_TRANS_AUTO, NULL);
}
cgl_button_set_on_click(&ok, on_ok, app);
```

两条来自带流水线、不可协商的规则：

- **控件覆盖自己的整个 frame**，包括 `radius > 0` 时的四个角落区域。圆角矩形不覆盖自己的 frame，而框架不替控件画背景，所以 `corner`（"按钮背后是什么颜色"，即页面底色）会被画进这些角落。`radius == 0`（默认）根本不需要 corner 色。
- **`corner` 同时也是 `disabled` 淡入的目标**，这正是它是一个字段而不是一个常量的原因：如果朝 `border` 变暗，那么在页面从未设置边框色的那天（`border` 默认等于 `bg`），禁用态就会和启用态一模一样。

`border_w` 同时充当内边距，与 `cgl_bar` 完全一致：标题在 inset 了 `border_w` 的 frame 里排版，没有第二个 inset 旋钮，因为两者永远会被设成同一个数。

渐变是**指针**而不是拷贝：`cgl_button_set_gradient()` 收的是 `const cgl_gradient_t *`，因此渐变可以是 Flash 里的 `static const`，十个按钮共享一份。它们的生命周期必须覆盖按钮的。

### 21.4 该选哪一个

| 你想要 | 用 |
|---|---|
| 一个不是纯色的面板 | 在控件的 `draw` 里用 `cgl_canvas_fill_rect_gradient()` |
| "受光球体" / LED / 向外淡出的投影 | `cgl_canvas_disc_gradient()` |
| 粒子引擎的火焰 / 热力色带 | 四色标 `cgl_gradient_t` + `cgl_gradient_at()` 采样 |
| 一列五个按钮 | `cgl_layout_stack_equal()` |
| 2×3 网格上方的标题条 | `cgl_layout_grid()` + 带跨列的 `cgl_layout_cell()` |
| 进入时重新排版的页面 | 同样的调用，放在 `on_frame()` 里 |
| 单键板上的"光标" | 由页面搬动的 `cgl_button_set_focused()` |
| 一个必须看起来"失效"的按钮 | `cgl_button_set_disabled()` |

---

## 22. 手势，以及需要手势的控件

第 21 章最后落在按钮上，它一次吃一个事件。这一章讲的是**运动**形式的输入：手指在这里按下、游走、在那边抬起。三件东西是一起出现的，顺序就是它们的依赖顺序——一个把事件变成手势的识别器，以及两个否则各自都要重新推导"什么叫拖拽"的内置控件。

### 22.1 手势识别器 `cgl_touch`

原材料框架里早就有了：`cgl_event_t` 有 `CGL_EV_TOUCH_DOWN / MOVE / UP`，`cgl_widget_hit_test()` 回答"这个点下面是哪个控件"，`cgl_button` 演示了控件怎么消费一次触摸。这些都没给**页面**一个每个触摸 UI 都会问的下一个问题——"刚才那是点按、长按、拖拽还是一次甩动"——而每个页面自己写一遍，就是五个页面对"什么叫滑动"各执一词的由来。

```c
/* 页面结构体里 */
cgl_touch_t touch;

static void mypage_attach(cgl_page_t *page, const cgl_page_ctx_t *ctx)
{
    ...
    cgl_touch_init(&pg->touch, on_gesture, pg);
}

/* 在 on_event 里，早于控件树看到它 */
static bool mypage_event(cgl_page_t *page, const cgl_event_t *ev)
{
    const cgl_page_ctx_t *ctx = cgl_page_ctx(page);
    my_page_t *pg = (my_page_t *)page->user;

    cgl_touch_feed(&pg->touch, ev, cgl_screen_clock(ctx->screen)->now_ms);
    return cgl_widget_dispatch_event(page->root, ev);
}

/* 在 on_frame 里，这样长按是在手指还按着的时候到达 */
static void mypage_frame(cgl_page_t *page, const cgl_clock_t *clk)
{
    my_page_t *pg = (my_page_t *)page->user;

    cgl_touch_tick(&pg->touch, clk->now_ms);
}
```

状态机，阈值取 `cytgl_config.h` 里的默认值：

```
按下 ──(没移动，很快松开)──────────────────────> TAP
     ├─(按住超过 CGL_CFG_TOUCH_LONG_MS = 600)──> LONG_PRESS     （按住期间）
     └─(移动超过 CGL_CFG_TOUCH_SLOP_PX = 6)────> DRAG_BEGIN
             然后每次移动───────────────────────> DRAG_MOVE
             松手时──────────────────────────────> DRAG_END
                  另外，如果又长又够快，
                  紧跟一个 SWIPE_LEFT / RIGHT / UP / DOWN
```

关于它，有四件事是**选择**而不是后果，且都属于"不出问题就看不见"的那类：

- **它从不消费事件。** `cgl_touch_feed()` 的返回值意思是"处理这个事件时至少投递了一个手势"，这是信息，不是所有权。树里有控件的页面，之后仍会把同一个事件分发下去；这正是"一个页面既能拥有滑条、又能用滑动导航"的前提。
- **DRAG_END 一定会发出，滑动可能在它之后。** 滑条必须能把值放下，无论手指是甩的还是慢慢抬的；而用滑动导航的页面想要的是甩动。只发其中一个，就会逼每个使用者自己去推导另一个。
- **滑动需要速度，而不只是距离。** 光有 `CGL_CFG_TOUCH_SWIPE_MIN_PX = 30`，会把"用一秒把滑条拖 200 px"判成滑动，所以判据是 `位移 >= min_px 且 位移 * 1000 >= min_speed * 时长`，且只看**主导轴**。在滑条上快速拖拽仍可能被判成滑动，这就是每个手势都带**起点**坐标的原因：拿它做命中测试，由页面决定这次手势属于谁。
- **时间只以差值形式使用。** `now_ms` 每 49.7 天回绕一次，而它的每一处用法都是无符号的 `now - t0`——所以一次跨越回绕的按压仍然有正确的时长。代码里刻意没有"当前时间比按下时间新吗"这种比较。

`cgl_touch_tick()` 是让长按手感正确的那一步（在阈值处、手指还按着时就到达）。忘记调用它的页面仍然拿得到——只是变成在松开时到达——所以这个疏漏损失的是时机，不是手势本身。

两个把手势变成导航的辅助函数是**页面调用的函数**，而不是识别器安装的绑定：装一个绑定就会把唯一的回调槽从页面自己手里拿走。

```c
static void on_gesture(const cgl_gesture_ev_t *g, void *user)
{
    my_page_t *pg = (my_page_t *)user;

    if (cgl_touch_nav_back(g, pg->nav)) { return; }        /* 右滑 -> POP */
    if (cgl_touch_nav_push(g, pg->nav, &pg->app->detail))  /* 左滑 -> PUSH */
    { return; }
}
```

两者都传 `CGL_TRANS_AUTO`，于是导航器为 POP 选 `SLIDE_RIGHT`、为 PUSH 选 `SLIDE_LEFT`：手势与画面一致，而两者都没有点名任何转场。

### 22.2 滑条 `cgl_slider`

滑条是一个可以被推的条。`cgl_bar` 问"这个值走到哪了"，滑条问"手指下面是哪个值"，两个方向都走同一对共享映射——`cgl_math_frac_q8()` 与它的逆 `cgl_math_value_q8()`（正是为此加进 `cgl_math` 的）——这就是为什么它的手柄，正好落在"同样范围、同样 frame 的 bar 画同一个值"的位置上。

```c
cgl_slider_init(&pg->volume, "volume", cgl_rect_wh(20, 40, 260, 20),
                CGL_CFG_BG_COLOR, CGL_RGB565(64, 70, 84), CGL_CFG_ACCENT_COLOR,
                CGL_CFG_FG_COLOR);
cgl_slider_set_range(&pg->volume, 0, 100);
cgl_slider_set_on_change(&pg->volume, on_volume, pg);
```

| 手势 | 效果 |
|---|---|
| 在 frame 内 `TOUCH_DOWN` | 抓住，并**跳到该位置** |
| 抓住期间 `TOUCH_MOVE` | 跟随手指，钳制在范围内 |
| `TOUCH_UP` | 释放 |

在 frame 上任意处按下都会跳到手指下的那个值。另一种做法（"只有手柄能抓，轨道按固定步长翻页"）是桌面滚动条的模型，而它在手指下是错的：用户指的是他想要的那个**值**，不是那个手柄。这样还让控件在"手柄 2 px 宽"和"手柄 20 px 宽"时行为完全一致。

绘制全部使用框架的圆头描边（它本身已经是抗锯齿胶囊）：一条凹槽、同一条凹槽在手柄处截断、以及横跨凹槽的手柄。控件里没有圆角矩形的代码，而胶囊有一个必须记住的算术细节：圆头会在**每一端**把描边延长其厚度的一半。所以 `track_w` 被钳制到不超过 `knob_thick`，而每一处长度都以"我要的总长度"来表达。这点搞错，手柄就会正好以 `knob_thick / 2` 像素挂在凹槽外面。

`on_change` 只在**用户**移动时触发。拖拽和 `cgl_slider_nudge()` 会调它；`cgl_slider_set_value()` 不会。这个划分正是让页面能把滑条与自己的数据模型保持同步、而这次写入不会以"用户改了它"的身份回来、再把值发出去一遍。

它**不做按键处理**：框架没有"左"和"右"的键码，在这里发明一个就等于替所有页面决定了"点一下意味着什么"。单键板由页面自己的按键处理调用 `cgl_slider_nudge()` 来驱动滑条。

### 22.3 开关 `cgl_toggle`

开关的全部价值在于"**瞄一眼就知道答案，不用读**"，所以旋钮会滑（位置说方向），轨道也会变色（颜色隔着房间就能看出来）——由**同一个** `cgl_anim_t` 驱动，因此两者不可能对"翻转进行到几成"有不同看法。

```c
cgl_toggle_init(&pg->wifi, "wifi", cgl_rect_wh(20, 120, 70, 32),
                CGL_CFG_BG_COLOR, CGL_RGB565(56, 64, 88), CGL_CFG_ACCENT_COLOR,
                CGL_CFG_FG_COLOR);
cgl_toggle_set_on(&pg->wifi, true, false);   /* false = 直接吸附，不做入场动画 */
cgl_toggle_set_on_change(&pg->wifi, on_wifi, pg);
```

| 手势 | 效果 |
|---|---|
| 内部按下、内部松开 | 翻转 |
| 内部按下、外部松开 | 取消 |
| `focused` 时 `KEY_UP` | 翻转 |

两扇门都跟 `cgl_button` 一致：释放才动作，所以滑出会取消；键盘只在 focused 时才接管。`KEY_DOWN` 故意**不**消费——开关没有可供它展示的按下外观（它的反馈就是翻转本身，而"按到一半"的开关会变成一个意思是"也许"的动画），吞掉这个键只会把它从别的控件那里抢走。

吸附与动画的终点是**同一批像素**：`animate = false` 是启动同一个补间、时长为 0、并立即结束它。这就是为什么"恢复保存的设置而不做动画"看起来与"用户翻转并播放完毕"完全一致——否则页面一打开，所有开关都会差一个像素。

与滑条不同，`cgl_toggle_set_on()` **会**触发 `on_change`。这不是不一致："状态变了"无论由谁引起都是同一个事件；而滑条的回调存在的意义，恰恰是不让页面自己的写入绕回来。

### 22.4 该选哪一个

| 你想要 | 用 |
|---|---|
| "按住这里打开菜单" | `CGL_GEST_LONG_PRESS`（并在 `on_frame` 里调 `cgl_touch_tick()`） |
| 右滑返回 | 手势回调里的 `cgl_touch_nav_back()` |
| 用户拖拽的连续值 | `cgl_slider` |
| 用户拖拽、同时你也会从模型写值的连续值 | `cgl_slider` + `set_value()`（它不会回弹） |
| 开/关，隔着房间也要看得见 | `cgl_toggle` |
| 单键板上的开/关 | `cgl_toggle` + `set_focused()` |
| 恢复时必须带过渡的开/关 | `cgl_toggle_set_on(..., true)` |
| 最原始的"刚才碰的是哪个控件" | `cgl_widget_hit_test()`（你不需要这个模块） |
| 一个小巧、可着色的字形（箭头、电池、文件夹） | `cgl_icon`（第 27 章）；一张 1 位掩码，任意颜色，任意整数倍放大 |
| 同一个字形在一列里重复出现 | `cgl_list` 行的 `cgl_list_item_t::icon`——一张掩码被每一行共享，不需要每行一个控件 |
| 一列供用户挑选的行，比屏幕还长 | `cgl_list`（第 27 章）；条目是调用者拥有的数组，所以常量表不花任何代价 |
| 没有触摸面板的板子上的一列行 | `cgl_list` + 在页面自己的 `on_event` 里调 `move()` / `move_page()` / `activate()`（它不消费按键） |

## 23. 软边、阴影与带内模糊

### 23.1 这一模块为什么模糊“几何”而不是“像素”

常规的软件模糊是读目标周围的像素再求平均。对一个大区域，这个渲染器做不到，而原因决定了 `cgl_blur.h` 里每一个 API 的形状：

1. **没有帧缓冲。** `320 x 172 x 2 = 110 KB`，装不进这个框架瞄准的 32 KB RAM。真实存在的是**一条带**：`CGL_CFG_BAND_H` 行，由控件树光栅化后推出去。
2. **一条带只有四行高。** 半径为 *r* 的垂直模糊需要正在写的那一行上下各 *r* 行，而那些行根本不在缓冲区里。每条带都从根重画控件树，所以**内容**是可复现的——但一个图元无法要求控件树去重画相邻行：walker 已经在一次绘制调用里面了。
3. 因此**垂直方向**的像素模糊只有在区域落在一条带以内时才是精确的。更高的区域，其垂直窗口会在每条带的边界上被截断。

所以这个模块有两个家族，它们是不同的工具：

* **软边图形（23.2）**——被模糊的边**就是**一条覆盖率斜坡，而不是覆盖率台阶，所以斜坡由几何闭式算出来。结果只是图形的函数：与带无关、没有接缝、不需要暂存区、不占额外 RAM，而且每像素 O(1) 而不是 O(半径)。这和框架在页面转场上已经做过的取舍是同一个：那里也是变形几何而不是重采样图像（见 `cgl_canvas.h` 顶部的说明）。
* **带内盒式模糊（23.3）**——这个是真的在对像素求平均，也是做毛玻璃的唯一办法（“把背后的一切糊掉”按定义无法从几何得知）。它水平方向精确、垂直方向受带限制，而模块会把每一次被这条限制卡住的调用都计数。

两者都只用整数、不分配内存，并且都尊重 pan、clip 与 warp。

### 23.2 软边图形

```c
/* 用 feather 像素的平滑阶跃斜坡代替一像素台阶的矩形 */
void cgl_canvas_fill_rect_soft(cgl_canvas_t *c, cgl_rect_t r, uint8_t feather,
                               cgl_color_t color, uint16_t alpha_q8);

/* 矩形的投影：先按 (dx,dy) 平移，再按 spread 外扩，再按 feather 羽化 */
void cgl_canvas_shadow_rect(cgl_canvas_t *c, cgl_rect_t caster, int16_t dx, int16_t dy,
                            uint8_t spread, uint8_t feather, cgl_color_t color,
                            uint16_t alpha_q8);

/* 边缘是径向斜坡的圆盘：圆形按钮的投影、光晕、软点 */
void cgl_canvas_disc_soft(cgl_canvas_t *c, int16_t cx, int16_t cy, int16_t radius,
                          uint8_t feather, cgl_color_t color, uint16_t alpha_q8);
```

有三条性质值得知道，因为这三条都是截图看不出来的：

**墨量预算是精确的。** 沿一行，左斜坡 + 平坦中段 + 右斜坡的覆盖率之和恰好等于矩形的宽度，所以羽化矩形覆盖的面积与同尺寸硬矩形**完全一样**。它成立的原因是斜坡是平滑阶跃，而平滑阶跃满足 `s(t) + s(256-t) == 256`：斜坡向内的那一半与向外的那一半逐像素抵消。之所以要坚持这一点：一块**差不多**对的阴影，与它旁边的面板就是两个不同的灰，而画面上没有任何东西会告诉你。（`blur_test` 用整行求和来断言它，容差就是屏幕自身的颜色截断误差。）

**羽化以图形边界为中心。** 矩形的闭区间 `[x0, x1]`，其边界在 `x0 - 0.5`，而斜坡是从**像素中心**量的，所以那半个像素必须带进算术里。搞错它会把每一条软边整体平移半像素，而它只在一个地方露出来：镜像对 `(x0-1-k, x0+k)` 不再和等于 256。（同样是 `blur_test` 里的断言，也是 `cgl_blur.c` 开头专门写一段注释的原因。）

**内部不做除法。** 两种图形都用“到边缘的距离”的比较来回答“完全覆盖”和“一个像素都不碰”，所以每行只有 `2 x feather` 个边界像素会走到除法。这是全屏软边还付得起代价的原因，也是软边图形的代价正比于它的**边界**而不是面积的原因。

两种图形得到斜坡的方式不同，这一点值得一句话。矩形的覆盖率可以分离成“行项 × 列项”，所以每像素一次乘法就够了。圆盘不行——斜坡是到中心的距离的函数——所以 `cgl_canvas_disc_soft()` 按行走，在每一行里先用“加倍再平方的距离”比较把两个**精确**半径（内边界、外边界）定下来，只对两者之间的环带调用整数平方根。两个更省事的估计（`d ~= (d^2 + r^2)/2r` 与 `2d ~= (r^2 - d^2)/r`）都试过，都不对：它们是 `d = r` 处的切线，误差按 `(d - r)^2` 增长，向中心方向没有上界。半径 40、羽化 8 时圆盘的面积仍然是对的、误差看不出来；半径 6、羽化 12 时，斑块的**中心**就丢了 16% 的覆盖率。只对环带做一次平方根既精确，在四行的带里也不过几十次调用。

### 23.3 带内盒式模糊，以及它能做什么、不能做什么

```c
void cgl_canvas_box_blur(cgl_canvas_t *c, cgl_rect_t r, uint8_t radius);
void cgl_canvas_frost(cgl_canvas_t *c, cgl_rect_t r, uint8_t radius,
                      cgl_color_t scrim, uint16_t scrim_alpha_q8);
```

`CGL_CFG_BLUR_PASSES`（3）遍水平，再同样多遍垂直，每一遍都是在 `2r+1` 个样本上的真正盒式平均，用滑动窗口累加器实现：每像素每遍一次加法、一次减法。它**原地**进行，窗口环存在栈上，所以既不分配内存也不需要暂存区。它模糊的是“`r` 里已经画好的内容”，并把 `r` 自己的边界当作世界的边界——这既是“把这一块糊掉”最实用的解读，也让面板移动时结果稳定。

两个实现陷阱值得记录下来，因为写这一模块时都踩到了，而且两个都会产出看起来很合理的画面：

**求平均必须逐通道。** RGB565 把三个通道并排打包在一个整数里，通道之间没有进位空间，而除法就是进位。对**打包值**求平均会把红场的除法余数漏进绿场：一个白像素在 3x3 里平均出来是 `(0xFFFF + 4) / 9 = 0x1C72`，其绿通道是 35 而不是 7。在一幅真实场景上，总的绿墨量是 1814，而输入只有 63——模糊**造出了**墨，而画面看上去仍然像一次模糊。`cgl_blur.c` 保存三个通道的和，乘以 `65536 / n`（每遍算一次的倒数；那个“加一半再右移”的取整偏移同时让常量场精确不变——截断式平均每遍丢一个 LSB、一次模糊丢三个，而“矩形有点变暗”最后会被怪到屏幕上）。

**垂直方向受限于带。** 水平方向全部精确，因为一行在缓冲区里是完整的。垂直窗口一旦需要带外上下方的行就无处可读，只能改为在带边界截断。`blur_test` 里的实测，是把逐带渲染与同一场景在整屏高度画布上的模糊做比较：

| 场景 | 绿通道最大差值（满量程 63） |
|---|---|
| 竖直硬边（只在 x 方向变化） | **0**——逐带与整屏**完全一致**，因为“沿列恒定的场”的垂直平均是恒等变换 |
| 水平硬边（只在 y 方向变化） | **19** |
| 点阵（两个方向都有细节） | **10** |

所以只在水平方向变化的场，逐带模糊与整体模糊**完全相同**，代价落在沿 y 的细节上。实际含义：

* 高度**不超过一条带**的磨砂是精确的；
* 更高的磨砂压在平滑背景上（颜色渐变、纯色填充——面板压页面时最常见的情形）看起来是对的，因为垂直分量平均的始终是它真正持有的那些行；
* 更高的磨砂压在高对比细节上（文字、照片、点阵）会读作水平拉丝，因为每条带的垂直分量都从头开始；
* 提高 `CGL_CFG_BAND_H` 会让“精确”的情形按比例变高，代价是每条带缓冲 `CGL_CFG_BAND_H x 宽度 x 2` 字节（取舍写在 `cytgl_config.h` 里）。

`cgl_blur_band_clipped()` 会数出每一次“垂直窗口被带边界而不是被矩形自身边界截断”的调用，于是“磨砂看起来有条纹”在变成一项调查之前先变成一个数字。`cgl_blur_rejected()` 数出被拒绝的调用：半径超过 `CGL_CFG_BLUR_MAX_RADIUS`（窗口环就是那么大的栈数组）、在 warp 下请求像素模糊（warp 下“这一行上面那一行”并不是窗口以为的那个邻居，模糊会沿着变形拉丝），或者半径为 0 的软圆盘。

`cgl_canvas_frost()` 是模糊加一层半透明蒙版，放在一次调用里，免得两者作用在略有差异的矩形上。蒙版是让它读作“玻璃”而不是“脏污”的东西：只做模糊，背景的对比度一点没变。

### 23.4 阴影控件

```c
typedef struct
{
    cgl_widget_t base;
    cgl_rect_t caster;   /* 投射阴影的图形，屏幕坐标 */
    cgl_color_t color;
    int16_t dx, dy;
    uint16_t alpha_q8;
    uint8_t spread;
    uint8_t feather;
    int16_t round;       /* > 0：改由这个半径的圆盘投射，而不是矩形 */
} cgl_shadow_t;

cgl_rect_t cgl_shadow_extent(const cgl_shadow_t *s);
void cgl_shadow_set_caster(cgl_shadow_t *s, cgl_rect_t caster);
```

阴影画在投射它的控件 frame **之外**，而每个控件默认带 `CGL_WF_CLIP`——walker 在调用 `draw` 之前就把画布裁剪设成了 frame，所以面板在物理上无法在自己周围画阴影。把阴影塞给面板意味着要清掉裁剪标志，而那会同时让它**不再**把子控件裁在自己的盒子里：为了一个装饰丢掉一个正确的容器。所以阴影是一个独立控件，作为**更早的兄弟**绘制：

```c
/* 阴影必须排在兄弟中的前面：绘制顺序就是插入顺序。 */
cgl_shadow_init(&card_sh, "card_sh", frame, 5, 7, 2, 12, CGL_RGB565(0, 0, 0), 170u);
cgl_panel_init(&card, "card", frame, CGL_RGB565(232, 236, 245), CGL_RGB565(120, 140, 180));
cgl_widget_add_child(&root.base, &card_sh.base);
cgl_widget_add_child(&root.base, &card.base);
```

这个拆分让阴影控件成为一个自然的所有者：它承担了两件阴影需要、而面板不需要的记账工作：

1. **剔除。** walker 用控件的 frame 做剔除，所以如果阴影的 frame 就是投射体的盒子，那么在“只含光晕”的那些带里它会**消失**。因此这个控件的 frame 永远是阴影的**整个触及范围**（`cgl_shadow_extent()`），每个 setter 都会重算。`blur_test` 把一块阴影画进只含光晕的带里，并数出参与绘制的像素。
2. **损坏。** `cgl_widget_invalidate()` 只上报 `w->frame`，所以移动阴影时标记的是旧范围与新范围的**并集**——这才让旧光晕下面的那些带重画背景（那段背景本来就透在光晕里）。只标记新范围，就会在身后留下一道上一帧阴影的残影，也就是经典的“阴影擦不掉”。

frame 是**派生**的：页面必须用 `cgl_shadow_set_caster()` 移动阴影（通常在移动它所属控件的同一处），绝不要用 `cgl_widget_set_frame()`。它的 `event` 是 `NULL`，因此从不消费输入：落在光晕上的事件在分发顺序里仍然会到达它后面的控件。（`cgl_widget_hit_test()` 对光晕上的点会返回它，这是在陈述“那里有可见像素”，不是错误。）

### 23.5 该用哪一个

| 你想要 | 用什么 |
|---|---|
| 浮在页面上方的卡片、菜单、对话框 | `cgl_shadow` + 其后的 `cgl_panel` |
| 圆形操作按钮配圆形阴影 | `cgl_shadow` + `cgl_shadow_set_round()` |
| 柔和光晕、羽化高光 | 在自定义控件里调用 `cgl_canvas_fill_rect_soft()` |
| 压住平滑背景的毛玻璃面板 | `cgl_canvas_frost()` |
| 一条带高（`CGL_CFG_BAND_H`）的磨砂条 | `cgl_canvas_frost()`——精确 |
| 高于一条带、且压在高对比细节上的磨砂 | `cgl_canvas_frost()`，并读 `cgl_blur_band_clipped()`；或提高 `CGL_CFG_BAND_H` |
| 非矩形/非圆盘图形的柔边 | 大羽化的 `cgl_canvas_fill_rect_soft()`，或用 `cgl_canvas_pixel_blend_q8()` 自写光栅器 |

## 24. 可编程粒子：屏幕空间发射器

### 24.1 为什么是第二个粒子模块

`cgl_particles`（15.5）是一个**场景**：某个拟合好的 3D Logo 的 500 个粒子、一次爆发、一台环绕透视相机、一次深度排序和一张倒数表，调到某一个效果看起来对了为止。`cgl_emitter` 是一个**源**：一个小描述符，在屏幕空间里持续产出粒子，没有相机也没有深度。火焰、烟雾、火星、按压波纹。

一个库里有两套粒子系统通常是坏味道，所以这个决定值得记录下来。本模块新增的三件事是

1. 逐粒子的**颜色与不透明度**，由粒子自身的年龄驱动；
2. **随时间**发射——是速率，不是一次爆发；
3. **碰撞**：粒子可以撞到东西，并被告诉该怎么办；

而每一件都落在 `cgl_particles` 一个**公开的**（而不是偶然的）不变量上：

| 不变量 | 破坏它的代价 |
|---|---|
| 粒子是 **12 字节**，头文件里有一处 `_Static_assert` 和一段 WARNING 专门说这件事 | 碎裂页把它的存储与物理世界做覆盖，并按 `CGL_PARTICLES_STORAGE_BYTES()` 定尺寸。一个与剩余寿命**独立**的年龄字段（可变寿命需要它）在那里要多占 1 字节，而 500 个粒子各多 1 字节，会把一个只剩 2.4 KB BSS 余量才装下的缓冲区撑大 17% |
| 世界是 **Q8.8 的 ±120 px 窗口**，用针对 Logo 网格的编译期断言守着 | 屏幕空间需要整个面板**外加**粒子飞出去的空间，恰好是"分辨率要紧、量程不要紧"的反面 |
| **完全没有发射**：云一次性建好，一个 `hit` 字节负责释放 | 速率是**发射器**里的状态而不是粒子里的，所以它**可以**被加进去——但它周围的那个效果就是一次爆发，一旦长出速率它就不再是那个效果了 |
| **没有屏幕空间几何** | 计划要的碰撞是撞地板线或按钮，而它们根本不在那个拟合好的 3D 世界里 |

所以两者分开，各自有各自的格式、各自的池，只有一件事相同：本仓库的家规。只用整数、不用堆、不占静态存储、引擎半边只依赖 C 标准库、每一个静默失败都配一个计数器、每一个不显然的取舍都在下一个人会站的位置旁边写下理由。

发射器说的是 **Q12.4**，与 `cgl_phys2d` 同一个格式——这不是巧合而是特性：页面可以把粒子位置交给刚体（或反过来）而无需转换，这正是"用手指拖一个刚体、火星从它身上飞出来"那个场景。

### 24.2 描述符，以及全零陷阱

```c
typedef struct
{
    int32_t ox_q4, oy_q4;        /* 发射原点，Q12.4 屏幕像素                  */
    uint8_t shape;               /* POINT / RECT / DISC                      */
    int16_t shape_w_q4, shape_h_q4;
    uint8_t dir_a;               /* 方向锥中心，0..255 = 一整圈               */
    uint8_t cone_a;              /* 半角：0 = 一束，128 = 全向                */
    int16_t vmin_q4, vmax_q4;    /* 初速范围，Q12.4 像素/步                   */
    uint8_t life_min, life_max;  /* 寿命范围，单位为逻辑步                    */
    uint16_t rate_q8;            /* 每 256 逻辑步发射几个粒子                 */
    int16_t ax_q4, ay_q4;        /* 恒定加速度，Q12.4 像素/步²                */
    int16_t turb_q4;             /* 逐粒子的加速度抖动                        */
    uint8_t drag_shift;          /* `v -= v >> drag_shift`；0 = 无阻尼        */
    uint8_t size, draw;          /* 绘制器：点尺寸/光晕半径，与模式           */
    cgl_emitter_stop_t stop[CGL_EMITTER_RAMP_STOPS];
    uint8_t stop_count;
    uint16_t flat_color, flat_alpha_q8;
} cgl_emitter_desc_t;
```

纯数据、**没有指针**：页面可以把一个预设放进 Flash，一次调用装上（`cgl_emitter_set_desc()`），这正是描述符是结构体而不是二十个 setter 的原因。页面**每帧**确实会改的两个字段——喷嘴在哪、龙头开多大——有各自的 setter，而且写进描述符本身而不是第二份拷贝（`cgl_emitter_set_origin()`、`cgl_emitter_set_rate()`）。

`cgl_emitter_desc_default()` 填入参考"火星"预设，而**先调它**这件事比听起来重要：**全零结构体不是合法描述符**。`life_max == 0` 与 `vmax == 0` 都会被拒绝，所以一个零值描述符表现成"发射器不工作"，既没有画面也没有计数器指向它。

`cgl_emitter_set_desc()` **校验并拒绝**，而不是修补，并且拒绝时**不改变**在用的描述符。每一条拒绝都有一个"贴心"的修补方案，而它产出的画面微妙地不是被要求的那一个，且没有一个能从截图上看出：

| 被拒绝 | 那个会掩盖问题的"修补" |
|---|---|
| `life_min == 0` 或 `life_max == 0` | 每个粒子一出生就是死的 |
| `life_max < life_min`、`vmax < vmin` | 空区间：有时一个粒子，有时一个都没有 |
| 负的 `vmin` | 负速度是一个**方向**，而方向是锥角的事——静默地它把慢的那一半云反向 |
| `DISC` 半径小于 1 | 一个从点发射的圆盘发射器："这个形状怎么没作用" |
| `size` 不在 1..7 | 绘制器画 0 像素的点，或者一个四十像素宽的"火星" |
| `drag_shift > 15` | 阻尼一步之内把速度清零 |
| 色标不是严格升序 | 重复的 `t` 是零宽线段（除零），而重排过的渐变是一张颜色顺序与页面写下时不同的渐变 |

### 24.3 速率与寿命

速率是**每 256 逻辑步发射几个粒子**，由分数累加器兑现：

```
acc += rate;  n = acc >> 8;  acc &= 255;
```

256 是每步一个，64 是每四步一个，0 是"龙头关了"（已经在外面的粒子继续飞、继续变老，这才像关掉一个龙头）。速率**在平均意义上精确**——64/256 走十六步恰好是四个粒子，而不是"大概每三四步一个"——而这份精确正是重点：会抖的速率就是会闪的火。

`cgl_emitter_emit(e, n)` 是旁边的显式形式，两者并不重复：速率是一个**源**，爆发是一个**事件**（"按钮被按下了，朝手指方向抛十二个粒子"）。爆发的粒子是**被放置**而不是被积分的，所以绘制它们的那一帧就画在爆发点上。

步进顺序由此而来，而且值得写下来，因为它**不是**那个显然的顺序：

1. **模拟**已经存在的粒子——阻尼、加速度、移动、碰撞、变老、清除；
2. 用累加器**生成**新粒子。

先模拟后生成意味着这一步出生的粒子在绘制时正坐在出生点上、生命是满的（在同一步里就积分它，会在它被看见之前先把它移走）；也意味着第 1 步里某个粒子死亡腾出的槽位在第 2 步对速率可用——于是一个**刚好装满**的池会以**恰好**的速率运行，而不是每隔一次生成就丢一个。

粒子存 `life`（剩余步数）与 `span`（出生时的步数）。年龄于是就是 `span - life`，所以渐变不需要第三个字段，而进度是

```
t = (span - life) * 255 / (span - 1)
```

分母是 **`span - 1` 而不是 `span`**。这正让最后一个存活步恰好落在 255 上；用 `span` 会落在 254，于是一条淡出到零的渐变会在 0.4% 不透明度上死亡——对长寿命粒子是 20%。"它淡得差不多了，然后啪地一下没了"这种反馈，没有人会把它联系到一个分母上。

### 24.4 随生命变化的颜色渐变

一条渐变最多 `CGL_EMITTER_RAMP_STOPS`（4）个色标，每个是 `(t, 颜色, alpha_q8)`，按 `t` 升序走；越过最后一个色标后，最后一个色标会**保持**（一条在 t = 200 结束的渐变，在最后五分之一里是平的，这就是"烟到现在已经是灰的了"的意思——若回绕到第一个色标，就相当于在粒子临死前把它重新点亮）。`alpha_q8` 是框架自己的 0..256 Q8 不透明度，也就是 `cgl_canvas_fill_rect_blend_q8()` 说的那个，所以"这个粒子 40% 不透明"就是数字 102，不是第二套标尺。

插值是**逐通道**的，而且这不是风格问题。RGB565 把三个字段打包进一个 `uint16_t`，字段之间没有进位空间，所以对**打包字**插值会把它们混在一起：一条红→蓝渐变在中点会得到一个**为 32 的绿通道**，而正确答案是 0，因为两个端点的差值跨过了字段边界。这与 23.3 记录的"打包式盒式模糊求平均"（那里模糊**造出**了墨）是同一类失败，而它被一条**零容差**的断言钉住。

### 24.5 碰撞与回调

```c
void cgl_emitter_set_collider(cgl_emitter_t *e, cgl_emitter_box_t box, uint8_t mode,
                              uint16_t restitution_q8);
void cgl_emitter_set_collide_cb(cgl_emitter_t *e, cgl_emitter_collide_fn fn, void *ctx);

uint8_t fn(void *ctx, cgl_emitter_particle_t *p, uint8_t tag);   /* 回调 */
```

**一个**轴对齐区域、三种模式、四种答复。区域之所以存在，是因为"粒子会落到什么东西上"占了九成用法，而且让**引擎**做包含测试意味着附近没有东西时回调根本不会被调到——常见情形零代价。

| 模式 | 没有回调时 | 有回调时 |
|---|---|---|
| `OFF` | 什么都不测 | —— |
| `SOLID` | 引擎按粒子进来的那个面反射速度，乘上 `restitution_q8` | 由回调决定；返回 `BOUNCE` 就得到引擎的解析 |
| `TRIGGER` | 只把穿越计一次数，别的什么都不做（"我的烟到底有没有到通风口"变成一个数字） | 由回调决定；区域自己从不移动粒子，但回调可以改写它的速度（一片风区） |

回调的四种答复是 `IGNORE`（放它继续——在 `TRIGGER` 模式下**唯一**表示"下一步再问我一次"的答复，这正是连续场想要的）、`BOUNCE`、`STICK`（直接停住且不再被测试）、`KILL`。`tag` 是发射器的标签，用 `cgl_emitter_set_tag()` 设置、在出生时写进每个粒子，于是一个回调可以同时服务一团火、一股烟和一眼喷泉，还能分辨它们。

关于碰撞解析有三件事值得知道，因为三件都在截图上看不出来：

**面是按运动方向选的，不是按距离近的。** 那个显然的规则——按最近的面反射——恰好在要紧的情形上是错的。考虑一块 8 px 高（128 个 Q12.4 单位）的地板，以及一个以 6 px/步向下、落点中心已深入 64 单位的粒子：那一瞬间最近的面是**底面**（63 单位对 64 单位），于是规则把它**向下**弹出，穿过地板，并让它在地板下面抖。把候选限制在"它可能进来的那些面"（向下运动只可能是从顶面进来的）就让这个选择在任何速度下都正确。`emitter_test` 把粒子恰好放在这个 64/63 的分界上，并且断言的是**哪一侧**，不是公式。

**碰到表面不等于停下来。** 在 `restitution_q8 = 128` 下粒子每次反弹丢掉一半速度，而"1/16 像素每步的一半"永远不是零：一个不会静息的粒子会在它余下的全部生命里在地板上抖。低于一个阈值（24 个 Q12.4 单位，1.5 px/步）粒子被置为静止并打上 `CGL_EMITTER_PF_RESTING`。

**没有连续碰撞检测。** 测试的是新位置的包含关系，一步一步来，所以一步之内走得比区域还厚的粒子可以直接穿过去——一块 4 px 的地板和一颗 16 px/步 的火星正是这种情形。两条出路都只要一行：让区域比最快粒子每步走得还厚，或者调低 `vmax_q4`。扫描式检测会让整个池每步都做一次扫掠，只为一个页面总能靠选个合理速度避开的场景。

**静止**的粒子不再被积分、也不再被碰撞测试，但它**仍然变老**——所以落到地上的火星依然会淡出。可选的剔除盒（`cgl_emitter_set_bounds()`）在碰撞**之前**检查，这一点要紧：一个把边界设成面板、又把地板放在面板正下方的页面，会让每颗火星在落地前一步被清除，而"火星落下来、然后不见了、什么也没说"就只有一行之遥。

### 24.6 绘制器

```c
uint16_t cgl_emitter_view_draw_band(const cgl_emitter_t *e, cgl_canvas_t *c,
                                    int16_t band_y0, int16_t band_y1);
```

每带调用一次，按带的递增顺序。没有深度排序也没有 z 缓冲，因为没有深度：池按顺序画，于是后面的粒子盖住前面的，这正好是爆发想要的。

每个粒子的颜色来自 `cgl_emitter_particle_look()`（用该粒子自己的年龄采样渐变），形状来自 `desc.draw`：

| `draw` | 代价 |
|---|---|
| `CGL_EMITTER_DRAW_PIXEL` | 一个混合像素。细雨 |
| `CGL_EMITTER_DRAW_DOT` | 一个 `size` × `size` 的混合方块。火星 |
| `CGL_EMITTER_DRAW_GLOW` | 半径 `size` 的柔和圆形光晕，走 `cgl_canvas_disc_soft()`（23.2）。每粒子一次平方根：给几颗余烬用，不是给 128 颗火星用 |

绘制器里有两个决定是承重的。**逐粒子不透明度排除了 `cgl_canvas_dot()` 与 `cgl_canvas_pixel()`**：它们是不透明字节存储，不看画布的墨色不透明度（见 `cgl_canvas.h` 里的字段说明），所以用它们画的淡出是"啪"而不是"淡"。混合的门（`fill_rect_blend_q8`、`pixel_blend_q8`、`disc_soft`）把不透明度作为**参数**接收，因此没有需要逐粒子设置和恢复的画布状态。而一个四舍五入后不透明度为 **0** 的粒子会被**整 个跳过**，这正是"末色标 alpha 为 0"成为真正淡出、而不是淡出加一次背景色写入的原因。

带剔除的余量是粒子自身的触及范围，而不是零：一个 3 px 点它的中心在带上方一行时，仍有一行落在带里，丢掉它就会每隔 `CGL_CFG_BAND_H` 行留下一条缝——粒子绘制器曾经交付出这个缺陷，而 `emitter_test` 把它的两半都钉住了（跨界的点会被画，隔着三行的点不会被画）。

### 24.7 `cgl_particles` 与 `cgl_emitter` 怎么选

| 你想要 | 用什么 |
|---|---|
| 火焰、烟雾、火星、按压波纹、法术特效 | `cgl_emitter` |
| 事件触发、从某个 UI 元件抛出几个粒子 | `cgl_emitter_emit()` |
| 粒子会落在地板上、会点亮按钮、会对任何东西做出反应 | `cgl_emitter` + 碰撞区域（若答复不只是"反弹"再加回调） |
| 粒子颜色随年龄变化 | `cgl_emitter`（逐粒子渐变） |
| 一台**环绕**相机看一团冻结的 3D 模型粒子云 | `cgl_particles` |
| 需要近处粒子遮挡远处粒子的深度排序云 | `cgl_particles` |
| 一帧里 500 个粒子，并带按回合覆盖的存储 | `cgl_particles` |
| 1/256 px 的亚像素相机运动 | `cgl_particles`（Q8.8）——发射器的 1/16 px 对粒子足够，对相机不够 |

### 24.8 开销

| | 参考配置 |
|---|---|
| 池 | `CGL_EMITTER_MAX = 128` 个粒子 × 16 B = **2048 B**，放在调用者存储上（`cgl_emitter_storage_t`） |
| 每个发射器，在池之上 | 描述符（约 100 B，大头是渐变表）、碰撞区域、累加器与七个计数器 |
| 模块自己持有的静态存储 | **没有** |
| 该池**不与** `cgl_particles` 共用 | 记录不同、格式不同：16 B 的 Q12.4 屏幕空间 对 12 B 的 Q8.8 世界空间。两个永远不同时存在的效果，可以手动用一个 `union` 覆盖这两个池 |
| 固件，本仓库的示例 | `cgl_emitter.c` 4030 B text 加 `cgl_emitter_view.c` 344 B，两者都被 `--gc-sections` **完整丢弃**（链接后 0 个符号残留），因为示例没有调用它们：除非应用索要，这个效果代价为**零字节** |

---

## 25. 物理扩展：世界自己的时钟与距离约束

`cgl_phys2d` 那一节（15.3）讲的是**一个世界里有什么**：刚体、2.5D 竖直轴，以及把位置交给 `cgl_iso2d` 的那座桥。本章讲的是这个模块后来长出来的两样东西，而它们都不是关于某个刚体、而是关于**整个世界**的：

* **世界级的时间缩放**——世界可以被整体放慢、乃至停下，且是以整个子步为单位；
* **距离约束**——两个刚体可以被绑在一起，用弹簧（力）或者用连杆（位置求解）。

两者都是可选的，两者不用时都零代价，这是本模块一贯的规矩。

### 25.1 世界有自己的时钟

`cgl_clock`（第 12 章）是框架唯一的时钟，它已经回答了"这一帧要跑几个固定逻辑步"。所以第二个时钟需要一个理由。

理由是这个模块**不依赖框架**。`cgl_phys2d.c` 只包含 `<stdint.h>`、`<stdbool.h>`，别无其他；它全部的承诺就是能与另一套工具链并存，甚至不配任何 UI 工具也能用（15.2 节，以及 15.8 的独立构建）。一个要向 `cgl_clock` 打听"现在有多慢"的世界，在第一行就违背了这个承诺。

两个时钟回答的问题也不同，而这个差别不是学究式的。`cgl_clock` 调度的是**帧**：它拥有 dt、步数、FPS 窗口与补间时域。而世界的时间缩放是**那个世界**的属性——背景世界可以继续跑，而前景世界冻结，这正是"子弹时间"真正需要的形状，一个全局时钟表达不了。

**两个入口，以及为什么不能只有一个**

| API | 含义 |
|---|---|
| `void cgl_phys2d_step(cgl_phys2d_t *w)` | 恰好一个仿真**子步**。忽略时间缩放 |
| `uint8_t cgl_phys2d_advance(cgl_phys2d_t *w)` | 一**帧**被缩放的时间：喂累加器并跑 0 或 1 个子步。返回真正跑了几个 |

那个看起来更整洁的设计——让 `step()` 自己变成被闸门控制的那一个——恰恰是会弄坏东西的那一个。模块的其余部分都建立在**"一次调用 = 一次积分"**之上：`cgl_bounce_pre_step()` / `cgl_phys2d_step()` / `cgl_bounce_post_step()` 是被写进文档的顺序（见 `ext/cgl_bounce.h`），`cgl_debris` 也是围绕同一份契约写的——重力与墙之所以在模块**外面**，正是这个原因。如果 `step()` 可以跑零次，那么"每帧施一次重力、积分器每两帧跑一次"就不是半速，而是**双倍重力**。要让"一次调用、一次积分"字面上为真，再外加一个缩放，就只能有第二个入口。

由此得到的实用规则：

* 每帧的工作**全都在模块内部**的世界（碰撞、起飞、约束），用 `advance()` 推进；
* 把**自己的**每步工作包在积分外面的调用者（重力球、碎裂场景），继续调用 `step()` 并自己持有累加器——模块不可能知道外面包了一层。这个模式的参考实现是子弹时间页面对 `cgl_particles` 的做法（`examples/common/App/app_page_bullet.c`，以及 15.5 节）。

### 25.2 累加器

```c
accum += scale;                       /* 每帧一次，Q8 */
while (accum >= 256) { accum -= 256; step(); }
```

缩放是 **Q8**，并且**在 256 处闭合**：`cgl_phys2d_set_time_scale()` 会把超过实时的值钳制住并计数。这是一个慢动作旋钮，不是快进旋钮——超过实时的缩放会让一帧跑不止一个子步，本章里每一句"一帧一次积分"都会跟着失效。正因为闭合，这个循环**最多跑一次**，这才使默认情形恰好就是一次 `step()`。

它换来了什么（全部由 `phys2d_time_test` 断言）：

| 性质 | 为什么重要 |
|---|---|
| 缩放 `s` 跑 `F` 帧后，恰好跑了 `s*F/256` 个子步 | 累加器是整数的，所以长期速率**就是**这个缩放，没有漂移。128 的模式是 1,0,1,0；200 是 0,1,1,1,0——测试检查的就是这个手写模式，所以它不是"同一个公式算两遍" |
| 256 档时，`advance()` 与 `step()` **逐字节相同** | 200 帧碰撞场景，用 `memcmp` 比较。正是这一点让页面可以在一处换成另一处而不必重新调参，也是"默认是实时而不是关闭"的原因 |
| 0 档时，世界与"从未步进过"逐字节相同 | 而且 `step` 不动，于是 `cgl_iso2d` 的每步戳记不变，冻结的场景不会每帧被重排 43 次 |
| 位置严格跟随子步数 | 根本不存在小数位置：半速下 100 帧恰好让刚体移动 `50 * vx` |

**`cgl_phys2d_reset()` 会把累加器归零，并把缩放设回实时。** 前半句是子弹时间页面自己的教训（跨重建携带下来的余数会让新一轮从"半步提前"开始）；后半句关于一个事实：世界没有独立的初始化函数。`0` 已经表示"冻结"，所以一个放着不管的 reset 会让零初始化的静态世界在 reset 之后推进时纹丝不动，而代码里没有任何东西说明原因。`cgl_clock_reset()` 保留自己的配置，是因为那份配置是在 `cgl_clock_init()` 里选的；`cgl_phys2d_reset()` 同时兼任那两个函数，所以它也得做出选择。

### 25.3 软弹簧

约束是**一对**刚体的事，而世界已经有了一对刚体所需的两样东西：带稳定索引的池，以及一个知道"什么是运动学刚体"的位置修正。缺的只是"对的清单"——所以 `cgl_phys2d_spring_t` 就只加了这一件事（10 字节，池是 `CGL_PHYS2D_MAX_SPRINGS`，默认 0）。

它在步进中的位置不是随便放的：

```
软弹簧（力） -> 积分 -> 粗筛 -> 接触求解 -> 约束（连杆） -> 起飞
```

软弹簧在**积分器读取速度之前**改速度——弹簧是加速度，而这一步用与文件里其他所有东西相同的半隐式欧拉顺序把它积分进去。刚性连杆在**接触求解之后**改位置，因为位置投影必须看到这一步的最终位置；这也顺带让连杆在它被求解的那一步里胜过碰撞。

**前言里的三个选择**

* **`d2 == 0` 被跳过，而不是强行给一个轴。** 接触求解器对重合的圆**确实**会取 `(1,0)`，因为两个重叠的刚体必须被分开。而零长度弹簧没有可拉的方向，硬造一个会让一个良构场景的头几帧取决于某个平局规则。约束允许有未定义情形；接触不允许。
* **`err == 0` 时什么都不碰**——正是这一点让测试可以断言"已满足的约束是逐字节的 no-op"。
* **按逆质量分配，且第二份是"相减"而不是"再除一次"。** 两次截断除法未必加起来等于总量，于是相对运动会取决于分配的舍入：同一个弹簧会因为远端恰好是锚点还是另一个刚体而表现不同，而刚性连杆会每几步爬移一个单位。先算第一份、给第二端 `总量 - 第一份`，代价是一次除法而不是两次，并且让相对变化**恰好**是所要求的量。

**"弹簧爆炸"从哪儿来。** 软弹簧是一个显式力，被和其他一切相同的辛欧拉步积分，所以它的稳定性是那个积分器的事实。以 `s` 为拉伸量、`v` 为相对法向速度，`v += k*s` 然后 `s += v` 得到

```
s(n+2) + (k - 2)*s(n+1) + s(n) = 0
```

其根在 `0 <= k <= 4` 时模恰好为 1。换算到本字段的单位（`k = k_q8 / 256`）：

```
k_q8 <= 1024        (4.0)
```

而且锚点端与双动态端是**同一个**界，原因恰恰是上面那个逆质量分配：`k_q8` 命名的是**约束**的刚度，而不是这一对的约化质量。越过这个界，振荡会一直增大直到 `cgl_phys2d__clamp()` 逐分量接住它——而那并不算救回来，只是把"爆炸"变成"刚体被钉在每步 8 px"。超过约 1024 之后，诚实的答案是 `CGL_PHYS2D_SPRING_RIGID`：不可伸长的连杆是位置问题，不是刚力问题。

**一条由测试找出来的边界。** 上面的等价性只有在**速度上限之下**才精确。`CGL_PHYS2D_MAX_VELOCITY` 约束的是每个**刚体**，而双体弹簧把同一个相对速度一分为二，于是它的相对余量是锚点端的两倍。因此 `phys2d_spring_test` 会追踪峰值速度并断言没有任何刚体触到上限——这把"逐字节相同"变成一个带受检前提的断言，而不是一个只在有时候成立的断言。

### 25.4 刚性连杆

`CGL_PHYS2D_SPRING_RIGID` 用位置投影取代力，此时 `k_q8` / `damp_q8` 根本不读。刚性连杆是**两条**陈述，不是一条：

1. 距离**就是**静止长度——一次松弛沿连杆按逆质量份量移动两端；
2. 沿连杆方向的**相对速度为零**——形状与完全非弹性接触相同，只是沿着连杆而不是沿接触法向。

只解第一条，正是让"刚性连杆"表现得像没有轨道的轨道的那处错误：给刚体一个侧向速度，位置投影会把它带向外侧，速度最终变成径向，刚体就老老实实停在自己的臂端。两条都解，连杆就是一只**摆**——实测：40 px 连杆配 2 px/步切向速度，400 步里半径保持在 2 px 之内，并且扫过一整圈，即它真的在绕、半径也没有蠕变。

刻意只做一次松弛。迭代到收敛需要容差、循环上界，以及关于"不收敛怎么办"的交代，而这个模块每一步的全部预算只有几百微秒。后果被明说出来而不是藏起来：连杆在每步结束时成立，而第三个刚体压在某一端上，可能在下一步又把它顶离静止长度。

由于位置求解跑在接触求解**之后**，连杆**在它被求解的那一步里胜过碰撞**——`phys2d_spring_test` 把一个第三个刚体正好放在被连杆连着的刚体上，然后断言这一步结束时连杆是满足的。

### 25.5 连杆能搭什么、不能搭什么

**哑铃。** 两个刚体用刚性连杆相连，是这个纯圆盘世界最接近胶囊的东西：两个圆盘，圆心距离恒定，各自独立碰撞。

**拖拽到指针。** 这里没有"抓住"（grab）API，也不需要：从被抓住的刚体到**一个由你把位置设成指针的运动学锚点**的弹簧就是标准做法，只有三行，而且给出了让拖拽有物理感的滞后与过冲。锚点和别的刚体一样（`CGL_PHYS2D_FLAG_KINEMATIC`），所以它不接收冲量，约束机制也不需要知道任何新东西。

**哑铃不是胶囊。** 胶囊体是沿**整条长度**碰撞的，而两个用连杆连着的圆盘只在两端碰撞，所以这样搭出来的"胶囊"对短粗的是精确的，对细长的会漏掉中段。这正是第 26 章要解决的问题——两章值得连起来读，因为解法不是"更好的粗筛"，而是看出障碍物本来就不该是一个刚体。

### 25.6 开销

| | 参考配置 |
|---|---|
| 约束池，**默认（`CGL_PHYS2D_MAX_SPRINGS == 0`）** | **0 字节。** 数组、那个 pass 与辅助函数全在 `#if` 里，所以 `cgl_phys2d_step()` 编译出**逐字节相同的指令序列**（用反汇编与上一版逐条比对过） |
| 每条约束 | `sizeof(cgl_phys2d_spring_t)` = **10 字节**，池装 `N` 条时 `cgl_phys2d_t` 增加 `10*N + 2` 字节 |
| 两个可观测计数器 | **无条件占 8 字节 `.bss`**——默认构建唯一付出的代价。在随附的 STM32G431 示例上实测：`.text` 73536（**不变**）、`.data` 16（不变）、`.bss` 32680 -> **32688**（第 28 章把同一个镜像挪到了 `.text` 75180 / `.data` 16 / `.bss` 32720，见 28.5） |
| 约束**代码**（池启用时） | Cortex-M4 上 `-Os` 时 `cgl_phys2d.o` 的 `.text` 从 1386 长到 2230 字节：那个 pass、分配辅助、校验与 API 合计约 **840 字节** |
| 整个特性不被使用时 | 0 字节 text：新 API 符号被 `--gc-sections` 丢弃，这正是 `.text` 停在 73536 不变的原因 |
| 在随附的 G431 构建上启用 8 条约束 | **链接不过**：`region 'RAM' overflowed by 16 bytes`。参考 MCU 还剩 80 字节 RAM，而池要 84。这不是需要绕开的缺陷，而是"为什么默认是 0"的答案：想要约束的工程必须先去腾 RAM（`CGL_PHYS2D_MAX_BODIES`、`CGL_PARTICLES_MAX`、`CGL_CFG_BAND_H` 是三个杠杆，按痛苦程度排序） |

模块对新特性的既定规矩是"不用就零代价"，不妨把本章守住的是哪一半说清楚：**代码**不用时是 0 字节（是实测，不是宣称），而**两个计数器无论有没有人来问都是 8 字节**。这是"每个静默失败都要配一个可观测计数器"那条规矩的价钱，而且只付一次，不是每个特性付一次。

---

## 26. 静态胶囊：从不进入粗筛的墙

第 25 章收尾在那个世界给不出的形状上：真正的胶囊体——沿整条长度碰撞的那种。25.5 节给了理由，而且那是个真理由——粗筛把一个刚体登记在**恰好一个** 8 px 单元里，而跨若干单元的线段会在每个共享单元里被提交给窄相位一次，5 邻域前向扫描没有表达"去重"的办法。

出路不是更好的扫描。是看出网格存在的意义是让**刚体**互相找到，而障碍物根本不是来找东西的那一类。一个关卡只有几堵墙，不是五百堵，所以胶囊**根本不是一个刚体**：它是第二个、很小的静态形状池，它的 pass 是一个带精确 AABB 剔除的刚体循环。重复问题没有被解决——它不再存在。

### 26.1 为什么胶囊不是刚体

两个理由，而且都是结构性的，而不是"这样写更省事"：

1. **它需要一个它给不出的旋转。** 这里的刚体惯量为无穷——它们永不旋转（`cgl_phys2d.h` 开头就写着）。因此被偏心击中的**动态**胶囊没有任何角响应可给，它只会变成一个碰撞体积很怪的圆。**按构造就是静态**的胶囊，才是这个世界能诚实地给出的形状。
2. **它进不了网格**——就是上面那一段。这个旋钮自己的文档把它称作"一个关卡的墙"而不是"可以长大的预算"，正是因为那个 pass 对每个胶囊是 `O(刚体数)`：几个是白送的，一百个说明这个设计需要另一个引擎。

离开网格换来的是一条性质，而不只是省了点开销：圆盘/胶囊这一对每一步被提交给窄相位**恰好一次**，完全不需要任何去重记账，因为一个刚体只活在一个单元里，而那个 pass 对每个胶囊只访问它一次。它换来的另一件事在这个规模的项目里更重要：**现有粗筛、它那 8 px 单元调参、以及 `cgl_phys2d.h` 里那几条参考几何 `_Static_assert` 闸门，一个字节都不用改。** 一个逼你重新推导调参的特性，就是一个重新调过整个仿真的特性。

### 26.2 三个最近特征，以及为什么"垂足"从来不算出来

一个点到一条线段上最近的那一点，只可能是三样东西之一，而它是哪一样决定了接触法向：

| 刚体在线段上的投影位置 | 最近特征 | 法向 |
|---|---|---|
| 在 P0 之前（`dot <= 0`） | 端帽 | 从 P0 指向刚体（一次圆盘接触） |
| 在 P1 之后（`dot >= len2`） | 另一端端帽 | 从 P1 指向刚体 |
| 在两者之间 | 内部 | 线段**自己的垂线** |

只有第三种情形需要投影，而值得留意的是它**不需要**什么：垂足的**位置**。一次接触只需要一个方向和一个深度，别的都不要，所以 `cgl_phys2d__capsule_hit()` 里的代码从不构造 `p0 + t*(p1-p0)`。这不是微优化——在 Q12.4 里那个比例 `t` 要用 `int32_t` 算 `dot * 256`，**任何长于约 180 px 的线段都会溢出**，也就是每一堵全宽的墙都会。对内部接触来说法向**就是**那条垂线，所以代码直接从叉积取（`cross = dx*py - dy*px`，它的符号同时说明刚体在线段的哪一侧），深度取 `|cross| / len`。两个量都不需要那个投影点就能拿到，因此几何是精确的，而不是被一个 Q8 单位向量round 过一道。

长度为零的线段**不是**需要拒绝的退化情形：它就是半径 `r` 的圆，也正是传 `P1 == P0` 的调用者要的东西；它落在端帽那条路径里，两端同点，所以除了"不要除以 `len`"之外不需要任何专门的代码。

### 26.3 一堵墙在数值上就是一个运动学圆

`phys2d_capsule_test` 断言：`P1 == P0` 的胶囊与同半径的 `CGL_PHYS2D_FLAG_KINEMATIC` 圆盘，跑 60 步后刚体**逐字节相同**。这是一条很强的断言——它说的是墙体路径与先前已经测过的圆盘求解器**按冲量逐条对得上**——而让它成立，要求把冲量写成接触求解器自己的冲量式（`j = -vn`，`inv_sum == 256`），而不是代数等价的 `v -= (vn * n) >> 8`。

两者在 `vn * n` 不是 256 的整数倍时差一个 Q12.4 单位，因为算术右移是向负无穷取整的，而每步一个单位**并不**可忽略：它会累积成肉眼可见的不同轨迹。第一次跑这条测试就是因为这个原因失败的——这正是把结论写成断言而不是写成注释的理由。

同一个 pass 里还有两个较小的判断：

- **位置推出在所有位置求解器里排最后**（在接触求解与刚性连杆之后），因为"刚体明显陷在墙里"是观者一眼就看得见的瑕疵，所以让墙说了算。代价是文档里那条"只做一轮松弛"的取舍：被墙顶了一下的刚性连杆会被拉长，直到下一步。
- **运动学刚体被跳过，而不是"求解了但没效果"。** 推出是按逆质量分配的，而运动学刚体的逆质量是 0，所以它本来也不会动；跳过用一行说清了**为什么**——破墙球穿过墙，因为它是那个"破"字——同时把两个最重的刚体挡在内循环外面。

### 26.4 它能搭什么、不能搭什么

**墙、挡板、赛道分隔、俯视图里的斜坡。** 任何形状是"一条粗线"、而关卡不打算让它动的东西。测试套件对此的最后一句话是：四段胶囊围成的封闭盒子把十二个刚体关住 600 步，而"任何一步结束时都没有刚体在墙里"这条不变量是**每一步**都查的，不是只在最后查。

**会动的障碍。** 把它的两个端点重新设一遍；下一步就会读到新姿态，并把此刻被它盖住的东西推出去。那是**位置**搬运：它把刚体推开，但不会把自己的速度传出去，因为胶囊没有速度可传（它不是刚体，求解器也从来见不到它的速度）。需要冲量传递的调用者想要的是一个运动的**球**，不是一堵运动的墙。

**没有胶囊与胶囊之间的接触。** 两堵墙碰不到一起，pass 也不去找：它们是静态的，它们之间的接触没有任何东西可解。

**没有 z。** 和本模块里其他接触一样，障碍活在 XY 平面里，不理会 2.5D 高度。胶囊是俯视图上的障碍物。

### 26.5 开销

| | 参考配置 |
|---|---|
| 胶囊池，**默认（`CGL_PHYS2D_MAX_CAPSULES == 0`）** | **链接时 0 字节。** 在随附的 STM32G431 示例上实测：`.text` 73536、`.data` 16、`.bss` 32688（第 28 章把同一个镜像挪到了 `.text` 75180 / `.data` 16 / `.bss` 32720，见 28.5）——和第 25 章收尾时的那三个数完全相同。比弹簧那一例更强：示例里没有任何代码调胶囊 API，所以 `--gc-sections` 把 **API 函数连同那个拒绝计数器一起**丢掉了（两者都出现在链接器 map 的*被丢弃输入节*清单里） |
| 每个胶囊 | `sizeof(cgl_phys2d_capsule_t)` = **10 字节**，池装 `N` 个时 `cgl_phys2d_t` 增加 `10*N + 2` 字节 |
| **目标文件**里的 API 桩（两种配置都有） | 相对 `HEAD`，`cgl_phys2d.o` 的 `.text` 从 1200 长到 1446 字节，`.bss` 多了 12 字节（三个计数器）。这些就是"拒绝并计数"的函数体，如果调用者真的调了 API，链接进去的就是它们 |
| 池启用时的胶囊**代码** | Cortex-M4（`-Os`）：`cgl_phys2d.o` 的 `.text` 从 1446 长到 **2362** 字节（`+916`），其中 `cgl_phys2d_step()` 自己从 1096 长到 **1512**（`+416`：那个 pass 与窄相位被内联进去了），API、校验与接触辅助合计 **476** 字节 |
| 在随附的 G431 构建上启用 6 个胶囊 | 能链接：`.text` 74196、`.bss` 32752——只剩 16 字节 RAM |
| 启用 8 个胶囊 | **链接不过**：`region 'RAM' overflowed by 16 bytes`（和 8 条弹簧是同样的 16 字节；两个池都要 82） |
| 池为 0 时的 `cgl_phys2d_step()` | 与 `HEAD` **逐字节相同**：`.text$cgl_phys2d_step` 节的 1840 字节，逐字节比对过 |

最后一行才是模块那条规矩真正在说的事，而且它是在目标文件层面查出来的，不是论证出来的：池为 0 时这个 step 的机器码一个指令都没动。这个特性对有 RAM 余量的板子是可用的（上面那条 6 个胶囊的实测说明了到底余多少），而对随附的这块板子代价为零。

---

## 27. 图标与列表：最后两个控件

有了 `cgl_icon` 与 `cgl_list`，框架的控件集就齐了：参考应用画的一切，要么是基于图元的控件（`cgl_panel`、`cgl_label`、`cgl_bar`、`cgl_arc`、`cgl_watch`），要么是六个接收输入的控件之一（`cgl_button`、`cgl_slider`、`cgl_toggle`、`cgl_touch`，以及这两个）。两者各自回答的是前五个没有问过的一个问题，而两个答案都是关于**数据住在哪里**。

### 27.1 图标是掩码，不是位图

这里没有放图像资源的空间，也没有放它的地方：320x172 的 RGB565 屏是 110 KB，而参考 MCU 全部 RAM 只有 32 KB。所以图标是一张 **1 位掩码**——每像素一位，16x16 的字形只占 32 字节 flash——颜色来自控件。这正是一个资源既能当深色栏上的白色图标、又能当禁用行上的灰色图标的原因，也是 `cgl_icon_t` 有的是 `fg` 而不是调色板的原因。

存储约定**就是字体的那套**，刻意且逐字一致（第 17 章）：`byte = row * bytes_per_row + column / 8`，并且**每个字节的 bit 0 是最左边那个像素**。不另发明一种布局有两个理由：一个烘焙器和一个读取器同时服务两者；而一个已经有 8x8 字形表的工程可以直接拿它当图标用，不需要做任何转换。

缩放是"每个掩码像素占整数个像素"，而且**没有重采样**。把 1 位掩码平滑放大必须凭空造出资源里并不存在的灰阶，而这个框架对"软边"的答案是基于几何的 `cgl_blur` 家族（第 23 章），不是一个重采样器。放大后的图标代价是**每个被置位的比特**填一个实心方块，所以它的开销与墨量成正比——一个几乎空白的字形放大 8 倍很便宜，一个实心的不便宜，而 `CGL_CFG_ICON_MAX_SCALE` 把这个范围关上了。超出范围的缩放会被**拒绝并计数**，而不是被钳制：传 0 的调用者想要的是"看不见"，那是 `cgl_widget_set_visible()`，把它悄悄变成 1 会让一个笔误看起来像一个特性。

光栅器作为 `cgl_icon_draw_mask()` 公开。这不是顺手为之：`cgl_list` 会在它自己拥有的行里画一张掩码，而不是每行都挂一个 `cgl_icon_t`（200 个条目的列表不该需要 200 个控件），而一个自己排版的东西不该被逼着重新推导比特序。它和 `cgl_canvas_pixel_blend_q8()` 是同一个道理——那个被公开也是出于同样的理由。

### 27.2 列表的条目不属于列表

`cgl_button_t` 自带标题（每个按钮 `CGL_CFG_BUTTON_MAX_TEXT` 字节 RAM），因为按钮的文字是按钮的属性。列表的行不是：设置列表是 flash 里的常量表，文件列表是运行期构造的。所以 `cgl_list_t` 只持有 `const cgl_list_item_t *items` 与一个计数——**每行 0 字节条目存储**——而 `static const cgl_list_item_t SETTINGS[] = { { "亮度", &ICON_SUN }, ... };` 的代价就是那些标签加一个指针，仅此而已。推论是 `cgl_button` 里渐变指针早就遵守的那条规矩：**数组必须比列表活得久**。

条目集变化的两种情形被区别对待，而这个区别很重要：

| | |
|---|---|
| `cgl_list_set_items(l, items, count)` 传**更短**的列表 | 把游标与视图**钳制**回范围内。刷新后行数变少是正常事，而每次刷新都把游标弹回顶部正是这要避免的缺陷。钳制不是拒绝：没有人要求一件做不到的事 |
| 传 **NULL** 数组而 count 非零 | **拒绝并计数**。"没有行"和"忘了传行"是两句不同的话，而 `count == 0` 才是说前一句的方式 |

### 27.3 它按整行滚动

`first` 是条目下标，不是像素偏移。像素偏移需要每一行都以小数位置重画、每一行的矩形都重新裁剪，而这是一个带高只有四行的渲染器——它还需要一个补间来避免看起来像跳变，于是"半滚状态"就成了页面能观察到的一种状态。整行滚动是**精确的**：`first` 一变，列表就被画在行高的整数倍处，永远如此，而且没有补间可以发表意见（`update` 是 NULL）。

拖动依然感觉连续，因为手指的行程是按**像素**累积的，只有商被用上：一个行高的行程就显示为一行位移，不管它是被多少次小移动送进来的。而可见行数是 `ceil(height / row_h)`，不是 `floor`——60 px 的 frame 装 16 px 的行，显示三整行加第四行的 12 px，而那个第四行**是**够得到的（它是被裁掉，不是不存在）。把它四舍五入掉，就会让列表拒绝滚到一行"用户已经能看到它的顶部"的行。

`cgl_list_select()` 只滚动**刚好能让该行可见**的量，而这正是让上下键走列表保持安静的性质：游标在窗口内时视图不动，走到边缘时正好走一行。测试用精确数字把这两半都断言了。

### 27.4 一个手势，两个意思

触摸列表必须回答"用户是选中了这一行还是滚动了列表"，而一根手指用同一个手势做两件事。规则是按钮那条规则加一条附加款：

- 游标跟着手指**按下**走，而不是跟着抬起。只在抬起时反应的列表，在手指按着的那约 80 ms 里读起来是"这一下没点上"——这就是"活的列表"和"不活的列表"的全部差别；
- `on_select` 在**抬起**时触发，而且只在手指留在按下时那一行内、**并且**总纵向行程不超过半行时触发。

所以滚动永远不会选中任何东西，而一个挪了两像素的点按依然算数。注意这两个阈值之间刻意留出的空隙：**视图**要一行行程才动，而**选中**在半行就被取消，所以两者之间手指已经表态要滚动、画面却还没动。这是对的——画面在手指挣得一行时移动，选中在手指表明意图时取消。

同一个 pass 里还有两个较小的判断：拖动在列表两端**钳制**并在手指回来时恢复，因为锚点是按下那一刻的滚动位置而不是被钳制后的位置；而 `drag_y` 兼作"按下时是哪一行"，因为一个还没滚动的**手势**不可能改变过 `first`——这正是这套仲裁不需要第二个字段的原因。

### 27.5 按键是页面的事，触摸是控件的事

框架没有键码。`cgl_event_t::key` 是一个裸下标（"单键板上恒为 0"），下标 3 是什么意思由板级移植层和页面决定。为了让列表看起来自洽而在这里发明一个 `CGL_KEY_UP`，等于把某块板的键位图放进框架——而把 `CGL_EV_KEY_DOWN`/`KEY_UP`（它们的意思是**同一个键**的按下与抬起）重载成"下移/上移"，会让单 OK 键的板子坏掉：那个列表会在每次按键时移动。

所以列表**完全不消费按键事件**（测试断言一次 `KEY_DOWN` 原样返回未被处理），转而提供三个函数，由页面在自己的 `on_event` 里调用：

| | |
|---|---|
| `cgl_list_move(l, ±1)` | 下移/上移一行；没有游标的列表先认领一个，所以第一次按下落在某一行上，而不是落空 |
| `cgl_list_move_page(l, ±1)` | 一屏，用 `cgl_list_visible_count()`——这正是那个函数是公开的原因 |
| `cgl_list_activate(l)` | "用户按了 OK"：为当前游标触发 `on_select` |

因此 `focused` 存在是因为**外观**，不是因为输入：聚焦的列表把游标画成实心条，未聚焦的按框架自己的"半程混合"朝普通行淡化——就像桌面列表在窗口失活时把选中项变灰。这与 `cgl_button` 说"焦点标志归页面管"时描述的是同一套职责划分。

而 `on_select` 属于用户，和 `cgl_slider` 的 `on_change` 完全一样：`cgl_list_select()` 从不触发它，`cgl_list_activate()` 总是触发。一个在进入时恢复上次选中项的页面，绝不该让自己的处理器因为"恢复状态"这个副作用而跳到别处去。

### 27.6 开销

| | 参考配置 |
|---|---|
| `sizeof(cgl_icon_t)` | 每个图标控件 **104 字节** RAM（其中 48 是 `cgl_widget_t` 基类） |
| 一张图标**掩码** | `width * ceil(height / 8)` 字节，在 **flash** 里——16x16 的字形是 32 字节。任意多个控件共享，不做任何拷贝 |
| `sizeof(cgl_list_t)` | 每个列表 **160 字节**，**与它有多少行无关**：行是调用者的数组 |
| 一个列表**条目** | `sizeof(cgl_list_item_t)` 在 32 位目标上是 8 字节（一个文字指针加一个可选掩码指针）；表写成 `static const` 就在 flash 里 |
| **代码**，Cortex-M4（`-Os`、`-ffunction-sections`） | `cgl_icon.o` 689 字节 `.text`，`cgl_list.o` **2413** 字节——列表是框架里第二大的控件（仅次于 `cgl_watch`），因为行排版、滚动条算术与触摸仲裁都在它里面 |
| 整个特性不被使用时 | 0 字节：参考应用里没有任何代码调这两个控件，所以 `--gc-sections` 把它们连同 `cgl_icon_rejected()` / `cgl_list_rejected()` 一起丢掉。在随附的 STM32G431 示例上实测：`.text` 73536、`.data` 16、`.bss` 32688（第 28 章把同一个镜像挪到了 `.text` 75180 / `.data` 16 / `.bss` 32720，见 28.5）——和第 25、26 章收尾时的三个数完全相同 |

两个计数器，它们遵守的是**模块**那条规矩而不是控件那条：`cgl_icon_rejected()` 与 `cgl_list_rejected()` 就是"我的控件把我忽略了"这个数——在目标板上，那是一次没人能下断点的按键。

---

## 28. 组合转场、转场中途反向、演示页，以及帧预算的一次实测

### 28.1 转场是一个描述符，不是一个枚举

十个转场类本来就已经是两个问题的**乘积**——页面往哪个方向动（slide / cover），以及它到
底动不动、还是发生形变（genie / S / fade）——而每加一句"顺便再淡一下"都会把这个乘积再
乘一次。六种运动乘两种淡出就是六个新 `cgl_trans_t`、六个新 `duration_ms[]` 格、六个新
`ease[]` 格，以及布局 pass 里的六条新分支；而 `CGL_TRANS_COUNT` 是导航器要**用 RAM** 付
的那张表，而这块板只剩 80 字节。

所以组合做成了**描述符**，淡出做成了**通道**：

```c
typedef struct {
    uint8_t trans;   /* cgl_trans_t：几何通道                     */
    uint8_t fade;    /* cgl_fade_t：一个**独立**的通道            */
    uint8_t ease;    /* cgl_ease_t，或 CGL_PAGE_FX_KEEP_EASE       */
    uint16_t dur_ms; /* 或 CGL_PAGE_FX_KEEP_MS                     */
} cgl_page_trans_spec_t;

bool cgl_page_nav_request_spec(nav, CGL_NAV_PUSH, page, &spec, arg);
```

它的代价是运行中那个转场里的一个字节，加上布局 pass 里的一次判断；换来的是所有组合都
免费：slide + fade、cover + fade、genie + fade。描述符会被**拷贝**进导航器（调用者的描述
符通常是栈上的临时量，而请求要活到下一帧边界）。

三段回退的顺序形状不变——页面自己的声明仍然优先，因为是"页面在动"，而
`cgl_page_trans_cfg_t` 是页面对自己的陈述；描述符是**调用者**对这一次导航的陈述：

| 字段 | 顺序 |
|---|---|
| `trans` | 页面声明 -> **本描述符** -> 按动作取默认 |
| `ease` | 页面声明 -> **本描述符** -> `nav->ease[]` |
| `dur_ms` | 页面声明 -> **本描述符** -> `nav->duration_ms[]` |
| `fade` | 只来自本描述符（见下） |

WARNING：`fade` 刻意**没有**页面声明那一侧。加一格就要撑大 `cgl_page_trans_cfg_t`，而
**每个页面对象都要为 `enter` 与 `leave` 各付一次**——应用里每个页面两个字节，换一个多数
页面永远不用的通道。想要淡出的页面声明 `trans = CGL_TRANS_FADE` 就够了，它就蕴含了这个
通道；更复杂的组合在调用点现场拼。

于是 `CGL_TRANS_FADE` 不再是一条**分支**：它就是"通道开着、且没有运动"，`nav__start()`
一行就把它映射到 `t->fade`。它原来那条分支已从 `nav__layout()` 里整个消失，而行为逐像素
不变——斜坡的中点仍然是全不透明，页面交换仍然发生在谁也看不见的地方。

### 28.2 转场可以中途反向

页面开始进入后的 300 ms 里，用户完全可能已经改主意了；而两个显然的答案都是错的：忽略这
次按键读起来就是"按键坏了"，而"先把旧转场跑完再开始第二个"会为一次按键播两段动画。

所以导航器**把正在跑的那个转场反向播放**：

*   输入锁只留**一个洞**——`PUSH` 在飞时的一个 `CGL_EV_BACK`（`cgl_page_nav_event()`）。
    其他一切照旧被丢弃，包括 `POP` 期间的 BACK：撤销一次 POP 意味着重新进入一个已经被销毁
    的页面。
*   补间被**从当前位置重新瞄准**到 0。于是翻转瞬间的几何是**构造性地**连续的——同一个进
    度交给同一个函数求值——这正是测试可以**零容差**断言的那条性质。
*   它回到 0 时，这次导航是**被撤销**而不是被完成：`nav__abort()` 是 `nav__apply()` 某个
    分支加上 `nav__finish()` 对应分支的镜像。撤销一次 PUSH 就是一次 POP 该做的事，生命周
    期一并算：`on_resume(from)`、`on_exit(to)`，然后 detach 并销毁。撤销一次 POP 之所以
    可行，正是因为 POP 只在转场**结束时**才销毁它的页面——这同时也是"跑完的 POP 不可反向"
    的原因。
*   `REPLACE` 刻意不可反向，那种请求回退到老行为（先跑完，再提交）。"半个替换"不是一个值
    得为它开第二条代码路径的状态。

`cgl_page_nav_transitions()` **不**计入一次反向；`cgl_page_nav_reversals()` 计入。这就是
"为什么我的转场计数比按键次数少"的答案。

WARNING，而且值得说精确：**位置**对任何曲线都连续，但**速度**只有 `CGL_EASE_LINEAR` 连
续。反向那一段复用了去程的曲线，所以一条三次曲线倒着出来并不是它正着进去的镜像。要做镜像就
需要第二张曲线表和一套逐曲线的镜像规则，只为消掉一道眼睛读作"它掉头了"的折角——而那正是
真实发生的事。

### 28.3 淡出为什么必须是通道（带渲染器给出的答案）

真正的交叉淡化——用变化的权重混合两个页面——需要一整屏的第二缓冲，而这个框架没有（那正是
带渲染的意义）。通道是**顺着**这个约束做的：斜坡是一条三角形，恰在中点达到全不透明，所以在
"看得见的页面被换成另一个"的那一刻，屏幕是**纯背景色**。交换不是被混合掩盖掉的，它发生在
没有任何像素能暴露它的地方。

### 28.4 演示页，以及给它们把关的开关

三个演示页，外加打开它们的那个子菜单
（`examples/common/App/app_page_{gallery,fx,rigid,showcase}.c`），统一由应用开关
`APP_FX_SHOWCASE` 把关：

| 页面 | 它在面板上放什么 |
|---|---|
| `gallery` | `cgl_layout` 摆五个槽位、一条四色标渐变、一个软边、带内模糊、一张 `cgl_shadow` 卡片、列表、滑条、开关，以及三个图标（其中一个禁用） |
| `fx` | 三个发射器（带速率的火焰、扫动的辉光喷泉，以及一个**速率 0**、只能由 `cgl_emitter_emit()` 填的爆发）、一块垂直渐变天空，还有一个把闭环走完的手势识别器：脚本手指 -> TAP -> 在**触点**炸开 |
| `rigid` | 四条**胶囊**围成的围栏、在里面弹跳的六个球、一个**刚性连杆**单摆、一组软弹簧**拖拽群**（它的运动学锚点由页面扫动），以及由按键切换的世界**时间缩放** |
| `showcase` | 子菜单本身——一个 `cgl_list`，于是"有多少条目"不再是排版问题——它用**组合**转场（slide **并且** fade）打开另外三个 |

关于它们有三件事值得写下来，因为每一条都是关于**框架**而不是关于演示的事实：

1.  **两块板都没有触摸屏**（一个按键，PC13——见 `board_key.h`），而这一颗按键的时间轴比"短按 /
    长按"更具体：`KEY_DOWN -> （600 ms）KEY_LONG + CGL_EV_BACK -> （200 ms）KEY_REPEAT ...`。
    也就是说端口把长按转成"返回"，导航器凭它把**被压入的页面**弹掉——而第一个自动重复要 800 ms
    才到。于是被压入的页面**收不到** repeat，"长按滚动"在这块板上不存在（28.6 把这条量了出来，
    也写清了那两个演示页现在各自怎么用它）。手势识别器喂的是**脚本手指**；它分辨不出脚本和面板，
    页面也如实这么写。
2.  **拖拽配方不需要任何 API。** 手册 25.5 写得清楚：抓住拖动就是从被抓住的刚体拉一根弹簧
    到"位置被设成指针的**运动学锚点**"；rigid 页做的正是这件事，只是指针来自页面而不是手
    指。
3.  **刚性连杆会漏能量**，而演示是绕过它而不是掩盖它。那个约束是一趟**位置投影**：每一步
    积分器沿切线把半径拉长 `v^2 / (2r)`，而拉回来的功并不还回去。摆幅因此在约 800 步内衰减
    到三分之一（回归测试断言的是**刚发射**时的摆幅与**长度**，并写明这一点），所以页面每五
    秒重新发射一次单摆。迭代求解器能修好它；而一个整步预算只有几百微秒的模块不会为一个演示
    去买一个。

开关和另外两个一起住在 `app_fx_config.h` 里，由每个板级工程文件决定：

| | `APP_FX_SHOWCASE` | 还需要 |
|---|---|---|
| STM32G431（128 KB flash / 32 KB RAM） | `0` | —— |
| STM32H563（2 MB flash / 640 KB RAM） | `1` | `CGL_PHYS2D_MAX_CAPSULES=8`、`CGL_PHYS2D_MAX_SPRINGS=8` |

那两个池参数是**布局**开关（它们改变 `sizeof(cgl_phys2d_t)`），所以它们属于工程文件而不是
某个页面的源码；而 `app_fx_config.h` 会在开关与参数不一致时用 `#error` 直接拒绝构建——
"undefined reference to `cgl_phys2d_capsule_add`"只会报出一个函数名，而不是某人忘掉的那个
旋钮。

### 28.5 实测开销

| | 参考配置 |
|---|---|
| 组合描述符 + 中途反向，**无条件** | Cortex-M4（`-O2`）上 `cgl_page.o` 的 `.text` 增长约 **1.6 KB**：固件从 `.text` 73536 变为 **75180**。`nav__try_reverse()` 被内联进 `cgl_page_nav_frame()`（1584 -> 2804 字节），`nav__abort()` 内联进 `nav__finish()`（200 -> 516） |
| 同一特性的 RAM | 约 **28 字节**：`cgl_page_nav_t` 里那个待用描述符、它的"有没有"标志与计数器（`fade` / `reversed` 两个字段落在既有填充里，不花代价），加上四个新页面链接的 16 字节。`.bss` 32688 -> **32720** |
| 小板上 `--gc-sections` 丢掉了什么 | 四个页面本身（map 里 `.text` / `.data` / `.bss` 全是 **0x0**）、`cgl_emitter_view_draw_band()`、`cgl_phys2d_capsule_add()`，甚至连新 **API** 符号 `cgl_page_nav_request_spec()` 都丢了——但**没有**丢掉反向那套机制，因为它从 `cgl_page_nav_event()` 可达，因而被保留。这就是为什么第 28 章要花小板的字节，而第 21..27 章一个字节都不花：那些是**模块**，这一章改的是**导航器** |
| 演示页，H563 开启时 | 链接通过：`.text` **137928**、`.data` **16**、`.bss` **57240**（`verify_firmware_build.ps1 -Board H563`，该脚本已经从工程文件里读列表与宏了）。28.6 那一整轮改动（三个页面的按键模型、粒子页的背景、三个发射器建色标的顺序）把这个数从改动前的 137892 挪到 137928，也就是 **+36 字节 `.text`**——其中 4 字节是构建脚本改成读工程文件后的源文件顺序，不是代码。大头仍然是 rigid 页那个 `cgl_phys2d_t`（参考池下 13 KB）和粒子页的三个 2 KB 发射器池 |
| 演示页，G431 关闭时 | 就是上面那些数，而且这一轮**逐字节不变**（`-Board G431` 前后都是 75180/16/32720）；开关正是让它在 32 KB 的片子上成为可能的东西 |

如果小板的哪一天真的需要回那 1.6 KB，出路还是老一套：给 `nav__try_reverse()` /
`nav__abort()` / 描述符 API 加一个 `CGL_CFG_*` 开关。今天没加，是因为 G431 上 flash 并不
是稀缺资源（128 KB 用了 75 KB），而"中途反向"是**行为**上的改进、不是让构建去挑选的功能
——但这段实测记在这里，好让这个决定可以凭一个数字而不是凭一个意见推回去。

### 28.6 帧预算：粒子页那次"卡"，以及它是怎么量出来的

演示页第一次上手就带回来两条报告——"Gallery 里的按钮按不动"、"Particles 非常卡、进出的动画
也卡"——两条都不是靠读代码能结案的。所以这一轮配了一件**测量工具**：
`tests/perf_host_test.c`（CMake 目标 `perf_probe`，故意**不**注册进 CTest，因为它不断言任何
东西、只印一张表）。它把三件事变成数字：

- 用**真实导航器**把页面压进去（转场、淡出、反向都在），而"面板"是一个只数像素、什么都不拷的
  桩驱动：每帧推出去的像素数就是总线的代价 `px × 16 / f_spi`，**与宿主无关**，因为那是算术；
- 用与呈现器**同一段循环**（每个带一条 320×4 的画布、裁到该带）跑每个画笔，于是"径向渐变"可以
  和"线性渐变"在**同一个矩形**上比；
- 用 `CGL_WF_VISIBLE` 一次藏一棵子树再重测，于是"这一帧的 CPU 是谁花的"是个答案而不是个猜测。

**第一条结论不在任何页面的源码里，而在按键的时间轴上。** 端口给出的完整时间轴是

```
KEY_DOWN --600 ms--> KEY_LONG + CGL_EV_BACK --200 ms--> KEY_REPEAT ...
```

**自动重复在长按之后，不在之前**，而端口把长按转成那条合成的 `CGL_EV_BACK`，导航器在
`cgl_page_nav_event()` 里凭它把栈弹掉：一个**不在栈底**的页面在 600 ms 就已经离开了，它需要
的第一个 `KEY_REPEAT` 却要 800 ms 才到。也就是说**被压入的页面根本用不了 repeat**。Gallery
与 showcase 此前都把它当功能写着（一个在注释里、一个在代码里），实际一次都没跑过——而这正是
"按钮按不动"的真正原因：轻触本来是留给**聚焦控件**的，这两个页面却谁都没有设过焦点，于是
`KEY_UP` 落进控件树之后没有任何控件接它。

现在的分工：

| 事件 | gallery | showcase |
|---|---|---|
| `KEY_UP`（< 600 ms） | 游标走一行（环形），且**不消费** → 同一个释放继续进控件树，聚焦的按钮真的被按下、`on_click` 翻转开关 | 打开游标所在的条目 |
| `on_resume` | —— | 游标前进一格 |
| `KEY_LONG` / `BACK` | 不消费 = 退出 | 不消费 = 退出 |

showcase 的游标为什么靠 `on_resume` 走：它不能吃掉 `BACK`（那会让页面永远出不去），也不能靠
repeat（上面那条时间轴），于是每被交还一次屏幕就前移一格——"打开高亮的那一个，回来时下一个高亮"。
三个演示页因此一个按键都能到，而"轻触打开高亮项"这条用户默认规则始终成立。两页的按键模型现在由
`tests/showcase_host_test.c` 断言，包括"两次轻触 = 开关开又关"——走的是框架自己的按键路径
（`cgl_widget_dispatch_event`），而不是直接调回调。

**第二条结论是带渲染器的代价模型**，它解释了同一段绘制代码为什么在这块屏上会贵 38 倍：

> 一个控件每帧被画的次数 = 它落进的**受损带**数。一块覆盖整个视口的画笔因此每帧要计 38 次，
> 而粒子页每一步都把三个发射器层标记为受损，也就是整屏。

于是"背景用哪种渐变"从一个审美问题变成了一个数量级问题：

| 一块屏幕（43 带）上的画笔 | 描到的像素 | 宿主 ms | 相对平铺填充 |
|---|---|---|---|
| 平铺填充（下限） | 46176 | 0.005 | 1× |
| 垂直线性渐变 | 46176 | 0.16 | 45× |
| **径向渐变 r=150（原来的背景）** | 41762 | **1.77** | **497×** |
| 软边圆盘（脚本手指，r=7 f=6） | 249 | 0.009 | 3× |
| 径向 + 两个晕（gallery 卡片） | 2525 | 0.09 | 25× |
| 整屏混合（转场淡出，50 %） | 55040 | 0.21 | 60× |

径向渐变每**像素**要一次整数开方、一次除法和一次色标行走；线性渐变每**行**只要一次采样。粒子
页原来的背景是一块半径 150 的径向渐变（覆盖整个视口），还要在 38 个带里各画一遍：

| 粒子页（宿主 ms/帧） | 修前 | 修后 |
|---|---|---|
| 稳态 | 1.4 – 2.2 | **0.22 – 0.25** |
| 进场（组合转场 slide+fade，16 帧） | ~2 | **~0.3** |
| 退场（POP 默认的**吸入**转场，19 帧） | 均值 39 – 48，最差 **157** | **~0.3**（最差帧 0.93） |

退场那一列带出第三条结论，也是这一轮最值钱的一条：**POP 的默认转场是"吸入"，也就是一套 warp
（重投影）**，而在 warp 下逐像素画笔的行走范围不再受目的带约束——同一块径向渐变从 1.77 ms
变成 **144 ms 一块屏（8326× 平铺填充）**；换成线性渐变后是 0.21 ms（12×）。这个悬崖**没有**被
修：它属于 `cgl_gradient` 与 `cgl_warp` 的边界语义，得单独做、单独测。但随附页面里已经没有任何
代码踩在它上面——径向画笔如今住在 gallery 的卡片里（169×50，八分之一块屏），那是它唯一的用武之地。

同一台仪器还抓出了这一页的**第二个**毛病，而且它是因为"代价"才露头的：C 段那张"按子树拆开"的表里，
三个发射器层的代价是 **~0.00 ms**——真实、也是一个症状。三个发射器各自把色标（ramp）建在**安装描述符
之前**，而描述符里就存着色标（`stop_count` + `stop[]`），`cgl_emitter_set_desc()` 会把整个结构体覆盖掉：
`stop_count` 回到 0、每个粒子采样出的 alpha 都是 0，于是**一整池活粒子一个像素都不画**。页面自己的测试
断言的是"有粒子活着"——它仍然成立（数字对、画布空），所以那条断言看不见这个 bug；现在它改成两处更
靠外的东西：引擎直接画一遍要 > 0 个像素，以及把三层藏掉再画一遍、两幅图必须**不一样**（实测 381 个
像素变化）。修完这一处，粒子才真的出现在面板上。

修完之后的粒子页**是总线受限的**，而这正是它该待的位置：每帧 49 173 像素 = 62 MBits/s 上的
**12.69 ms**，16.6 ms 预算剩下的部分才留给 CPU（0.3 ms）和其余一切。整块屏一帧是 **14.2 ms**
（G431 那颗 42.5 MBits/s 的 SPI 上是 20.7 ms——那块板永远做不到 60 fps 的整屏刷新，这个数也是
这么算出来的）。`board_lcd.c` 里那句"BR=/8 -> 31 MBits/s"是上一版 `.ioc` 的遗留，一并改成了
62，因为帧预算正是围着它算的。

复现（同一条命令在两块板上都成立，`-Board` 决定用哪个工程文件）：

```
cmake -B build/host -DCYTGL_BUILD_TESTS=ON
cmake --build build/host --target perf_probe
./build/host/perf_probe

pwsh -File tools/verify_firmware_build.ps1                  # G431
pwsh -File tools/verify_firmware_build.ps1 -Board H563      # H563
```

---

---

## 29. 图片：flash 常驻资产、带绑定光栅器与帧序列

### 29.1 先算账：图片是 flash 预算，不是 RAM 预算

一个 320×172 的 RGB565 屏幕是 110 KB，而参考 MCU 只有 32 KB RAM。**图片因此不能"加载"**：`cgl_img_t` 是一个指向 `static const` 表的 **POD 描述符、零生命周期**，光栅器逐像素当场解码。

```
cgl_img_t ──► const uint8_t *data   （flash，static const）
           └─► const cgl_color_t *pal （PAL8 专用）
```

这带来一个和本仓库其它结论一致的结果：**图片模块没有 `CGL_CFG_IMAGE` 开关**。`libcytgl.a` 只在有人引用 `cgl_image_*` 符号时才拉进 `cgl_image.o`，`--gc-sections` 再丢掉其余部分。实测（见 29.9）：G431 工程 `APP_FX_IMAGE=0`，`text` 只因为导航器那一个字节（见 29.8）多了 44 B，map 里所有 image 段的地址都是 `0x00000000`。

真正需要预算的是**资产本身**，而它的数字完全由你烘焙的格式和尺寸决定：

| 格式 | 字节/像素 | 80×80 | 内循环做的事 |
|---|---|---|---|
| `CGL_IMG_RGB565` | 2 | 12 800 | 直接 store（可选跳过颜色键） |
| `CGL_IMG_COV8` | 1 | 6 400 | `blend(dst, ink, cov)`，cov=0 跳过 |
| `CGL_IMG_PAL8` | 1 | 6 400 + 调色板 | 查表 store（可跳过索引 `key`） |
| `CGL_IMG_MASK1` | 1/8 | 800 | 位为 1 则 store `ink` |

四种格式不是同一种东西的四种写法，而是**四种真正不同的内循环**——这也是 `fmt` 是枚举而不是 `bpp` 字段的原因。

### 29.2 `COV8`：本框架最该用的那一种

`COV8` 把一张灰度画变成 **8 位覆盖度 + 一个运行时才决定的墨色**。同一张表于是能当白精灵、能当琥珀精灵、也能当禁用行里的暗精灵。

它就是 `cgl_icon` 的想法，只不过 `cgl_icon` 只能有一位，而 `COV8` **保留了 1 位掩码必须扔掉的抗锯齿边缘**。白线黑底的线稿正好是这个形状。

一条必须写下来的语义：**覆盖度 255 是"完全不透明"，而且是一次 store 不是一次混合**。覆盖度字节是 0..255，和每一种图像格式的 alpha 一样（PNG、GIF），所以 255 必须意味着不透明。若把它送进 `cgl_color_blend_q8(dst, ink, 255)`，算出来是 `(dst*1 + ink*255) >> 8`，也就是**让 1/256 的底色从资产自称"实心"的像素里透出来**。深色面板上看不出来，代价是"实心精灵并不实心"这句话没法成立，而"墨迹面积恰好是 `w*h*scale²`"这条断言也就没法验了。顺带的收益很好：实心美术走 store 快路径，只有抗锯齿边缘才混合。

注意框架自身的覆盖率是 0..**256**，所以这是全仓库唯一一处需要把两套约定显式对齐的地方。

### 29.3 烘焙：`tools/mkbmp.py`

`mkbmp.py` 是这个契约的**离线那一半**：所有有损的决定都在 PC 上做一次，而不是在一块负担不起的 MCU 上做。它和 `mkfont.py` / `mklogo.py` 遵守同一条家规：**只用标准库**（PNG 解码靠 `zlib` + `struct`，约八十行），输出一条**头文件**而不是一个编译单元（这个仓库的固件构建按**目录列表**收集源文件，不在列表里的文件根本不会编译），并把**生成命令行**写进文件里。

```bash
# 一张可着色精灵，按显示尺寸（而不是原始尺寸）烘焙
python tools/mkbmp.py --in logo.png --format cov8 --cov-from luma \
                      --scale 2 --name logo --out App/logo.h

# 14 帧动画长条，外加一个可以直接看的 PPM 预览
python tools/mkbmp.py --in "frames/*.png" --strip --format cov8 \
                      --cov-from luma --name astro --preview build/astro.ppm \
                      --out App/astro.h

# 4×4 图集 keyed 掉一种颜色
python tools/mkbmp.py --in "icons/*.png" --atlas 4x4 --format pal8 \
                      --key ff00ff --name icons --out App/icons.h
```

**按显示尺寸烘焙是整个工具里最大的那根 flash 杠杆**：80×80 的原图按 40×40 显示，`COV8` 就是原尺寸的四分之一。缩放**只支持整数倍**，因为光栅器也只支持整数倍（`cgl_icon` 是同一条约定）——分数缩放会让工具和固件对"什么是一个像素"产生分歧。

**先量化再决定透明**。工具先把像素量化到 RGB565（用的就是 `CGL_RGB565` 那几个掩码），然后才判断颜色键。反过来做（先判透明、再量化）正是边缘像素与键色差一级、于是长出一圈一像素光晕的原因。

### 29.4 整数缩放：竖向那一半是最容易漏掉的地方

`scale` 是"每个源像素几个屏幕像素"，上限 `CGL_CFG_IMAGE_MAX_SCALE`。没有插值：重采样一张位图必须发明资产里并不存在的中间色，而框架对软边的回答是几何式的 `cgl_blur` 一族，不是重采样器。

代价与规则同 `cgl_icon`：**每个源像素一个 `scale × scale` 实心块**。而"实心块"这件事有一条只在**目标行**遍历下才成立的写法：

> 目标行 `dy` 反查源行 `dy / scale`，每个目标行独立走一遍。

反过来按**源行**遍历——也就是字体光栅器和圆弧光栅器天然的做法，因为对它们而言一个源行确实落到一个目标行——会在每 `scale` 个源行里只画 **1** 个目标行，于是 `scale × scale` 的块只在水平方向放大、竖直方向**完全没放大**。scale 2 时是一半墨量，scale 5 时是五分之一，而画面**看起来仍然像那张图**，只是被压扁了——这类缺陷会被归咎到资产头上。`tests/image_host_test.c` 用"墨迹面积恰好是 `w*h*scale²`"把它钉住，第 1 节再用同一张图的 scale 1/2/3 钉住带接缝。

`cgl_canvas_src_window()` 的绑定在这里不是优化而是前提：一条 4 行的带只画得到 4 行，不绑的话 80 行的图每帧要走 43 遍，也就是画 80 行要走 3440 次行遍历。

### 29.5 子矩形视图：一个表，两个用途

`cgl_img_t::stride`（每行多少像素）与 `w` 分开，是为了 `cgl_img_sub()`：它给出的**视图**和源图共用同一个 `data` 指针加偏移，**不复制一个像素**，于是一张 22 400 B 的长条既能当动画图集、又能当静帧用，只多 32 B 的描述符。

这个字段是被一次真实的 bug 逼出来的，而且它的症状极难辨认：14 格的条带里取第 2..13 格，视图宽 12 格而表的每行仍然是 14 格；用 `w` 去索引行，**每行错位一格**——在 80 px 的精灵上那是一道斜向的涂抹，看起来像"资产有问题"。

`MASK1` 还有一条格式本身的限制：**视图左边必须落在字节边界上**。该位序没有字节内的子偏移，一个从半个字节开始的精灵需要把整张表移进 RAM，所以它被**拒绝并计数**。

### 29.6 颜色键：每像素零字节的透明

给每个像素加 alpha 会让每张 `RGB565` / `PAL8` 资产翻倍，并在热循环里多一次乘法。替代方案是点明**一个**值表示"别动目标"——就是八十年代每个 LCD 控制器都有的颜色键技巧——它在描述符里花**一个标志位加一个字，零字节每像素**。

`PAL8` 的键是一个**调色板索引**而不是颜色；`COV8` 和 `MASK1` 根本不需要它，它们的"没有墨就是透明"。

### 29.7 帧序列：`cgl_sprite`

"会动的精灵"是单个资产表达不了的第一件事，而最省事的写法——N 个 `cgl_image_t` 控件、页面每帧换资产——要付 N 个描述符**并且**每次换索引就让整帧失效。

`cgl_sprite` 只持有**一个指针**和一个 `uint16_t` 索引，格子矩形在 `draw` 里现算：

```c
cgl_sprite_init(&sp, "sp", frame, CGL_COLOR_AMBER, CGL_CFG_BG_COLOR);
cgl_sprite_set_sheet(&sp, &img_anim_img, 40u, 40u);   /* 只有格子尺寸是调用者要说的 */
cgl_sprite_set_frame_ms(&sp, 70u);
cgl_sprite_set_pingpong(&sp, true);
cgl_sprite_set_playing(&sp, true);
```

**帧数是推导出来的**（`sheet->w / cell_w` × `sheet->h / cell_h`），因此不可能与资产不一致。格子尺寸**除不尽**条带时被**拒绝并计数**，而不是钳位：1120 px 的条带配 90 px 的格子会静悄悄变成 12 帧而不是 14 帧，动画看上去完全正常、只是少放了两帧——一个**看起来合理但是错的**帧数正是这套计数器存在的理由。

它用的是一个朴素的毫秒累加器而不是 `cgl_anim_t`：帧时钟没有缓动曲线要表达，而那个补间是 24 B RAM，这个控件花掉它只为算 `elapsed >= frame_ms`。`frame_ms == 0` 表示"每次 `update` 走一帧"，这让控件**不带时钟就可测**：主机测试调 N 次 `update()` 就落在第 N 帧。

### 29.8 一处框架改动：长按带来的 BACK 归谁

这一条和图片无关，但它是在做这一章的过程中**测出来的**，因此记在这里。

参考板把一次长按表达成**两个**事件：`CGL_EV_KEY_LONG`，紧接着 `CGL_EV_BACK`（`port__poll_input()`）。导航器在 `depth > 1` 时**自己**处理 BACK、在把事件交给页面**之前**就返回。于是一个想"长按进入"的页面，它请求的 PUSH 会被同一个手势带来的 BACK 顺手丢掉。

主机上量出来的原状（`tests/showcase_host_test.c` 第 B2 节，把子菜单按固件那样推到另一个页面之上、喂给它端口真实产生的那一串事件）：

```
depth 2: 长按 -> pending=1，紧随其后的 BACK -> depth 1，顶层是下面那个页面
```

也就是**什么都不打开，还顺手把你踢回上一层**。最初用一个字节修的：`cgl_page_nav_t::long_handled`——**消费了 `KEY_LONG` 的页面，同时拥有随它而来的那个 BACK**。**那个字节现在没有了**，因为它治的是症状。`CGL_EV_KEY_DOUBLE` 从旁边绕开了整件事：双击在 `board_key.c` 里识别——那一层本来就拥有全部时间信息——并且作为**一个**事件到达，它

* **前面没有 `CGL_EV_KEY_UP`**：第二次释放是**替代**那个 UP 而不是跟在它后面，所以一个把 UP 当动作（"移动光标"）的页面，不会因为一次双击把那个动作执行两遍；
* **后面也没有 `CGL_EV_BACK`**：根本没有东西留给导航器重新解释成"离开"。

一个事件就是它字面上的意思，在任何栈深度成立，导航器**不需要任何状态**。showcase 子菜单用的就是它，而那里的一次长按现在表示"离开"，和其它每一页一样。

代价是**页面里**的一个字节：双击中间那个 UP 是货真价实的一次点击、真的会把光标挪一格，所以要打开的是它**之前**那一行（`app_page_showcase_t::tap_prev`）。

检测器本身由 `tests/board_key_host_test.c` 钉住，包括"一次完整双击恰好是 `DOWN, UP, DOWN, DOUBLE`"。

### 29.9 演示页与两个工程

`examples/common/App/app_page_image.c` 把同一批美术用**四种格式**并排放：三张 80×80 的 `RGB565` 静帧、一条 14 帧的 `COV8` 长条在播、以及 40×40 的 `COV8` / `MASK1` / `PAL8` 三张对照卡。按键在四种墨色之间循环，屏幕上的状态行报帧号、墨色名，以及**由五个描述符的 `bytes` 字段实算**出来的资产字节数（硬写一个"47.9 KB"在屏幕上的数字，会在第一次有人按别的尺寸重新烘焙时开始说谎，而且没有任何东西会提示）。

这一页由 `APP_FX_IMAGE` 门控，理由是 **flash 而不是 RAM**：五个资产合计 **49 800 B**，和 G431 那个工程 75 296 B 的 text 挤不进 128 KB；H563 工程（2 MB flash / 640 KB RAM）构建它。它从 **showcase 子菜单**进入而不是主菜单——主菜单的行距是手算的，而且代码里已经写明它在六行就到头了（第 28 章）。

固件体积实测（`tools/verify_firmware_build.ps1` 的 bash 复刻，同 flags 同源集）：

| 工程 | `APP_FX_IMAGE` | text | data | bss | 备注 |
|---|---|---|---|---|---|
| STM32G431（128 KB flash / 32 KB RAM） | `0` | 75 296 | 16 | 32 720 | bss 与上一版**持平**：删掉的 `long_handled` 那 1 B，正好抵掉按键状态机新增的 `click_armed` + `click_ms` |
| STM32H563（2 MB flash / 640 KB RAM） | `1` | 193 596 | 16 | 58 136 | bss **少 16 B**（同上，且 `doubles` 计数器是 `uint16_t`） |

两页都可测：`tests/image_page_test.c` 在主机上用 `APP_FX_IMAGE=1` 编译这个页面并把它**当成固件那样接进导航栈**，因此"页面能被打开"这件事本身也是被断言的。

---
## 附录 A 公共头文件与职责索引

| 头文件 | 职责 | 主要标识符 |
|---|---|---|
| `cytgl/cytgl.h` | 单一入口：一次包含引入全部公共 API；同时定义版本宏 | `CGL_VERSION_MAJOR/MINOR/PATCH`、`CGL_VERSION_STRING` |
| `cytgl/cytgl_config.h` | 全部编译期开关 | `CGL_CFG_*` |
| `cytgl/cgl_types.h` | 颜色、点、矩形、输入事件、唯一混合公式、强制内联宏 | `cgl_color_t`、`cgl_point_t`、`cgl_rect_t`、`cgl_event_t`、`cgl_color_blend_q8()`、`CGL_AINLINE` |
| `cytgl/cgl_math.h` | 整数三角、极坐标映射、范围比例、整数平方根 | `cgl_angle_t`、`cgl_sin_q8()`、`cgl_math_polar()`、`cgl_math_polar_q6()`、`cgl_math_frac_q8()`、`cgl_math_isqrt()` |
| `cytgl/cgl_canvas.h` | 条带画布、图元、变形描述符、覆盖率混合、分层暂存 | `cgl_canvas_t`、`cgl_warp_t`、`cgl_canvas_*()` |
| `cytgl/cgl_gradient.h` | 整数颜色渐变（线性 + 径向、多色标）；只往画布里画，不知道控件的存在 | `cgl_gradient_t`、`cgl_grad_stop_t`、`cgl_grad_dir_t`、`cgl_gradient_*()`、`cgl_canvas_fill_rect_gradient*()`、`cgl_canvas_disc_gradient*()` |
| `cytgl/cgl_blur.h` | 软边（羽化矩形与圆盘，解析式，因此与带无关）、带内盒式模糊及其蒙版（磨砂），以及建立在其上的 `cgl_shadow` 控件 | `cgl_canvas_fill_rect_soft()`、`cgl_canvas_shadow_rect()`、`cgl_canvas_disc_soft()`、`cgl_canvas_box_blur()`、`cgl_canvas_frost()`、`cgl_shadow_t`、`cgl_shadow_*()` |
| `cytgl/cgl_font.h` | 点阵字体与文本绘制 | `cgl_font_t`、`cgl_font_8x16`、`cgl_font_12x24`、`cgl_font_draw_text*()` |
| `cytgl/cgl_widget.h` | 控件树、标志、平移/变形/组不透明度、损坏汇、命中测试、事件分发 | `cgl_widget_t`、`cgl_widget_vt_t`、`cgl_widget_*()` |
| `cytgl/cgl_layout.h` | 一次性 frame 布局：堆叠与网格，只写 frame，不改变任何别的东西 | `cgl_layout_dir_t`、`cgl_layout_align_t`、`cgl_layout_stack*()`、`cgl_layout_grid()`、`cgl_layout_cell()` |
| `cytgl/cgl_panel.h` | 内置控件：背景/边框容器 | `cgl_panel_t`、`cgl_panel_init()` |
| `cytgl/cgl_label.h` | 内置控件：文本标签（定长缓冲、自制数字格式化） | `cgl_label_t`、`cgl_align_t`、`cgl_label_set_text/int/fixed1()` |
| `cytgl/cgl_bar.h` | 内置控件：进度/电平条（任意有符号范围、两种取向、边框、分段、补间） | `cgl_bar_t`、`cgl_bar_*()` |
| `cytgl/cgl_button.h` | 内置控件：按钮（按下/释放/禁用、圆角、可选渐变、触摸 + 焦点按键、点击回调） | `cgl_button_t`、`cgl_button_cb_t`、`cgl_button_*()` |
| `cytgl/cgl_slider.h` | 内置控件：可拖拽滑条（任意有符号范围、两种取向、四色、胶囊凹槽与手柄、拖拽 + nudge） | `cgl_slider_t`、`cgl_slider_cb_t`、`cgl_slider_*()` |
| `cytgl/cgl_toggle.h` | 内置控件：带动画过渡的开关（同一个补间同时驱动旋钮位置与轨道颜色） | `cgl_toggle_t`、`cgl_toggle_cb_t`、`cgl_toggle_*()` |
| `cytgl/cgl_icon.h` | 内置控件：可着色的 1 位掩码，外加供其他排版复用的掩码光栅器 | `cgl_icon_mask_t`、`cgl_icon_t`、`cgl_icon_draw_mask()`、`cgl_icon_*()` |
| `cytgl/cgl_list.h` | 内置控件：基于调用者拥有的条目数组的滚动列表，带游标与触摸仲裁 | `cgl_list_item_t`、`cgl_list_t`、`CGL_LIST_NONE`、`cgl_list_*()` |
| `cytgl/cgl_image.h` | flash 常驻图片资产描述符（四种像素格式）、带绑定光栅器、`cgl_image` 控件与 `cgl_sprite` 帧序列控件 | `cgl_img_t`、`cgl_img_fmt_t`、`cgl_image_draw()`、`cgl_img_sub()`、`cgl_image_t`、`cgl_sprite_t`、`cgl_image_rejected()`、`cgl_sprite_rejected()` |
| `cytgl/cgl_touch.h` | 单指手势识别器：点按/长按/拖拽/滑动，以及两个导航辅助函数 | `cgl_touch_t`、`cgl_gesture_t`、`cgl_gesture_ev_t`、`cgl_touch_*()`、`cgl_touch_nav_back/push()` |
| `cytgl/cgl_arc.h` | 径向工具箱：覆盖率、渐细指针、着色表面、圆环仪表、不透明度包装 | `cgl_arc_cov_q6()`、`cgl_arc_stroke_*()`、`cgl_arc_needle*()`、`cgl_arc_surface_*()`、`cgl_arc_gauge_*()`、`cgl_arc_draw_*()` |
| `cytgl/cgl_watch.h` | 内置控件：模拟表盘（时基与日历、分度环、三针、轴心、彗尾、玻璃罩） | `cgl_watch_t`、`cgl_watch_config_t`、`cgl_watch_*()` |
| `cytgl/cgl_display.h` | 显示驱动虚表、条带呈现、损坏累积 | `cgl_display_drv_t`、`cgl_display_t`、`cgl_display_present()` |
| `cytgl/cgl_time.h` | 唯一的时钟：帧时间、定步调度、帧率 | `cgl_clock_t`、`cgl_clock_begin/next_step()` |
| `cytgl/cgl_anim.h` | 整数补间与 Q8 缓动曲线 | `cgl_anim_t`、`cgl_ease_t`、`cgl_anim_*()` |
| `cytgl/cgl_page.h` | 页面对象、生命周期、导航栈、转场（含**组合描述符**与淡出通道）、中途反向、页面表 | `cgl_page_t`、`cgl_page_vt_t`、`cgl_page_trans_spec_t`、`cgl_fade_t`、`cgl_page_nav_*()`、`cgl_page_register()` |
| `cytgl/cgl_screen.h` | 显示 + 时钟 + 导航器 + 输入队列 = 一帧 | `cgl_screen_t`、`cgl_screen_frame()` |
| `cytgl/cgl_port.h` | 移植契约：端口描述符、框架侧实例、帧入口 | `cgl_port_t`、`cgl_port_ctx_t`、`cgl_port_bind/frame()` |
| `ext/cgl_ext_basis.h` | 扩展模块共用：Q12.4 约定、强制内联宏 | `CGL_EXT_Q4_SHIFT`、`CGL_EXT_Q4_ONE`、`CGL_EXT_INLINE` |
| `ext/cgl_phys2d.h` | 定点圆盘刚体世界（粗筛 + 求解器 + 2.5D 竖轴 + 静态胶囊障碍），加上世界自己的时间缩放与可选的距离约束（软弹簧与刚性连杆） | `cgl_phys2d_t`、`cgl_phys2d_body_t`、`cgl_phys2d_spring_t`、`cgl_phys2d_*()` |
| `ext/cgl_iso2d.h` | 等轴测相机与计数排序深度排序器（不认识刚体） | `cgl_iso2d_cam_t`、`cgl_iso2d_sorter_t`、`cgl_iso2d_view_t`、`cgl_iso2d_*()` |
| `ext/cgl_iso2d_phys2d.h` | 两层之间唯一的桥（全内联） | `cgl_iso2d_phys2d_read/src()`、`cgl_iso2d_sort_bodies()` |
| `ext/cgl_particles.h` | Q8.8 粒子云、环绕相机、透视除法表 | `cgl_particles_t`、`cgl_particles_cam_t`、`cgl_particles_*()` |
| `ext/cgl_particles_view.h` | 粒子云的条带绘制器 | `cgl_particles_view_draw_band()` |
| `ext/cgl_particles_tables.h` | 生成的正弦表与倒数表（请勿手工编辑） | `cgl_particles__sin_q8`、`cgl_particles__recip` |
| `ext/cgl_debris.h` | 碎裂场景：位图 → 刚体云、相机拟合、SMASH/SETTLE 循环 | `cgl_debris_t`、`cgl_debris_*()` |
| `ext/cgl_debris_view.h` | 地面、网格、深度排序刚体的绘制器 | `cgl_debris_view_draw()`、`cgl_debris_palette_t` |
| `ext/cgl_bounce.h` | 重力球：重力、四壁、恢复系数、按身份自愈 | `cgl_bounce_t`、`cgl_bounce_*()` |
| `ext/cgl_bounce_view.h` | 重力球绘制器与独立小球控件 | `cgl_bounce_view_draw()`、`cgl_bounce_widget_t` |
| `ext/cgl_emitter.h` | 可编程屏幕空间粒子发射器：发射描述符、速率、寿命、随生命变化的颜色渐变、一个碰撞区域（与框架无关，Q12.4） | `cgl_emitter_t`、`cgl_emitter_desc_t`、`cgl_emitter_particle_t`、`cgl_emitter_*()` |
| `ext/cgl_emitter_view.h` | 发射器的带绘制器（三种绘制模式、逐粒子不透明度） | `cgl_emitter_view_draw_band()` |
| `ext/*_config.h` | 各层/各效果的编译期开关（按层拆分） | `CGL_PHYS2D_*`、`CGL_ISO2D_*`、`CGL_PARTICLES_*`、`CGL_EMITTER_*`、`CGL_DEBRIS_*`、`CGL_BOUNCE_*`、`CGL_CFG_PARTICLES/EMITTER/DEBRIS/BOUNCE` |

## 附录 B 编译期配置宏索引

**面板与内存**

`CGL_CFG_SCREEN_W`、`CGL_CFG_SCREEN_H`、`CGL_CFG_BAND_H`、`CGL_CFG_ALPHA`、`CGL_CFG_ALPHA_LEVELS`、`CGL_CFG_ALPHA_LEVEL_STRIDE`、`CGL_CFG_ALPHA_BUDGET`、`CGL_CFG_ALPHA_BYTES`（派生）、`CGL_CFG_LABEL_MAX_TEXT`、`CGL_CFG_GRADIENT_STOPS`、`CGL_CFG_BUTTON_MAX_TEXT`、`CGL_CFG_BLUR_MAX_RADIUS`、`CGL_CFG_BLUR_PASSES`、`CGL_CFG_WIDGET_MAX_CHILDREN`、`CGL_CFG_PAGE_STACK_MAX`、`CGL_CFG_INPUT_QUEUE`。

**输入与手势**

`CGL_CFG_TOUCH_SLOP_PX`、`CGL_CFG_TOUCH_SWIPE_MIN_PX`、`CGL_CFG_TOUCH_SWIPE_MIN_SPEED_PX_S`、`CGL_CFG_TOUCH_LONG_MS`、`CGL_CFG_TOGGLE_MS`。

**图片**

`CGL_CFG_IMAGE_MAX_SCALE`（`cgl_image_t` / `cgl_sprite_t` 的整数放大上限，默认 8，与 `CGL_CFG_ICON_MAX_SCALE` 同理由同取值）。**没有** `CGL_CFG_IMAGE`：图片模块不带任何自己的表，每一字节都是应用的资产，`libcytgl.a` 只在有人引用 `cgl_image_*` 符号时才拉进 `cgl_image.o`，`--gc-sections` 再丢掉其余部分（第 29.1 节有实测）。


**径向模块**

`CGL_CFG_ARC`、`CGL_CFG_WATCH`、`CGL_CFG_WATCH_DIAL_LUT`、`CGL_CFG_WATCH_TRAIL`、`CGL_CFG_WATCH_GLASS`、`CGL_CFG_WATCH_CX/CY`、`CGL_CFG_WATCH_R_FACE`、`CGL_CFG_WATCH_R_RING`、`CGL_CFG_WATCH_RING_W`、`CGL_CFG_WATCH_R_WELL_IN/OUT`、`CGL_CFG_WATCH_R_TICK_OUT`、`CGL_CFG_WATCH_R_TICK_HOUR_IN/MIN_IN`、`CGL_CFG_WATCH_R_HOUR/MINUTE/SECOND`、`CGL_CFG_WATCH_R_TAIL`、`CGL_CFG_WATCH_R_HUB`、`CGL_CFG_WATCH_R_HOUR_BASE/MINUTE_BASE`、`CGL_CFG_WATCH_HOUR_W_BASE/TIP`、`CGL_CFG_WATCH_MINUTE_W_BASE/TIP`、`CGL_CFG_WATCH_SECOND_W`、`CGL_CFG_WATCH_SHADOW_PX/SHADOW_ALPHA`、`CGL_CFG_WATCH_TICK_MS`、`CGL_CFG_WATCH_REVEAL_MS`、`CGL_CFG_WATCH_PULSE_MS`、`CGL_CFG_WATCH_TRAIL_MS`、`CGL_CFG_WATCH_SECOND_MODE`。结构常量：`CGL_ARC_FACE_LUT_N`、`CGL_ARC_RING_LUT_N`、`CGL_ARC_COV_N`、`CGL_WATCH_TRAIL_MARKS`、`CGL_CANVAS_INK_OPAQUE`、`CGL_ALPHA_OPAQUE`。

**时间**

`CGL_CFG_CLOCK_STEP_MS`、`CGL_CFG_CLOCK_MAX_STEPS`、`CGL_CLOCK_DEFAULT_MAX_DT_MS`、`CGL_CLOCK_MS_PER_S`。

**页面与转场**

`CGL_CFG_TRANSITION_MS`、`CGL_CFG_GENIE_MS`、`CGL_CFG_TRANSITION_EASE`、`CGL_CFG_GENIE_OUT_EASE`、`CGL_CFG_GENIE_IN_EASE`、`CGL_CFG_S_OUT_EASE`、`CGL_CFG_S_IN_EASE`、`CGL_CFG_GENIE_NARROW_Q8`、`CGL_CFG_GENIE_DROP_PX`、`CGL_CFG_S_AMP_MAX_Q8`、`CGL_CFG_S_DROP_PX`、`CGL_PAGE_FX_KEEP_EASE`、`CGL_PAGE_FX_KEEP_MS`。

**调色板**

`CGL_CFG_BG_COLOR`、`CGL_CFG_FG_COLOR`、`CGL_CFG_ACCENT_COLOR`。

**扩展模块**

物理：`CGL_PHYS2D_SCREEN_W/H`、`CGL_PHYS2D_WORLD_W_PX/H_PX`、`CGL_PHYS2D_WORLD_X0_PX/Y0_PX`、`CGL_PHYS2D_CELL_SHIFT`、`CGL_PHYS2D_MAX_BODIES`、`CGL_PHYS2D_MAX_VELOCITY_PX`、`CGL_PHYS2D_GRAVITY_Z_PX`、`CGL_PHYS2D_LAUNCH_MIN_Q4`、`CGL_PHYS2D_LAUNCH_GAIN_Q8`、`CGL_PHYS2D_LAND_REST_Q8`、`CGL_PHYS2D_LAND_MIN_Q4`、`CGL_PHYS2D_USER_STORAGE`、`CGL_PHYS2D_MAX_SPRINGS`（0 = 完全没有约束池）、`CGL_PHYS2D_MAX_CAPSULES`（0 = 完全没有障碍池）。结构常量：`CGL_PHYS2D_TIME_ONE`（256，以 Q8 缩放表示的实时）、`CGL_PHYS2D_SPRING_RIGID`、`CGL_PHYS2D_CAPSULE_LIMIT_Q4` / `CGL_PHYS2D_CAPSULE_MAX_R_Q4`（胶囊必须满足的边界）。
投影：`CGL_ISO2D_DEPTH_BUCKETS`、`CGL_ISO2D_MAX_POINTS`、`CGL_ISO2D_COS30_Q8`、`CGL_ISO2D_SIN30_Q8`、`CGL_ISO2D_SQRT3_Q8`、`CGL_ISO2D_LIFT_Q8`。
粒子：`CGL_CFG_PARTICLES`、`CGL_PARTICLES_SCREEN_W/H`、`CGL_PARTICLES_MAX`、`CGL_PARTICLES_BUCKETS`，以及引擎常量 `CGL_PARTICLES_GRID_W/H`、`CGL_PARTICLES_CELL_PITCH_Q8`、`CGL_PARTICLES_WORLD_HALF_SPAN_Q8`、`CGL_PARTICLES_NEAR_Q8/FAR_Q8`、`CGL_PARTICLES_TRIGGER_TICKS`、`CGL_PARTICLES_CAM_PITCH_A/DIST_PX/FOCAL_PX/DOLLY_Q8`、`CGL_PARTICLES_DOT_SPAN_Q8/DOT_BASE_Q8`、`CGL_PARTICLES_STORAGE_BYTES(n)`。
碎裂：`CGL_CFG_DEBRIS`、`CGL_DEBRIS_SCREEN_W/H`、`CGL_DEBRIS_STEP_Q4`、`CGL_DEBRIS_DOT_R_Q4`、`CGL_DEBRIS_DOT_PX`、`CGL_DEBRIS_BALL_R_Q4`、`CGL_DEBRIS_BALL_SPEED_Q4`、`CGL_DEBRIS_BALL_PX`、`CGL_DEBRIS_BALL_START_X_Q4`、`CGL_DEBRIS_BALL_START_Y_OFFSET_Q4`、`CGL_DEBRIS_SETTLE_MS`、`CGL_DEBRIS_EXIT_MARGIN_PX`、`CGL_DEBRIS_SCENE_STYLE`、`CGL_DEBRIS_SCENE_MARGIN_PX`、`CGL_DEBRIS_FLOOR_STEP_PX`、`CGL_DEBRIS_SHADOW_MIN_Z_Q4`。
发射器：`CGL_CFG_EMITTER`、`CGL_EMITTER_SCREEN_W/H`、`CGL_EMITTER_MAX`、`CGL_EMITTER_RAMP_STOPS`，以及引擎常量 `CGL_EMITTER_SHIFT/ONE`、`CGL_EMITTER_PX(v)`、`CGL_EMITTER_RGB565(r,g,b)`、`CGL_EMITTER_TURN/UP/DOWN`、`CGL_EMITTER_SHAPE_*`、`CGL_EMITTER_DRAW_*`、`CGL_EMITTER_COLLIDER_*`、`CGL_EMITTER_HIT_*`、`CGL_EMITTER_PF_*`、`CGL_EMITTER_STORAGE_BYTES(n)`。
重力球：`CGL_CFG_BOUNCE`、`CGL_BOUNCE_RADIUS_PX`、`CGL_BOUNCE_GRAVITY_Q4`、`CGL_BOUNCE_RESTITUTION_Q8`、`CGL_BOUNCE_SPAWN_INSET_PX`、`CGL_BOUNCE_SPAWN_VX_Q4`、`CGL_BOUNCE_SPAWN_VY_Q4`、`CGL_BOUNCE_DRAW_R_PX`。

**定点格式**

`CGL_EXT_Q4_SHIFT`（4）、`CGL_EXT_Q4_ONE`（16）、`CGL_PHYS2D_SHIFT` / `CGL_PHYS2D_ONE`（同义）、`CGL_PARTICLES_SHIFT`（8）、`CGL_PARTICLES_ONE`（256）、`CGL_PARTICLES_PX(v)`、`CGL_PARTICLES_MUL(a,b)`、`CGL_PARTICLES_ANGLE_FULL`、`CGL_ANGLE_TURN`、`CGL_ANGLE_QUARTER/HALF/UP`、`CGL_ANGLE_DEG()`、`CGL_ANGLE_FROM_U8()` / `CGL_ANGLE_TO_U8()`、`CGL_ANIM_ONE_Q8`。

## 附录 C 可观测计数器索引

| 读取函数 | 含义 |
|---|---|
| `cgl_screen_fps(s)` | 最近一个统计窗口的帧率（前 500 ms 为 0） |
| `cgl_screen_dropped_events(s)` | 因输入队列满而丢弃的事件数 |
| `cgl_page_nav_depth(n)` | 页面栈深度（1 = 只有首页） |
| `cgl_page_nav_busy(n)` | 是否有转场在播放（输入被锁） |
| `cgl_page_nav_pending(n)` | 是否有尚未提交的导航请求 |
| `cgl_page_nav_transitions(n)` | 已完成的转场数（一次按键应 +1） |
| `cgl_page_nav_dropped(n)` | 因目标非法而被拒绝的导航请求数（非零 = 调用者缺陷） |
| `cgl_widget_alpha_dropped()` | "设置了 alpha 但未生效"的累计次数（单位：每条带 × 每次遍历），正常为 0 |
| `cgl_widget_children_dropped()` | 因父控件子数超限而被拒绝的 `add_child()` 次数，正常为 0 |
| `cgl_bar_range_rejected()` | 被拒绝的条形范围设置次数，正常为 0 |
| `cgl_slider_range_rejected()` | 被拒绝的滑条范围设置次数（所有滑条共用一个计数器），正常为 0 |
| `cgl_touch_gestures()` | 识别器累计投递的手势数（所有类型、所有实例） |
| `cgl_button_clicks()` | 所有按钮累计触发的点击次数（"按钮到底有没有响应"变成主机测试可读的数字） |
| `cgl_gradient_stops_dropped()` | `cgl_gradient_add_stop()` 被拒绝的次数（表满，或位置倒退）；正常为 0 |
| `cgl_layout_overflow()` | 布局调用把控件放到给定 box 之外的条目数；正常为 0 |
| `cgl_layout_rejected()` | 被整体拒绝的布局**调用**数（退化网格，或条目多于格子）；正常为 0 |
| `cgl_blur_band_clipped()` | 垂直窗口被**带边界**（而不是矩形自身边界）限制住的 `cgl_canvas_box_blur()` 调用次数。区域高于一条带时非零是正常的——见 23.3——为 0 则说明这次模糊是精确的 |
| `cgl_blur_rejected()` | 被拒绝的模糊调用次数（半径超上限、在 warp 下请求像素模糊、或半径为 0 的软圆盘），正常为 0 |
| `cgl_emitter_rejected()` | 被拒绝的发射器描述符设置与色标（寿命/速度/不透明度越界、未知的发射形状或绘制模式、色标非升序），正常为 0 |
| `cgl_emitter_dropped(e)` | 因池满被拒绝的累积生成次数。非零意味着池子对当前速率太小，效果正在变稀而其它地方不会说出来 |
| `cgl_emitter_died(e)` | 累积被清除的粒子数：寿命耗尽、被边界剔除、或被碰撞回调杀死 |
| `cgl_emitter_collisions(e)` | 进入碰撞区域的累积**次数**——每个粒子每次进入算一次，不是每步一次。与 `cgl_emitter_spawned()` 对比即可回答"火星到底有没有落到地板上" |
| `cgl_emitter_spawned(e)` / `steps(e)` / `active(e)` / `max_active(e)` | 累积出生数 / 累积逻辑步数 / 当前活粒子数 / 池的使用峰值 |
| `cgl_arc_range_rejected()` | 被拒绝的仪表范围设置次数，正常为 0 |
| `cgl_display_t::frame_id` | 已推送到面板的帧数（**不是**帧率） |
| `cgl_display_t::bands` | 累计推送的条带数（整屏一次为 `CGL_CFG_SCREEN_H / CGL_CFG_BAND_H` 向上取整） |
| `cgl_clock_t::steps` / `step_total` / `accum_ms` | 本帧逻辑步数 / 累计逻辑步（不因换页清零）/ 定步余数 |
| `cgl_particles_active(s)` / `max_active(s)` / `tick(s)` | 当前存活粒子数 / 本轮峰值 / 本轮已跑逻辑步数 |
| `cgl_debris_dot_count(d)` / `active_dots(d)` / `ball_index(d)` | 上次构建放置的点数 / 仍在仿真域内的点数 / 池中重球索引 |
| `cgl_bounce_bounces(b)` / `area_rejected(b)` / `max_speed_q4(b)` | 累计撞墙次数 / 被拒绝的场地次数 / 历史最大速度 |
| `cgl_page_nav_reversals(n)` | **中途被反向**、因而从未完成的转场次数。`cgl_page_nav_transitions()` 刻意不计入它们，所以"转场计数比按键次数少"有一个答案；正常为 0（第 28.2 节） |
| `cgl_watch_frames(w)` | 表盘收到的帧调用次数 |
| `cgl_watch_reveal_value(w)` / `pulse_value(w)` | 入场进度 Q8 / 分钟闪光强度 Q8 |
| `cgl_arc_gauge_tip(g)` / `sweep(g)` | 当前扫掠终点 / 当前扫掠长度（角度单位） |
| `cgl_phys2d_spring_rejected()` | 被拒绝的 `cgl_phys2d_spring_add()` / `_set()` 次数——池满、本构建没有池、自环、静止长度为负、索引超出 `count`；正常为 0（**每个构建都占 8 字节 `.bss`**，见 25.6） |
| `cgl_phys2d_time_clamped()` | 实参超过实时而被钳制的 `cgl_phys2d_set_time_scale()` 次数；正常为 0 |
| `cgl_phys2d_capsule_rejected()` | 被拒绝的 `cgl_phys2d_capsule_add()` / `_set()` 次数——池满、本构建没有池、半径为负、半径超过 `CGL_PHYS2D_CAPSULE_MAX_R_Q4`、端点超出 `CGL_PHYS2D_CAPSULE_LIMIT_Q4`；正常为 0 |
| `cgl_icon_rejected()` | 因为传 0 或超过 `CGL_CFG_ICON_MAX_SCALE` 而被拒绝的 `cgl_icon_set_scale()` 次数；正常为 0 |
| `cgl_image_rejected()` | 被拒绝的图片操作数（越界的 `set_scale()`、空或不可达的 `cgl_img_sub()` 矩形）。正常为 0 |
| `cgl_sprite_rejected()` | 被拒绝的精灵操作数（除不尽的格子尺寸、零格子、无表、越界缩放）。正常为 0 |
| `cgl_list_rejected()` | 被拒绝的列表请求次数——`cgl_list_select()` 超出最后一行，或 `cgl_list_set_items()` 传 NULL 数组却要求显示行。**自动钳制**（滚动范围、条目变少后的游标）**不**计入；正常为 0 |
| `cgl_phys2d_t::step` | 真正跑过的仿真**子步**数（不是调用次数）。它同时是深度排序的戳记，所以冻结的世界不会重排 |
| `cgl_phys2d_t::time_accum` / `cgl_phys2d_time_accum(w)` | 子步余数，恒小于 256。用它看一个被放慢的世界离下一次子步还有多远 |

---

## 附录 D 改动定位速查

"我想改 X 应该去哪里"的一览表。路径为仓库内路径；`examples/common/App/` 是示例应用（应用层的写法示范，不是框架的一部分）。
| 显示一张图片 | `include/cytgl/cgl_image.h` 的 `cgl_img_t` + `cgl_image_draw()`（或 `cgl_image_t` 控件）；资产用 `tools/mkbmp.py` 烘焙（第 29 章） |
| 换一张图的存储格式 / 尺寸 | 改 `tools/mkbmp.py` 的 `--format` / `--scale` 并**重新烘焙**——固件不做重采样（第 29.4 节） |
| 做会动的精灵 | `cgl_sprite_set_sheet()` + `cgl_sprite_set_playing()`；帧数由条带与格子尺寸**推导**，格子除不尽会被拒绝并计数（第 29.7 节） |
| 让"双击打开选中项"在任何页面可用 | 页面处理 `CGL_EV_KEY_DOUBLE` 即可；它是孤零零一个事件、后面什么都没有，导航器从不介入（第 29.8 节） |
| **不构建**图片演示页 
| 我想改 | 去哪里 |
|---|---|
| 默认前景/背景/强调色 | `include/cytgl/cytgl_config.h`（`CGL_CFG_BG_COLOR` 等），以及各页面 `*_create()` 中的配色宏 |
| 屏幕尺寸 / 条带高度 / 栈深度 / 转场时长与曲线 / 时钟步长 | `include/cytgl/cytgl_config.h` |
| **某一个页面**的转场（类型 / 曲线 / 时长） | 该页面自己的 `*_attach()`：`cgl_page_set_trans_enter/leave()`（`RESET` 例外，框架强制瞬间切换） |
| 某个页面的布局与文字 | 该页面自己的 `*_create()` / `*_frame()` |
| 导航图与转场类型 | 页面的 `on_event` 中调用 `cgl_page_nav_request()`；菜单的"索引 → 页面"映射在 `examples/common/App/app_page_menu.c`，显式入口在 `App/app_ui.c` |
| 新增一个控件 | 见第 16.1 节 |
| 新增一个页面 | 见第 13.7 节：一个 `*_attach()` 函数、一个对象成员、页面表里一行 |
| 物理参数 / 点阵几何 | `include/ext/cgl_phys2d_config.h`（可覆盖的 `#ifndef`）与 `include/ext/cgl_debris_config.h` 顶部的几何旋钮 |
| 让世界变慢、冻结，或把两个刚体绑在一起 | `cgl_phys2d_set_time_scale()` + `cgl_phys2d_advance()`，以及把 `CGL_PHYS2D_MAX_SPRINGS` 提到 0 以上再调 `cgl_phys2d_spring_add()`（第 25 章）。约束池是**布局**开关，必须放进构建系统，不能只在某个编译单元里定义 |
| 给关卡加墙、挡板、赛道分隔（一条粗线段形状的静态障碍） | 把 `CGL_PHYS2D_MAX_CAPSULES` 提到 0 以上再调 `cgl_phys2d_capsule_add()`（第 26 章）。它同样只走构建系统；与弹簧不同的是它**不引用任何刚体**，所以加入顺序无所谓。要让障碍移动就把两个端点重新设一遍——那是位置搬运，不会把速度传给刚体 |
| 相机与伪 3D | `include/ext/cgl_iso2d_config.h`（`CGL_ISO2D_*`）与 `CGL_DEBRIS_SCENE_STYLE` |
| 粒子效果：池大小、排序桶、颜色 | `include/ext/cgl_particles_config.h`（`CGL_PARTICLES_MAX`、`CGL_PARTICLES_BUCKETS`）与引擎头文件中的相机/仿真旋钮；颜色是 `cgl_particles_view_draw_band()` 的参数 |
| 碎裂效果：网格、重球、静止时间、相机拟合、调色板 | `include/ext/cgl_debris_config.h`（`CGL_DEBRIS_*`）；调色板是 `cgl_debris_view_draw()` 的参数 |
| 重力球：半径、重力、恢复系数、出生点 | `include/ext/cgl_bounce_config.h`（`CGL_BOUNCE_*`）。**球可以去哪里**属于应用而不是模块（示例中的 `smash__ball_area()`） |
| **不编译**某个效果（省 Flash） | `-DCGL_CFG_PARTICLES=0` / `-DCGL_CFG_DEBRIS=0` / `-DCGL_CFG_BOUNCE=0` 清空该效果的编译单元；正常链接模块的构建只要不引用它就已经是 0 字节 |
| **不声明**某个效果的存储（省 RAM） | 应用侧的效果开关（示例中的 `examples/common/App/app_fx_config.h`）：`APP_FX_PARTICLES=0` 去掉"子弹时间"页；`APP_FX_SMASH=0` 去掉碎裂页**以及它拥有的共享世界**——后者才是大项（该页同时是重力球的唯一使用者，因此还需 `CGL_CFG_BOUNCE=0`） |
| 在没有物理世界的情况下使用 `cgl_iso2d` | 本来就可以：`cgl_iso2d_sort()` 接受一个 `cgl_iso2d_src_t`（一个访问器 + 一个计数），而 `include/ext/cgl_iso2d_phys2d.h` 是"刚体池 → 排序器"唯一的桥 |
| 把物理池放到自己的存储上 / 运行时决定池大小 | `-DCGL_PHYS2D_USER_STORAGE=1` 加 `cgl_phys2d_init_storage()`；默认形态把池放在 `cgl_phys2d_t` 内部，不额外花任何字节 |
| 把可选模块构建/链接到本仓库之外 | 模块是自包含的：`add_subdirectory(.../src/ext)` 加 `cytgl::ext`，或安装产物（头文件落在 `include/ext/`） |
| **链接**可选模块到另一个工程 | `-DCYTGL_BUILD_EXT=ON` 产出 `cytgl_ext` / `cytgl::ext`（`libcytgl_ext.a`），其公共头文件属于模块自身；核心从不列出它，因此不要它就是 0 字节 |
| 徽标 artwork | `python tools/mklogo.py ...`，见第 18.6 节 |
| 引脚 / SPI / DMA / 按键 | 改 `.ioc` 并重新生成，见第 18.8 节与第 4 章 |

---

## 附录 E 提交前自检清单与数值一致性

### E.1 自测四问

1. 宿主渲染测试通过了吗？打开 `frame00.ppm` 之类的新快照，看过新布局了吗？
2. 物理与演示页测试通过了吗（`logo_test` / `bounce_test` / `cgl_bounce_test` / `cgl_iso2d_test` / `phys2d_time_test` / `phys2d_spring_test` / `phys2d_capsule_test` / `showcase_test`）？
3. 新控件在 `draw` 中**填满了自己的 frame** 吗？（否则会残留上一帧内容）
4. setter 做到"仅在值真的变化时才 `invalidate`"了吗？（否则每帧多画一整条带）

### E.2 分层四问

1. `src/` 之下是否出现了 `#include "stm32g4xx_hal.h"`？——不允许。
2. `src/` 之下是否出现了具体颜色或具体字号？——不允许（由调用者传入）。
3. 面板驱动是否直接触碰寄存器？——不允许（走总线虚表）。
4. 应用层是否用 `HAL_GetTick()` / `HAL_Delay()` 计算时间？——不允许；时间只经移植层的 `tick_ms` 进入，输入只经 `poll_input` 并携带当帧 `dt` 进入。

### E.3 数值一致性

改动下列任何一项时，必须回头检查右侧对应位置。

| 改动 | 同时需要更新 |
|---|---|
| `CGL_CFG_SCREEN_W/H` | 面板驱动的模式表（可见区偏移与 MADCTL）；`cgl_screen_init()` 的几何校验；位图生成工具的网格上限 |
| `CGL_CFG_CLOCK_STEP_MS` | 物理速度（`CGL_DEBRIS_SETTLE_MS` 不受影响，它按毫秒累加） |
| `CGL_DEBRIS_STEP_Q4` / 点距 / 点径 | `include/ext/cgl_debris_config.h` 顶部的几何注释；位图生成工具推导出的网格上限；三者必须成对调整 |
| 任一页面的**每帧绘制量**（多一个全屏画笔、多一个发射器层、把线性渐变换成径向） | 重跑 `perf_probe`（`cmake --build build/host --target perf_probe`）：每帧像素数 × 16 / 62 MBits/s 就是总线的毫秒数，拿它对照 16.6 ms 预算；手册 28.6 的两张表是基准。别忘了**带**渲染器会把一个控件按它落进的受损带数重复计费——所以“画得小一点”通常不等于“便宜一点” |
| `CGL_BOUNCE_GRAVITY_Q4` / `CGL_BOUNCE_RESTITUTION_Q8` / `CGL_BOUNCE_RADIUS_PX` | 示例应用的调参表；`cgl_bounce_test` 打印的弹跳次数与能量（默认值就是为它们选的） |
| `CGL_PHYS2D_MAX_BODIES` | 位图生成工具的亮点预算；RAM 占用（16 B + 2 B 每刚体）；**`CGL_ISO2D_MAX_POINTS`**——它必须不小于池容量，否则桥中的 `_Static_assert` 直接失败（留大只是浪费每个空槽 2 B） |
| `CGL_PHYS2D_MAX_SPRINGS` | **RAM**，每条约束 10 B 再加 2 B（`cgl_phys2d_t` 会变大，而在参考应用里那个 union 分支是链接器要找的）：随附的 32 KB G431 构建还剩 80 B，而 8 条约束要 84 B，所以提这个旋钮意味着先去别处腾 RAM。它同时是**构建级布局**开关——一个二进制一个值，和 `CGL_PHYS2D_USER_STORAGE` 一样 |
| `CGL_PHYS2D_TIME_ONE` / `CGL_PHYS2D_MAX_VELOCITY` | 前者是"表示实时"的那个缩放（改它等于重新定义所有存下来的缩放值）；后者是衡量软弹簧可用刚度范围的那条上限（25.3 节），所以重新调它也就改变了"不会爆炸的弹簧"是什么意思 |
| `CGL_CFG_LABEL_MAX_TEXT` | RAM 占用（示例中约 25 个标签各自持有一份缓冲） |
| 条高 `BAR_H` / 字号 | 示例应用点数阵卡的布局；位图生成工具的视口推导 |
| 徽标 artwork | 生成的 `logo_bitmap.h` 头部注释（自动生成）；亮点总数（示例中为 480） |
| 新增一个页面 | 应用的页面存储结构与页面表；要让菜单能到达它，还要扩展菜单项数量与"索引 → 页面"映射 |

**经验**：实测数字胜过注释。本工程历史上出现过注释与代码脱节（周期、球速、默认相机风格）。有疑问时先跑测试，然后**把注释一起改掉**。

---

*本手册适用于本仓库当前版本的 CytGL（`CGL_VERSION_STRING` = `0.1.0`）。*
