# musebg

类似 swaybg 的 Wayland 壁纸程序，在壁纸上叠加可自由排布的内置组件：
**cava 音频柱状图、时钟、日期、日历、图片**。

壁纸和组件都通过 Wayland `wlr-layer-shell` 协议显示，无需窗口管理器配合；
每个组件是一个独立的透明 layer-shell 表面，只重绘自己的区域，不会阻塞正常窗口。

## 特性

- **壁纸**：纯色或图片，支持 `stretch` / `fill` / `fit` / `center` / `tile`，可按输出单独配置
- **自由布局**：每个组件用 `x, y, w, h` 定位和定尺寸，支持像素或百分比、负偏移（距右/下边缘的距离）
- **组件容器样式**：所有组件都支持 `bg`（含透明度）、`radius`（圆角）、`padding`
- **内置组件**
  - `cava`：复用 cava 的 `cavacore` FFT 核心，监听 PulseAudio / PipeWire monitor，可配置柱数、间距、朝向、渐变色、帧率；未配置 cava 组件时不启动音频捕获，sway 下当前可见工作区存在平铺窗口时自动暂停绘制
  - `clock`：`strftime` 格式时间，按格式自动确定刷新频率（秒/分/天）
  - `date`：`strftime` 格式日期
  - `calendar`：月历，高亮今天，支持周起始日、跟随系统 locale
  - `image`：嵌入图片，支持 fit/fill/tile 等模式和透明度
  - `debug`：显示 musebg 运行时信息：当前是否正在重绘、待重绘任务数、循环/渲染计数、重绘速率、组件与输出数量、sway 状态、音频状态
- **配置驱动**：INI 风格配置文件 + swaybg 风格命令行覆盖
- **离线预览**：`--preview out.png` 不连接 Wayland 也能渲染一帧检查布局
- **代码级可扩展**：新增组件类型只需实现 `musebg_widget_ops` 并注册（不做插件/交互）

## 依赖

构建：

- `meson` >= 0.59、`ninja`、C 编译器、`pkg-config`
- `wayland-client`、`wayland-protocols`、`wayland-scanner`
- `cairo`、`pangocairo`、`gdk-pixbuf-2.0`（可用 `-Dgdk-pixbuf=false` 关闭，此时仅支持 PNG）
- `fftw3`、`libpulse`、`libpulse-simple`、pthread

运行时：

- 支持 `wlr-layer-shell-unstable-v1` 的合成器：sway、Hyprland、river、labwc、wayfire 等
- PulseAudio 或 PipeWire（含 pulse 兼容层）

Fedora 示例：

```sh
sudo dnf install meson ninja-build gcc pkgconf-pkg-config \
  wayland-devel wayland-protocols-devel cairo-devel pango-devel \
  gdk-pixbuf2-devel fftw-devel pulseaudio-libs-devel
```

Arch 示例：

```sh
sudo pacman -S meson ninja gcc pkgconf wayland wayland-protocols \
  cairo pango gdk-pixbuf2 fftw pulseaudio
```

## 构建与安装

```sh
meson setup build
ninja -C build
sudo ninja -C build install
```

运行单元测试（配置/颜色/几何解析）：

```sh
meson test -C build
```

## 运行

```sh
cp config.example.conf ~/.config/musebg/config
musebg
```

配置文件默认读取 `$XDG_CONFIG_HOME/musebg/config`（否则 `~/.config/musebg/config`），
可用 `--config <path>` 指定。

命令行选项（覆盖配置文件中的壁纸设置）：

```
-c, --color RRGGBB     背景颜色
-i, --image <path>     背景图片
-m, --mode <mode>      stretch, fill, fit, center, tile
-o, --output <name>    后续壁纸选项作用于指定输出（默认 *）
    --config <path>    配置文件路径
    --preview <path>   渲染 PNG 预览而不是 Wayland 表面
    --size WxH         预览尺寸（默认 1920x1080）
-h, --help             帮助
-v, --version          版本
```

示例：

```sh
musebg -i ~/Pictures/wall.jpg -m fill -c 1e1e2e
musebg --preview preview.png --size 1920x1080
```

## 配置说明

配置为 INI 风格：`[section]` 与 `key = value`。
行首 `#` / `;` 为注释；值后面出现“空白 + `#` 或 `;`”时，后面部分视为行内注释。

### 布局与几何

组件的位置和尺寸：

- `x, y, w, h` 为像素（如 `200`）或相对输出尺寸的百分比（如 `50%`）
- `x`、`w` 相对输出宽度；`y`、`h` 相对输出高度
- **负的 `x` / `y` 表示组件距右 / 下边缘的间距**：
  - `x = -5%`, `w = 20%`：组件右边缘距屏幕右侧 5%
  - `y = -18%`, `h = 14%`：组件下边缘距屏幕底部 18%
- `w`、`h` 必填，超出屏幕会被夹紧；`x`、`y` 省略时默认 `0`
- 组件按配置文件中出现的顺序创建（在 sway/Hyprland 等 wlroots 系合成器中，后创建者位于上方）

所有组件通用的容器属性：

| 属性 | 说明 |
| --- | --- |
| `bg` | 背景色，`#rrggbb` 或 `#rrggbbaa` |
| `radius` | 圆角半径（px） |
| `padding` | 内边距（px） |

### `[wallpaper]` 与 `[wallpaper.<output>]`

| 属性 | 说明 |
| --- | --- |
| `color` | 背景色 `#rrggbb` |
| `image` | 图片路径，支持 `~` 开头；相对路径按配置文件所在目录解析 |
| `mode` | `stretch`（默认）、`fill`、`fit`、`center`、`tile` |

`[wallpaper]` 匹配所有输出；`[wallpaper.eDP-1]` 匹配指定输出名或输出标识（make model）。

### `[audio]`

| 属性 | 默认 | 说明 |
| --- | --- | --- |
| `source` | `auto` | `auto`：默认 sink 的 monitor；`test`：合成测试音；`none`：静音；或指定 PulseAudio source 名 |
| `autosens` | `1` | 自动灵敏度 |
| `noise_reduction` | `0.77` | 0~1，越大越平滑 |
| `low_cutoff` | `50` | 低频截止（Hz） |
| `high_cutoff` | `10000` | 高频截止（Hz） |
| `scaling` | `linear` | `linear` 或 `decibel` |
| `rate` | `44100` | 采样率 |

### `[widget.<name>]`

公共字段：`type`（省略时等于 `<name>`）、`output`（默认 `*`，可为输出名/标识）、`x`、`y`、`w`、`h`，以及 `bg`、`radius`、`padding`。

#### `cava`

| 属性 | 默认 | 说明 |
| --- | --- | --- |
| `bars` | `64` | 柱子总数量（1~512）；双声道模式下会取偶数，左右各占一半 |
| `stereo` | `true` | 双声道模式：分别分析左右声道并左右镜像展开（低频居中、高频在两侧）；`false` 为单声道混音 |
| `gap` | `2` | 柱间距（px） |
| `length_scale` | `1.0` | 柱长缩放因子，在最后一步乘以柱高（`1.0` 原样，小于 1 变短；仅影响显示，不影响音频分析）。小于 1 时 autosens 仍按 1.0 目标归一化，超出的峰值作为余量保留，不会在缩放后的高度处被削平 |
| `length_clamp` | `true` | `true` 时柱长不超过组件高度；`false` 时不截断，超过部分可延伸进入 `padding`（仍受组件边界裁剪） |
| `orientation` | `bottom` | `bottom` 从底部向上；`top` 从顶部向下；`center` 居中对称 |
| `fps` | `60` | 刷新帧率 |
| `color` | `#00ff9c` | 基础颜色（底部/近端） |
| `color2` | 同 `color` | 渐变远端颜色 |

音频处理参数来自 `[audio]`；没有音频数据时柱子会自动衰减到 0。

性能行为：

- 只有配置了 `cava` 组件时才会创建音频捕获线程；
- 在 sway 下通过 `SWAYSOCK` IPC 监听窗口/工作区变化，当前可见工作区存在平铺窗口时
  清空并暂停 cava 重绘（仅有浮动窗口或空工作区时正常显示）；其他合成器不受影响。

#### `clock` / `date`

| 属性 | 默认 | 说明 |
| --- | --- | --- |
| `format` | clock: `%H:%M`；date: `%Y-%m-%d` | `strftime` 格式 |
| `font` | `sans` | Pango 字体描述，如 `Sans Bold` |
| `font_size` | `0` | 逻辑像素；`0` 自动适配高度，过宽时自动缩小 |
| `color` | `#ffffff` | 文字颜色 |
| `align` | `center` | `left` / `center` / `right` |
| `valign` | `middle` | `top` / `middle` / `bottom` |

刷新频率由格式自动推导：含 `%S`（或 `%T`、`%X` 等）每秒刷新，含时/分字段每分钟刷新，仅日期字段每天午夜刷新。

#### `calendar`

| 属性 | 默认 | 说明 |
| --- | --- | --- |
| `font` | `sans` | 字体 |
| `font_size` | `0` | 自动适配 |
| `color` | `#ffffff` | 文字颜色 |
| `accent` | 同 `color` | 今天所在格的背景色 |
| `accent_text` | 自动对比色 | 今天文字颜色 |
| `week_start` | `monday` | `monday` 或 `sunday` |

月份与星期名称跟随系统 locale（`LC_ALL`）。

#### `image`

| 属性 | 默认 | 说明 |
| --- | --- | --- |
| `image` | 必填 | 图片路径，支持 `~` 开头；相对路径按配置文件所在目录解析 |
| `mode` | `fit` | `stretch` / `fill` / `fit` / `center` / `tile` |
| `opacity` | `1.0` | 0~1 |

#### `debug`

显示 musebg 的运行时信息，用于排查布局、调度和音频问题：当前循环是否正在重绘
（`state: repainting` / `idle`）、待重绘任务数、循环与表面渲染计数、估算的重绘速率、
距离上次重绘的毫秒数、组件/输出数量、sway IPC 状态以及音频配置。

| 属性 | 默认 | 说明 |
| --- | --- | --- |
| `font` | `monospace` | 字体 |
| `font_size` | `0` | 自动适配组件高度，过宽/过高时自动缩小 |
| `color` | `#ffffff` | 文字颜色 |
| `align` | `left` | `left` / `center` / `right` |
| `valign` | `top` | `top` / `middle` / `bottom` |
| `interval` | `500` | 刷新间隔（毫秒，50~60000） |

完整示例见 `config.example.conf`。

## 预览模式

```sh
musebg --config ~/.config/musebg/config --preview preview.png --size 1920x1080
```

预览不连接 Wayland，按 `[wallpaper]` 和 `output = *` 的组件渲染一帧 PNG，
用于离线调整布局、配色。`cava` 组件在预览时会预热 45 帧，配合
`[audio] source = test` 可以看到柱状图效果。

## 新增组件（代码级扩展）

1. 在 `src/widgets/` 新建文件，实现 `struct musebg_widget_ops`：
   - `create(cfg, host)`：从 `config_prop*` 读取参数，分配状态
   - `render(state, cr, width, height, ctx)`：在内容区绘制（逻辑像素，cairo 已应用输出缩放并裁剪）
   - `next_timeout_ms(state, mono_ms)`：距离下次重绘的毫秒数；静态组件返回 `-1`
   - `destroy(state)`
2. 在 `src/widget.h` 中 `extern` 声明 ops，在 `src/widget.c` 的 `builtin_ops[]` 注册
3. 在 `meson.build` 的 `sources` 添加源文件

容器的背景、圆角、内边距、layer surface 与重绘调度均由核心处理，组件只关心内容。

## 项目结构

```
src/main.c          Wayland 连接/输出管理/事件循环/预览
src/config.c/.h     INI 解析、命令行、几何计算
src/render.c/.h     颜色、图片加载与模式、文字、时间边界工具
src/audio.c/.h      PulseAudio/PipeWire 捕获、环形历史、测试音
src/sway.c/.h       sway IPC 监听（检测可见工作区的平铺窗口）
src/wl.c/.h         layer surface 封装与 shm buffer 池
src/widget.c/.h     组件注册、容器绘制、渲染调度
src/widgets/        cava.c、clock.c、calendar.c、image.c、debug.c
third_party/cavacore/   来自 cava 的 FFT 核心（MIT）
protocol/           wlr-layer-shell-unstable-v1.xml
```

## 许可与注意事项

- 本项目以 MIT 许可发布；`third_party/cavacore` 来自 [cava](https://github.com/karlstav/cava)，同样为 MIT。
- cavacore 依赖 FFTW（标准 FFTW 构建为 GPL 许可）；分发二进制时需注意整体 GPL 义务。
- 仅适用于支持 layer-shell 的 Wayland 合成器（sway、Hyprland、river、labwc 等），不适用于 GNOME / KDE 原生会话。
- 音频依赖 PulseAudio 或 PipeWire 的 pulse 兼容层；启动时若音频服务尚未就绪，会打印日志并每 2 秒自动重试。
