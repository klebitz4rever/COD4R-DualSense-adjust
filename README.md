# COD4R DualSense → DualShock 4 HID 适配（v1.0.0）

把 USB 连接的 **DualSense（PS5 手柄）** 呈现为一个**真正的虚拟 DualShock 4 HID 设备**
（`VID_054C / PID_09CC`，"Wireless Controller"），让《使命召唤 4：现代战争重制版》走它
**原生的 PS4 手柄路径**读取输入，获得 PS 按键图标与完整 PS4 布局支持。

补丁只有两个文件，放进游戏根目录，**启动游戏即生效**，不需要额外程序、启动脚本或常驻后台。

```
xinput1_3.dll       补丁主体（桥接 + XInput 纯转发，ViGEm 客户端内嵌）
dualsense_ds4.ini   配置
```

## 与旧版（XInput 方案）的区别

旧版本把 DualSense 模拟成一个 **XInput 手柄**，游戏按 Xbox 手柄读取（Xbox 图标），并在
`XInputSetState` 上截取震动。本重制版换成完全不同的输入通道：

| | 旧版（XInput 方案） | 本版（v1.0.0 重制） |
| --- | --- | --- |
| 输入通道 | 虚拟 XInput 手柄 | 虚拟 DualShock 4 HID 设备 |
| 游戏里的按键图标 | Xbox 布局 | PS 布局（游戏识别为 DS4） |
| XInput 行为 | 被接管，模拟手柄 | **纯转发**给系统 DLL，行为与未安装补丁一致 |
| 输入注入方式 | 进程内代理 XInput | 系统级 HID 设备，无 IAT 修改 |
| 手柄未连接时 | 仍存在虚拟手柄 | **不创建任何手柄** |

## 虚拟手柄只在插着手柄时存在

补丁会持续检测 DualSense 是否连接，**只有检测到才创建虚拟 DualShock 4**：

| 状态 | 游戏里看到的手柄 |
| --- | --- |
| 没插 DualSense | 无任何手柄（纯键鼠不会弹出"切换到控制器"提示） |
| 插着 DualSense | 一个 DualShock 4（PID_09CC） |
| 游戏中拔出手柄 | 虚拟手柄随之消失 |
| 游戏中插回手柄 | 虚拟手柄重新出现（约 1~2 秒内） |

只支持 USB 有线连接；蓝牙连接的 DualSense 不会被识别。

## 工作原理

```
DualSense USB HID (054C:0CE6, in=64 / out=48)
   │  读 0x01 输入报告（约 250Hz）
   ▼
xinput1_3.dll（在游戏进程内）
   │  重排为 DS4 布局：摇杆 / 面键 / 十字键 / 肩键 / L2R2 / PS / 触摸板点击
   ▼
ViGEmBus → 虚拟 DualShock 4 (054C:09CC, "Wireless Controller", in=64 / out=32)
   │  游戏自己的 PS4 HID 解析器读取
   ▼
游戏发出 DS4 0x05 输出报告（震动）
   │  ViGEm 回调
   ▼
xinput1_3.dll
   │  HID 0x02 报告：震动马达 + 绿色灯带 + 自适应扳机效果
   │  同时写 DualSense 4 声道音频端点（40Hz 方波触觉）
   ▼
DualSense 实际反馈
```

### 为什么补丁叫 xinput1_3.dll

游戏 exe 的导入表里有 `XInput1_3.dll`，Windows 加载器会在游戏入口点之前加载它。这是唯一
"放两个文件就自动生效"的挂载点。

`h1-mod.exe` 会把 `h1_sp64_ship.exe` 映射进**自己的进程**，所以补丁按 `h1*` 进程识别，并等
游戏映像出现后再创建虚拟手柄；直接运行游戏 exe 时则以主进程身份立即创建。

补丁的 11 个导出函数全部原样转发给系统 `xinput1_3.dll`，不创建、不接管任何 XInput 设备。

没有任何 IAT 修改、没有代码注入、不修改游戏本体任何文件。

## 依赖

- **ViGEmBus 驱动**（虚拟手柄总线，1.21 已验证）。未安装或服务未运行时补丁静默失效，
  游戏按原样运行。
- Windows 10/11 x64。
- 手柄必须 USB 有线连接。
- `vigemclient.dll` 已作为资源内嵌在 `xinput1_3.dll` 中，首次运行释放到
  `%LOCALAPPDATA%\COD4R-DualSense\`，不需要额外文件。

## 安装

1. 关闭游戏。
2. 把 `xinput1_3.dll` 和 `dualsense_ds4.ini` 复制到游戏根目录（与 `h1_sp64_ship.exe` 同级）。
3. USB 线连接 DualSense。
4. 启动游戏（`h1-mod.exe` 启动器或直接运行游戏 exe 均可），控制方式设为「手柄」。

卸载：删除这两个文件即可。

## 配置（`dualsense_ds4.ini`）

| 段 | 键 | 默认 | 说明 |
| --- | --- | --- | --- |
| `[General]` | `Enable` | 1 | 总开关 |
| | `Log` | 0 | 1=写 `dualsense_ds4.log`（游戏目录） |
| | `UpdateHz` | 0 | 0=跟随手柄报告率（约250Hz）；>0 限制 |
| `[VirtualPad]` | `ProductId` | `09CC` | 虚拟 DS4 的 PID：`09CC`=v2，`05C4`=v1 |
| `[Vibration]` | `Enable` | 1 | 震动总开关 |
| | `ScalePercent` | 100 | 强度 0-200 |
| | `FreqHz` | 40 | 音频触觉频率（20-300） |
| | `AudioHaptics` | 1 | 1=同时输出 40Hz 音频触觉 |
| `[Lightbar]` | `Enable`/`Red`/`Green`/`Blue` | 1/0/200/0 | 灯带，默认绿色 |
| `[AdaptiveTrigger]` | `Enable` | 1 | 自适应扳机 |
| | `RightMode` | `weapon` | R2：`off`/`feedback`/`weapon`/`auto` |
| | `RightStart`/`RightEnd`/`RightStrength` | 15/100/230 | 0-255 原始值 |
| | `LeftMode` | `feedback` | L2 模式 |
| | `LeftStart`/`LeftEnd`/`LeftStrength` | 15/100/240 | 0-255 原始值 |
| | `TriggerGate` | 0 | 0=始终生效；>0 时带 ±10 迟滞 |

修改 ini 后重启游戏生效。

## 排查

把 `[General] Log` 设为 1，进游戏后查看游戏目录的 `dualsense_ds4.log`：

- `bootstrap: proc=...` —— DLL 已被游戏进程加载
- `starting bridge (mode=...)` —— 游戏映像已就位（`game process` / `launcher mapped image`）
- `DualSense detected -> creating virtual DS4` —— 检测到手柄并创建虚拟手柄
- `virtual DS4 created (PID 09CC), visible=1` —— 虚拟手柄已出现在系统中
- `DualSense opened: 054C:0CE6 in=64 out=48` —— 手柄已打开
- `audio haptics: started` —— 40Hz 触觉已启动
- `game output: large=.. small=..` —— 收到游戏的震动报告
- `no DualSense present, waiting` —— 未检测到手柄，虚拟手柄不创建（正常）

## 构建

需要 Visual Studio（MSVC x64）：

```powershell
powershell -ExecutionPolicy Bypass -File build.ps1
```

产物：

- `dist\xinput1_3.dll`（补丁）
- `dist\dualsense_ds4.ini`（配置）
- `build\COD4R-DualSenseHost.exe`（可选自检宿主，不随补丁分发）

自检：

```
build\COD4R-DualSenseHost.exe --selftest --seconds=8
```

## 已知限制

- 自适应扳机是按扳机位置/配置的近似实现，游戏不会告知武器或开火状态。
- 虚拟 DS4 不携带触摸坐标、陀螺仪和加速度计；触摸板"按下"映射到触摸板点击位，可用。
- 只支持 USB；蓝牙输出报告需要 CRC，未实现。
- 只支持一个 DualSense。
- 仅建议单人使用；联机模式使用第三方输入转发存在反作弊风险。

## 目录

```
src/
  dsh.h             公共声明、配置结构
  dualsense.cpp     DualSense HID 设备层（读/写/扳机/灯带/40Hz 音频）
  vigem_host.h/.cpp ViGEm 客户端封装 + 内嵌资源释放
  host_core.h/.cpp  桥接核心（配置、输入泵、supervisor、日志）
  xinput_proxy.cpp  补丁入口：DllMain + XInput 纯转发
  xinput1_3.def     导出定义
  main.cpp          可选自检宿主（不随补丁分发）
resources/          内嵌 ViGEm 客户端的资源脚本与版本信息
third_party/        vigemclient.dll（打包用）与来源说明
config/             dualsense_ds4.ini
test/               验证工具（报告回环、进程内加载、启动链模拟）
dist/               构建产物
build.ps1           构建脚本
```

## 第三方组件

`third_party/vigemclient.dll` 为 [ViGEmClient](https://github.com/nefarius/ViGEmClient)
（Nefarius Software Solutions，MIT 许可）的用户态客户端库，仅用于创建虚拟 DualShock 4。
