# IP切换工具 - 需求文档

## 1. 项目概述

| 项目 | 说明 |
|------|------|
| 项目名称 | IP切换工具 (IPSwitch) |
| 项目类型 | Windows 桌面应用程序 (.exe) |
| 开发语言 | C++ |
| 目标平台 | Windows 10 及以上 |
| 核心功能 | 一键切换网卡 IP 地址（静态 IP ↔ DHCP 自动获取） |
| 使用前提 | 本机需有**已连接的有线以太网网卡**（不支持仅 Wi-Fi 场景） |

## 2. 需求背景

当前通过两个 `.bat` 脚本手动切换 IP 地址：

- `set-static-ip.bat` — 设置静态 IP（人脸识别场景）
- `set-dhcp-ip.bat` — 切换为 DHCP 自动获取（车间二楼门禁场景）

**痛点：**

- 需要手动找到 bat 文件并执行
- bat 脚本界面不直观
- 需要右键「以管理员身份运行」
- 没有操作反馈，不知道当前 IP 状态

**目标：** 封装为一个带图形界面的 exe 程序，一键操作，体验更友好。

## 3. 功能需求

### 3.1 主界面

```
┌─────────────────────────────────┐
│        IP 切换工具               │
│                                 │
│  当前状态: 静态IP 192.168.199.100│
│                                 │
│  ┌───────────┐ ┌──────────────┐ │
│  │ 人脸识别  │ │ 车间二楼门禁 │ │
│  └───────────┘ └──────────────┘ │
│                                 │
│  提示: 需要管理员权限运行        │
└─────────────────────────────────┘
```

- 窗口大小：约 400×250 像素，不可拉伸
- 窗口标题：IP切换工具
- 窗口居中显示
- 窗口置顶（TopMost），方便快速操作

### 3.2 按钮1：人脸识别

| 属性 | 值 |
|------|-----|
| 按钮文字 | 人脸识别 |
| 功能 | 将网卡设置为静态 IP |
| IP 地址 | 192.168.199.100 |
| 子网掩码 | 255.255.0.0（/16，与现有脚本一致；覆盖 192.168.0.0/16 网段） |
| 默认网关 | 无（不设置） |
| DNS | 不主动修改（与现有 bat 行为一致） |

**执行逻辑：**

1. 自动检测活动以太网网卡（见 4.2）
2. 执行 `netsh interface ipv4 set address interface=<索引> static 192.168.199.100 255.255.0.0`
3. 显示操作结果（成功/失败）

> **说明：** 从 DHCP 切回静态 IP 时，若之前 DHCP 分配过 DNS，旧 DNS 可能仍保留。若业务要求静态模式下也必须清空 DNS，需额外执行 `netsh interface ipv4 set dns interface=<索引> static none`（当前 bat 与 exe 第一版均不执行此步骤）。

### 3.3 按钮2：车间二楼门禁

| 属性 | 值 |
|------|-----|
| 按钮文字 | 车间二楼门禁 |
| 功能 | 将网卡设置为 DHCP 自动获取 |
| IP 地址 | 自动获取 |
| DNS | 自动获取 |

**执行逻辑：**

1. 自动检测活动以太网网卡（见 4.2）
2. 执行 `netsh interface ipv4 set address interface=<索引> dhcp`
3. 执行 `netsh interface ipv4 set dns interface=<索引> dhcp`
4. **分别检查**两条命令的退出码，任一失败则整体判定为失败
5. 显示操作结果（成功/失败，含具体错误信息）

### 3.4 状态显示

- 启动时及切换完成后，刷新当前网卡的 IP 配置状态
- **检测方案：** 调用 `GetAdaptersAddresses`（IP Helper API），读取适配器的 DHCP 启用标志及当前 IPv4 地址
- 状态格式示例：
  - 静态 IP 模式：`当前: 静态IP 192.168.199.100`
  - DHCP 模式：`当前: 自动获取IP`
  - 检测中：`正在检测...`
  - 检测失败：`未检测到以太网网卡`

### 3.5 操作反馈

- 点击按钮后，按钮文字变为「切换中...」并禁用，防止重复点击
- 网络切换在**后台线程**执行，避免 UI 卡顿；完成后回到 UI 线程更新界面
- 切换成功：显示绿色提示文字「✓ 已切换为人脸识别模式」或「✓ 已切换为自动获取IP」
- 切换失败：显示红色提示文字「✗ 切换失败：<具体原因>」（优先展示 netsh  stderr 输出，而非一律提示管理员问题）
- 3 秒后提示文字自动消失，状态栏恢复显示当前 IP 状态

## 4. 技术需求

### 4.1 管理员权限

- 修改 IP 配置需要管理员权限
- **方案（已选定）：** 在 exe 的 manifest 中嵌入 `requireAdministrator`（见 `app.manifest`），启动时自动弹出 UAC 提示
- 用户无需手动右键「以管理员身份运行」
- **取舍说明：** 此方案每次启动都会触发 UAC，即使用户仅查看状态。备选方案是 manifest 设为 `asInvoker`，仅在点击切换按钮时通过 `ShellExecuteEx(runas)` 提权；当前选用全程提权以简化实现

### 4.2 网卡自动检测

- 自动检测本机**已连接**的以太网网卡（排除虚拟网卡、回环适配器、Wi-Fi）
- 检测逻辑：
  1. 调用 `GetAdaptersAddresses` 枚举所有网络适配器
  2. 过滤条件：类型为以太网 (IF_TYPE_ETHERNET_CSMACD)、OperStatus 为 Up、非虚拟网卡
  3. 优先选择 FriendlyName 包含「以太网」或「Ethernet」的适配器
  4. 若检测到多个，选择第一个
  5. 若未检测到，界面提示「未检测到以太网网卡」
- **推荐用适配器 ifIndex 调用 netsh**（`name=<索引>`），避免中文网卡名称的编码问题。注意：netsh 参数是 `name=`，**不是** `interface=`

### 4.3 IP 切换实现

- **方案 A（推荐）：** 通过 `CreateProcess` 调用 `netsh.exe` 命令行
  - 优点：实现简单，与现有 bat 脚本逻辑一致
  - 缺点：依赖 netsh 外部命令

- **方案 B（备选）：** 调用 Windows IP Helper API（如 `GetAdaptersAddresses`、`NotifyIpInterfaceChange`）
  - 优点：更底层，不依赖外部命令
  - 缺点：直接修改 IP 仍需额外 API 或 WMI，实现复杂

**选择方案 A**，通过 `CreateProcess` 调用 netsh，与现有 bat 脚本行为一致。

### 4.4 字符编码

| 场景 | 编码要求 |
|------|----------|
| C++ 源码 | UTF-8（无 BOM） |
| bat 脚本 | **脚本体仅使用 ASCII 字符**，避免 cmd 在中文 Windows 下按 GBK 解析 UTF-8 文件导致乱码 |
| netsh 命令传参 | 优先使用 `interface=<ifIndex>` 数字索引，避免传递中文网卡名 |
| 若必须传网卡名 | 使用系统 ANSI 代码页（CP936）编码，**不要**对 netsh 参数使用 UTF-8 |

### 4.5 UI 框架

- **方案：** 使用 Win32 API 原生界面
  - 优点：无需第三方依赖，生成的 exe 体积小（< 1MB）
  - 优点：Windows 原生风格，启动快
  - 缺点：代码量稍多
- 不使用 MFC、Qt、Electron 等框架，保持轻量

### 4.6 编译与打包

**首选工具链：MinGW-w64 + Makefile**

| 项目 | 说明 |
|------|------|
| 编译器 | MinGW-w64 (g++) |
| 链接方式 | `-static` 静态链接，避免依赖 MinGW 运行时 dll |
| 输出 | 单个 exe 文件，无需安装 |
| 体积目标 | < 1MB |

**备选工具链：MSVC (Visual Studio)**

| 项目 | 说明 |
|------|------|
| 项目文件 | `.vcxproj` + `resource.rc`（嵌入 manifest） |
| 链接方式 | `/MT` 静态链接 CRT，避免依赖 msvcr dll |
| 输出 | 单个 exe 文件 |

## 5. 非功能需求

| 需求 | 说明 |
|------|------|
| 启动速度 | < 2 秒 |
| 操作响应 | 点击按钮后 < 3 秒完成切换 |
| 兼容性 | Windows 10 及以上 |
| 可靠性 | 切换失败时给出明确错误提示，不影响现有网络配置 |
| 易用性 | 双击即可运行，无需额外操作 |

## 6. 异常处理

| 场景 | 处理方式 |
|------|----------|
| 未以管理员运行 | manifest 自动提权，弹出 UAC |
| 未检测到以太网网卡 | 界面提示「未检测到以太网网卡」 |
| netsh 命令执行失败 | 界面提示「切换失败」+ netsh 返回的具体错误信息 |
| 网卡名称含中文 | 优先用 ifIndex 索引调用 netsh，绕过编码问题 |
| 多个以太网网卡 | 自动选择第一个活动的以太网网卡 |
| DHCP 切换时部分命令失败 | address 与 dns 命令分别检查退出码，任一失败即报失败 |
| 切换操作超时 | 后台线程设置超时（如 10 秒），超时后恢复按钮可用并提示失败 |

## 7. 文件结构

### 7.1 当前已有文件

```
ipswitch/
├── set-static-ip.bat     # 启动器（ASCII，双击运行）
├── set-static-ip.ps1     # 设置静态 IP 逻辑
├── set-dhcp-ip.bat       # 启动器（ASCII，双击运行）
├── set-dhcp-ip.ps1       # 切换 DHCP 逻辑
├── _detect-adapter.ps1   # 公共：检测已连接以太网网卡
├── build.bat             # 一键编译 IPSwitch.exe
├── app.manifest          # UAC 提权 manifest
├── resource.h            # 控件 ID 定义
└── README.md             # 本需求文档
```

### 7.2 计划中的文件（待开发）

```
ipswitch/
├── main.cpp            # 程序入口 + 窗口创建
├── network.cpp         # 网卡检测 + IP 切换逻辑
├── network.h           # 网卡检测 + IP 切换头文件
├── resource.rc         # 资源文件（嵌入 manifest、可选图标）
├── Makefile            # 编译脚本 (MinGW)
└── IPSwitch.exe        # 编译输出
```

## 8. 临时脚本说明

现有脚本已修复编码问题，结构为 **ASCII bat 启动器 + PowerShell 脚本**：

| 文件 | 作用 |
|------|------|
| `set-static-ip.bat` / `set-dhcp-ip.bat` | 纯 ASCII 启动器，避免 cmd 编码乱码 |
| `set-static-ip.ps1` / `set-dhcp-ip.ps1` | 实际逻辑，含中文提示，需管理员权限 |
| `_detect-adapter.ps1` | 检测第一个已连接的以太网网卡，返回 ifIndex |

**使用方式：**

1. **右键 → 以管理员身份运行** `.bat` 文件（必须，脚本内含 `#Requires -RunAsAdministrator`）
2. 自动检测第一个已连接的以太网网卡，无需硬编码「以太网」名称
3. 通过网卡 **ifIndex** 调用 netsh，避免中文网卡名的编码问题

核心命令（`<IDX>` 为自动检测到的网卡索引；netsh 参数必须用 `name=`，**不要**用 `interface=`）：

```bat
:: 设置静态 IP
netsh interface ipv4 set address name=<IDX> static 192.168.199.100 255.255.0.0

:: 设置 DHCP 自动获取
netsh interface ipv4 set address name=<IDX> dhcp
netsh interface ipv4 set dns name=<IDX> dhcp
```

> **编码注意事项：** bat 文件必须保持纯 ASCII。若在 bat 中直接写中文且文件以 UTF-8 保存，cmd.exe 会按 GBK 解析导致乱码（`'xxx' 不是内部或外部命令`，即截图中的问题）。中文提示放在 `.ps1` 文件中，C++ exe 的 UI 文字不受此限制。
