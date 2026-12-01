# GwPsuTrafficMonitor — 长城 GW-EPS750SC 电源监控插件（TrafficMonitor）

把**长城（Great Wall）GW-EPS750SC** 电源的 USB HID 监控口读到的实时参数，做成 [TrafficMonitor](https://github.com/zhongyang219/TrafficMonitor) 的显示项目——输入电压 / 电流 / 功率 / 风扇转速 / 温度 / 五路输出电压 / 累计电量，可以放主窗口，也可以放任务栏。

**适用机型：长城 GW-EPS750SC（额定 750 W，带 USB 监控线的版本）**。设备标识 VID `0x04D8` / PID `0x003F`，Product String `GreatWall HID Device`。

显示哪些、什么顺序、怎么拼成一行，全部由你在插件选项里自己定。

> **非官方项目**，与长城电源、TrafficMonitor 作者均无关联。协议是自行逆向 + 实机验证得出的。

![选项设置](screenshots/settings.png)

---

## 支持范围

| 项 | 值 |
| --- | --- |
| 宿主 | TrafficMonitor 1.8.6 **x64**（插件接口 API v7，x64 原生 DLL） |
| 电源型号 | **长城 GW-EPS750SC**（750 W，带 USB 监控线；VID `0x04D8` / PID `0x003F`） |
| 接口 | 厂商自定义 HID（UsagePage `0xFF00` / Usage `0x0001`），65 字节定长报文 |
| 产物 | `GwPsuTrafficMonitor.dll`（`/MT` 静态链接，不需要 VC 运行库） |

**插件是只读的**：只发读帧，不写任何设定，不会改风扇转速，也不会清零累计电量。

### 换了个型号还能用吗

本插件只针对上面的机型做了实机验证。别的长城型号要看有没有同一个 USB 监控口：

1. 电源有没有那根 USB 线，设备管理器里是否能找到 `GreatWall HID Device`；
2. VID/PID 是否为 `04D8` / `003F`；
3. 数据是否合理（Vin 200~240、+12V 11.5~12.5、温度 20~50 ℃ 这种量级）。

如果只是显示、不做任何写入，就算型号不同也可以先装上看看读数靠不靠谱——插件不发写命令，最坏情况就是读不出数或数字不合理。风格不同、无 USB 口的电源**不适用**。

## 安装

1. **完全退出 TrafficMonitor**（托盘图标右键退出）。
2. 把 `GwPsuTrafficMonitor.dll` 放进 TrafficMonitor 的 `plugins\` 目录。
3. 重新启动 TrafficMonitor → 右键 →「其他功能」→「选项」→「显示项目」→「插件项目」，勾选要显示的电源项。
4. 想放任务栏：在「任务栏窗口」的设置里再勾一次（主窗口和任务栏是两套独立勾选）。

> **新增 / 删除项目必须重启宿主**。TrafficMonitor 只在启动时枚举一次插件项目，插件没法定在运行中往列表里加东西。改**内容和顺序**不用重启。

## 先搞清两个容易混的概念

很多人第一次用会觉得「勾了没反应」，都是混在这两件事上：

- **插件里的勾选 = 允许这个项目存在**。取消勾选，这个项目就从宿主的插件项列表里彻底消失。
- **宿主里的勾选 = 真的把它画到窗口上**。插件里勾上之后，你还得在「显示项目 → 插件项目」里再勾一次。

两个都勾了才会出现。另外，屏幕边缘那几行浮字如果看着像插件输出，很可能其实是**鼠标悬停提示**（tooltip）——那一行是插件按自己的模板拼的，和窗口里的显示项完全独立。

## 选项设置

打开方式二选一：

- 在窗口/任务栏上**右键点任意一个「电源-xxx」项目** →「插件选项」；
- 或「其他功能」→「插件管理」→ 选中「长城电源监控」→「选项」。

对话框分三块。

### 上半部分：11 个内置项

勾选 = 显示；选中一行用「上移 / 下移」调顺序；还有「全部显示」「恢复默认」。右侧「当前值」是实时读数，方便你核对哪一项是什么。

### 中间：4 个组合项（一个项目里放多个值）

每个组合项有：启用勾选框、名称、模板、实时样例预览。

模板就是普通文本 + 占位符，比如：

```
{vin}V {iin}A {pin}W {rpm}RPM {temp}℃        →  226V 0.53A 153W 718RPM 28℃
+12V {v12}  +5V {v5}  +3.3V {v33}            →  +12V 11.93  +5V 4.99  +3.3V 3.32
```

组合项默认**不带标签**，窗口上只显示拼好的那一串，正好能当「一行概览」。名称可以改，改了宿主列表里也跟着变。

不想记占位符名字：模板框右边有个下拉，每项都写着 `{vin}  输入电压 V` 这样的对应关系，选一下就插到光标处。

![占位符下拉](screenshots/placeholders.png)

可用的占位符（大小写不敏感，未知的会原样输出）：

| 占位符 | 含义 | 输出格式 | 占位符 | 含义 | 输出格式 |
|---|---|---|---|---|---|
| `{vin}` | 输入电压 | 整数 V | `{v5}` | +5V | 两位小数 |
| `{iin}` | 输入电流 | 两位小数 A | `{v33}` | +3.3V | 两位小数 |
| `{pin}` | 输入功率 | 整数 W | `{v5sb}` | +5Vsb | 两位小数 |
| `{rpm}` | 风扇转速 | 整数 RPM | `{vm12}` | -12V | 两位小数 |
| `{temp}` | 电源温度 | 整数（℃ 要自己敲） | `{kwh}` | 累计电量 | 两位小数 kWh |
| `{v12}` | +12V | 两位小数 | | | |

### 下半部分：鼠标悬停提示

单独一个模板框，用同一套占位符，默认：

```
长城电源 {vin}V {iin}A {pin}W  {v12}V/{temp}℃/{rpm}RPM
```

留空 = 不显示这一行。它和上面的显示项互相独立，**改完立刻生效**，鼠标移开再移上去就能看到。

## 11 个内置项

| 显示名 | ItemId | 样例 | 说明 |
|---|---|---|---|
| 电源-输入电压 | GWPSUVIN | `220 V` | 市电输入电压 |
| 电源-输入电流 | GWPSUIIN | `0.34 A` | 两位小数 |
| 电源-输入功率 | GWPSUPIN | `73 W` | |
| 电源-风扇转速 | GWPSURPM | `644 RPM` | 设备上报的实际转速（停转时为 0） |
| 电源-温度 | GWPSUTEMP | `28 ℃` | 电源内部温度 |
| 电源-+12V | GWPSUV12 | `11.93 V` | 主路输出 |
| 电源-+5V | GWPSUV5 | `5.00 V` | |
| 电源-+3.3V | GWPSUV33 | `3.32 V` | |
| 电源-+5Vsb | GWPSUV5SB | `5.02 V` | 待机 5V |
| 电源--12V | GWPSUVM12 | `11.93 V` | 文本给绝对值（`11.93` 即 −11.93 V） |
| 电源-累计电量 | GWPSUKWH | `0.17 kWh` | 两位小数 |

数值都来自设备本身，除标定系数外没有二次加工。

## 配置写在哪

宿主通过 `EI_CONFIG_DIR` 告诉插件配置目录，实际路径是：

```
%APPDATA%\TrafficMonitor\plugins\GwPsuTrafficMonitor.ini
```

结构：

```ini
[Layout]
Order=IIN,VIN,PIN,RPM,TEMP,V12,V5,V33,V5SB,VM12,KWH
VIN=1
TEMP=0

[Custom]
T1_Enable=1
T1_Name=电源-概览
T1_Text={vin}V {iin}A {pin}W {rpm}RPM {temp}℃

[Tooltip]
Text=长城电源 {vin}V {iin}A {pin}W  {v12}V/{temp}℃/{rpm}RPM
```

文件是插件自己按 **UTF-16LE + BOM** 整份写出的。早期版本用 `WritePrivateProfileStringW`，实测进程退出快时会丢掉后面的段（`[Custom]` 整块消失），所以改成了自己写文件 + `FlushFileBuffers`。

## 刷新与容错

- 取值节流 **500 ms**：宿主无论怎么频繁重绘，实际 USB 传输最多每 0.5 秒一次。
- 单次传输超时 400 ms；连续 2 次失败就关闭句柄，下次刷新重连（拔插线、重新枚举后可自愈）。
- 解析强制校验帧头 `00 AA 7E 81`，写命令的 ACK（回显请求值）不会被当成状态。
- 取不到数据时保留上一次的值，不输出 0，避免曲线出现假掉零。

## 已知限制

- **不要和官方 `GWpowerSmartControl.exe` 同时开**：两边会抢同一个设备的帧。
- 与同作者的 FanControl 插件同时运行会各自打开独立句柄，可能偶发互相抢帧（表现为某一次刷新被跳过，最多慢一拍）。不建议两个都开着高频读。
- 插件不改变风扇曲线，只做显示。
- 累计电量是设备内部计数，若曾被清零命令（`AA 7E 80 00 00 02`）清过，会从 0 重新累加，属设备行为。

## 构建

需要 Visual Studio 的 C++ 生成工具（MSVC），源码是单文件自包含的：

```powershell
pwsh -File build.ps1
pwsh -File build.ps1 -Deploy -PluginsDir "D:\Tools\TrafficMonitor\plugins"
```

要点：

- **必须带 `/utf-8`**：源码是无 BOM 的 UTF-8，否则 MSVC 按 GBK 解析中文会报 C4819 / 花括号错乱。
- `test/TestPlugin.cpp` 是模拟宿主加载流程的冒烟测试：`LoadLibrary` → `TMPluginGetInstance` → `GetAPIVersion` → `OnInitialize` → `GetInfo` → 枚举 `GetItem`，再打印每项文本与 tooltip。没有 TrafficMonitor 也能验证协议通不通。

```powershell
cd test
cl /nologo /utf-8 /EHsc /MT /I..\src TestPlugin.cpp /link user32.lib
.\TestPlugin.exe ..\GwPsuTrafficMonitor.dll
```

## 协议速查

| 项 | 值 |
| --- | --- |
| 设备 | VID `0x04D8` / PID `0x003F`，UsagePage `0xFF00` / Usage `0x0001`，65 字节报文 |
| 读状态 | 发 `00 AA 7E 82 00 00 00`，收 `00 AA 7E 81 ...` |
| 字段（小端 u32） | Vin@4、Iin@8(/1024)、Pin@12、RPM@16、+5V@21(/102.79)、+12V@25(/80.46)、+5Vsb@29(/102.85)、+3.3V@33(/102.99)、-12V@37(/43.26)、Temp@41、kWh@45(/6000) |

完整协议（含写命令、分步下发规则、各种坑）见姊妹项目 [FanControl.GreatWallPsu 的 docs/protocol.md](https://github.com/gtyphoon/FanControl.GreatWallPsu/blob/main/docs/protocol.md)。

## 免责声明

- 本项目**非官方**，与长城电源无关；逆向仅用于互操作，未分发官方程序的任何代码或资源。
- 作者不对硬件损伤、数据丢失或保修失效负责。
- `src/PluginInterface.h` 版权归 zhongyang219，按其 "Anti 996" License 使用，全文见 [LICENSES/TrafficMonitor-Anti996.txt](LICENSES/TrafficMonitor-Anti996.txt)；其余代码为 [MIT](LICENSE)。
