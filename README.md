# PinFour

Windows x64 轻量性能悬浮条，使用 C 和 Win32 编写。它紧贴前台应用所在屏幕的左上角，每秒更新一次。

![PinFour 1.3 悬浮条，依次显示 FPS、RAM、CPU、GPU 和估算功耗](PinFour-1.3.png)

## 使用

从 [1.3 发布页](https://github.com/Asahi9788/PinFour/releases/tag/v1.3.0) 下载 `PinFour-1.3.exe`，双击即可运行。程序未签名。Windows 可能请求管理员权限，用于采集系统级帧率事件和读取 CPU 功耗。

双击悬浮条、按 **Ctrl + Alt + F10** 或再次运行同一版本均可退出。

| 读数 | 含义 |
| --- | --- |
| FPS | 前台应用的帧率，优先使用 Windows 图形提交事件，必要时尝试进程帧计数 |
| RAM | 整机物理内存使用率 |
| CPU | 整机 CPU 非空闲时间占比 |
| GPU | Windows 统计到的最忙 GPU 引擎使用率 |
| PWR ≈ | 主机从插座取电的估算值，单位为瓦，不含显示器等独立供电设备 |

切换窗口后，帧率可能需要一两秒才能刷新。部分受保护的应用、独立渲染进程和独占全屏游戏可能无法正常采集或显示。缺少有效读数时，相应位置显示 `--`。

## 功耗估算的适用范围

1.3 的功耗参数针对 Ryzen 5 5600X、GeForce GTX 1660（120 W）、安钛克 AP500 和三块 SSD 设置。读取 CPU 功耗需要本机已安装 AMD Ryzen Master SDK 2.14.2.3330 x64 及其驱动，发布包不包含它们。

程序将 CPU、显卡、供电损耗、主板、内存、风扇与磁盘的估算功耗相加，再按电源负载对应的效率换算到插座端。**这项读数未经功率计校准，适合观察负载变化。** 更换硬件后请核对 [功耗参数](power.h)。[详细说明](说明.txt) 列出了计算方法、假设和参考资料。

## 从源码构建

在 Windows x64 上将 Zig 0.13.0 的安装目录加入 `PATH`。在源码目录的命令提示符中运行以下命令，生成 `PinFour.exe`。

```bat
build.cmd
```

- [PinFour.c](PinFour.c) 负责悬浮窗、绘制和系统使用率采集。
- [present.h](present.h) 负责帧率采集，[power.h](power.h) 负责功耗采样与估算。
- [checks.c](checks.c) 和 [fps.c](fps.c) 是独立检查程序，不会编入主程序。

## 许可证

PinFour 采用 [MIT 许可证](LICENSE)，版权归 Asahi9788 所有（2026 年）。

AMD Ryzen Master SDK 及其驱动不包含在本项目中，使用时须遵守 AMD 的许可条款。
