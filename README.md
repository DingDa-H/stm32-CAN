# STM32-CAN：CAN 总线通信、UDS 诊断与 Bootloader 固件升级

基于 STM32F103C8T6（bxCAN）+ TJA1050 的 CAN 2.0B 项目：保留定时/触发/请求—应答通信、四种硬件滤波器实验、ADC 周期上报、ABOM=0 软件 Bus-Off 检测与恢复、报文超时监控和 UDS 诊断服务端演示；在此基础上完成了单 Bank Flash 的 UDS Bootloader 固件升级。发送板运行 UDS 客户端状态机，把内置的最小测试 App 镜像通过 ISO-TP/UDS 发送给运行 Bootloader 的接收板；接收板完成擦除、写入、CRC32 校验、元数据写入、复位后由 Bootloader 校验并跳转到 App，OLED 显示升级结果。整套流程无需 CAN 分析仪，两块板即可闭环验证。

代码按 配置层（Config）/ 设备驱动层（Device）/ 中间件（Middle）/ 应用层（APP）/ Bootloader 层（Boot）组织，接口边界参照 AUTOSAR 思路。

[![Platform](https://img.shields.io/badge/MCU-STM32F103C8T6-blue)]()
[![Bus](https://img.shields.io/badge/CAN-500kbps-orange)]()
[![Bootloader](https://img.shields.io/badge/UDS-Bootloader-green)]()
[![IDE](https://img.shields.io/badge/Toolchain-Keil%20MDK%205-green)]()

> 仓库地址：https://github.com/DingDa-H/stm32-CAN
> 详细操作手册（接线、逐键实验步骤、排障）见 `USAGE.md`；其中部分内容针对早期通信/诊断功能，Bootloader 固件升级流程以本 README §3 为准。

---

## 1. 硬件平台

| 项 | 配置 |
|---|---|
| MCU | STM32F103C8T6（Cortex-M3，72MHz，64KB Flash / 20KB RAM） |
| 时钟 | HSE 8MHz → PLL×9 → SYSCLK 72MHz，APB1 = 36MHz |
| CAN 收发器 | TJA1050（5V 供电，3.3V IO） |
| CAN 引脚 | PA11（CAN_RX）/ PA12（CAN_TX） |
| ADC | ADC1_IN0（PA0），12 位，单次转换，采样 55.5 周期，ADCCLK=12MHz |
| OLED | 128×64，软件模拟 I2C：PB8=SCL、PB9=SDA（开漏输出） |
| 按键 | PB1 / PB11（低有效）、PB12 / PB13（高有效） |
| 调试 | SWD（PA13/PA14） |

### CAN 位时序（500kbps）

```
量化时间 tq = Prescaler / F_APB1 = 6 / 36MHz
位时间     = (1 SYNC + 8 BS1 + 3 BS2) tq = 12 tq
波特率     = F_APB1 / (12 × 6) = 500kbps
采样点     = (1 + 8) / 12 ≈ 75%
```

`Core/Src/main.c` 的 `MX_CAN_Init` 关键项（App 目标）：

- 工作模式 `CAN_MODE_NORMAL`
- `AutoBusOff = DISABLE`（ABOM=0）：控制器不自动退出 Bus-Off，恢复由软件状态机执行（见 §2）
- `AutoRetransmission = DISABLE`：App 采用单次发送语义，仲裁失败或出错后不自动重发，由上层重试或丢弃
- `TransmitFifoPriority = ENABLE`（TXFP=1）：待发报文按装入发送邮箱的先后顺序发送，而不是按标识符和邮箱号排序
- `Prescaler = 6`，`SJW = 2TQ`，`BS1 = 8TQ`，`BS2 = 3TQ`

Bootloader 目标不使用 `Core/Src/main.c`，而是在 `User/Boot/boot_main.c` 的 `vBootCanInit()` 中单独初始化 CAN：除 `AutoRetransmission = ENABLE` 外，其余位时序、`AutoBusOff = DISABLE`、`TransmitFifoPriority = ENABLE` 与 App 相同；接收滤波器为全通。

> `TXFP=1` 是 ISO-TP 连续帧按序发送的必要条件之一。`can_tp_mid.c` 同时要求 3 个发送邮箱全部空闲（`ucDeviceCan_GetTxMailboxFreeLevel() == 3U`）才装入下一帧连续帧，即使发送优先级配置被改回 TXFP=0，也不会出现后装入低号邮箱的连续帧插队。

---

## 2. 软件架构

```
STM32-CAN/
├── Core/                            CubeMX 生成的启动、时钟、外设初始化（App 目标使用）
├── Drivers/                         HAL 库与 CMSIS
├── MDK-ARM/                         Keil 工程与编译产物
└── User/
    ├── Boot/                        Bootloader 专用代码（Bootloader 目标编译）
    │   ├── boot_main.c              Bootloader 启动、CAN 初始化、主循环、App 合法性校验与跳转
    │   ├── boot_uds.c/h             Bootloader UDS 服务分发与下载状态机
    │   ├── boot_flash.c/h           Flash 解锁、页擦除、半字写入与写入缓冲
    │   └── boot_crc.c/h             CRC32 计算（标准反射多项式 0xEDB88320）
    ├── Config/                      编译期配置层（只读参数）
    │   ├── project.h                节点类型、测试配置、OLED/按键公共宏、Bootloader 内存分区与元数据结构
    │   ├── can_cfg.c/h              Bus-Off 恢复参数、超时监控表、接收队列深度、ISO-TP 参数
    │   └── uds_cfg.c/h              UDS SID/NRC/DID、P2/P2*/S3、0x27 安全参数
    ├── Device/                      设备驱动层
    │   ├── can_device.c/h           CAN 收发（返回发送结果、失败计数）、接收环形队列、
    │   │                            滤波器下发、接收/Bus-Off 中断标志、ESR 快照、
    │   │                            进入/退出初始化模式
    │   ├── adc_device.c/h           ADC1 单次采样：校准、轮询超时保护、返回上次有效值
    │   ├── tim_device.c/h           TIM2 100ms 周期标志
    │   ├── oled_device.c/h          OLED 驱动（软件 I2C + 显存缓冲）
    │   ├── oled_font.c/h            字库
    │   └── botton.c/h               按键 GPIO 电平读取
    ├── Middle/                      中间件层
    │   ├── button_mid.c/h           按键事件状态机（消抖、单击/双击/长按）
    │   ├── can_sm_mid.c/h           Bus-Off 恢复状态机（CanSM 思路）
    │   ├── can_timeout_mid.c/h      报文超时监控（运行状态与超时判断）
    │   ├── can_tp_mid.c/h           ISO-TP 单帧/多帧收发、流控、连续帧按序发送控制
    │   └── uds_mid.c/h              会话、S3 超时、安全访问状态（原 App 层 UDS 服务器使用）
    └── APP/                         应用层
        ├── can_app.c/h              CAN 应用：滤波参数计算、发送板升级状态机、原有收发业务、ADC 周期上报
        ├── can_test.c/h             测试帧表、按索引发送、帧表长度查询
        ├── test_app_bin.c/h         内嵌最小测试 App 镜像（18,196 字节，0x4714，接收板显示 APP V2）
        ├── uds_app.c/h              表驱动服务分发、DID 读写回调（原 App 层 UDS 服务器）
        └── task.c/h                 任务入口：初始化、按键扫描、Bus-Off/超时/ISO-TP 任务、按节点类型分发
```

`*.bak` 是旧版本备份，不在 Keil 工程中，不参与编译。

### 两个编译目标与当前运行形态

Keil 工程包含两个目标：

| Keil 目标 | 链接地址 | 作用 |
|---|---|---|
| `Bootloader` | `0x08000000`（16KB） | 上电初始化、UDS 下载服务、擦写 App 区与元数据页、校验并跳转 App |
| `STM32-CAN` | `0x08004000`（48,128 字节 App 区） | 业务 App；按 `CAN_NODE_ROLE` 编译为发送板或接收板固件 |

当前代码的运行形态：

- **接收板 App（`CAN_NODE_ROLE == RECEIVER`）**：最小测试 App，上电在 OLED 显示 `APP V2`，主循环只刷新 OLED；它作为升级目标，不调用 `vtask()`，因此不运行原有的 CAN 业务、滤波实验和 App 层 UDS 服务器。
- **发送板 App（`CAN_NODE_ROLE == SENDER`）**：主循环调用 `vtask()`；单击 PB11 后由 `vSenderUpgradeTask()` 执行完整的 UDS 升级状态机。原有的发送业务代码仍在 `vCanAppSenderTask()` 中，但 PB11 触发发送 `0x555` 的分支已被升级启动分支替代。

### 初始化与运行流程

**Bootloader 目标（`User/Boot/boot_main.c`）**

```text
main()
 ├─ HAL_Init / SystemClock_Config
 ├─ vBootCanInit()
 │    ├─ CAN 500kbps、AutoRetransmission=ENABLE、TXFP=ENABLE
 │    ├─ 滤波器全通
 │    └─ vCanDeviceStart()
 ├─ vCanTpInit()
 ├─ vBootUdsInit()
 └─ while (1)
      ├─ vCanTpMainFunction()                   ISO-TP 超时处理
      ├─ 读取 CAN 接收队列，仅处理标准帧 0x7E0
      ├─ ucCanTpGetMessage() → ucBootHandleUdsService()
      │    └─ 通过 0x7E8 发送肯定响应或 7F <SID> <NRC>
      ├─ 若 ucBootIsResetRequested()==1：HAL_Delay(50) → NVIC_SystemReset()
      ├─ 若处于编程会话（0x02）：continue，不执行跳转
      └─ 上电满 BOOT_WAIT_MS（1000ms）且尚未检查过跳转：vBootJumpToApp()
```

**App 目标（`Core/Src/main.c`）**

```text
main()
 ├─ HAL_Init / SystemClock_Config / MX_GPIO_Init / MX_CAN_Init / MX_TIM2_Init / MX_ADC1_Init
 ├─ SCB->VTOR = BOOT_APP_BASE_ADDR（USER CODE 中设置）
 ├─ HAL_TIM_Base_Start_IT(&htim2)
 ├─ vOledInit / Button_Init
 ├─ vCanAppInit()
 │    ├─ 按 CAN_TEST_PROFILE 配置 Bank 0 滤波器
 │    ├─ 配置 Bank 1 诊断 ID 列表（0x7E0 / 0x7E8）
 │    ├─ vCanTimeoutInit()
 │    ├─ vCanTpInit()
 │    ├─ vUdsInit()
 │    └─ vCanDeviceConfigFilter / vCanDeviceStart / 激活 RX_FIFO0、BUSOFF、ERROR 中断
 ├─ vAdcDeviceInit()                             ADC 校准
 ├─ OLED 初始化
 │    ├─ RECEIVER：清屏并显示 "APP V2"（8x16 字库，位置 40,24）
 │    └─ SENDER：清屏
 └─ while (1)
      ├─ SENDER   → vtask()
      │    ├─ vBtnExecute()
      │    ├─ vCanSmMainFunction()
      │    ├─ vCanTimeoutTask()
      │    ├─ vCanTpMainFunction()
      │    ├─ vSenderUpgradeTask()              UDS 升级状态机
      │    └─ vCanAppSenderTask()               PB11 单击启动升级；保留原有发送业务
      └─ RECEIVER → vOledRefreshFromBuffer(OLED)  最小测试 App：只刷新 OLED
```

中断与任务的分工是固定的：接收中断把整帧写入驱动层环形队列（深度 `RX_QUEUE_SIZE = 16`，保留 1 个槽位判满，实际最多存 15 帧）并推进写指针，队列满时丢弃最新帧并累加溢出计数；Bus-Off 中断（`HAL_CAN_ErrorCallback`）只核验 `ESR.BOFF` 并置标志。所有确认、计时、恢复、刷屏都发生在任务上下文，中断里不延时、不阻塞。

### 参数下发路径

```
project.h 的 CAN_TEST_PROFILE / CAN_NODE_ROLE
  → can_app.c 的 vCanAppInit()：填写 CAN_FilterTypeDef（Bank 0、FIFO0、ID/掩码/模式/位宽）
  → can_device.c 的 vCanDeviceConfigFilter() / vCanDeviceStart()：交给 HAL 下发并启动

project.h 的 BOOT_APP_BASE_ADDR / BOOT_APP_END_ADDR / BOOT_META_ADDR / BOOT_WAIT_MS
  → boot_main.c：App 校验范围、元数据页地址、上电等待时间
  → boot_uds.c：0x31 擦除范围、0x34 地址/长度校验、0x37 元数据写入地址
  → can_app.c：发送板 0x34 请求地址、测试 App 长度与偏移

can_cfg.h/.c 的只读参数
  → can_sm_mid.c：L1/L2 恢复策略参数
  → can_timeout_mid.c：监控 ID 与超时阈值
  → can_device.c：接收环形队列深度（RX_QUEUE_SIZE）
  → can_tp_mid.c：ISO-TP 诊断 ID、缓冲区大小与 N_Cr/N_Bs/N_Cs 超时
```

四种滤波配置的参数全部集中在 `vCanAppInit()`；运行策略参数全部集中在 `can_cfg`，中间件与应用层不再硬编码数值。

### Bus-Off 检测与恢复（ABOM=0 软件策略）

> 以下逻辑位于 `vtask()` 任务链中；当前发送板 App 运行该任务链，接收板最小测试 App 不调用 `vtask()`，Bootloader 也未实现软件 Bus-Off 恢复。

1. **中断置标志**：`can_device.c` 的 `HAL_CAN_ErrorCallback` 判断 `CAN1` 且 `ESR.BOFF` 置位后写 volatile 标志；
2. **任务确认**：`vCanSmMainFunction()` 读取 ESR 快照（记录 TEC/LEC 供诊断），二次核验后连续计数 +1；
3. **分级等待**：连续次数 < `CanSMBorCounterL1ToL2` 走 L1 快恢复等待，否则 L2 慢等待；等待是任务内时间戳判断，不阻塞；
4. **恢复序列**：等待到期后调用驱动层 `ucCanDevice_EnterInitMode()` / `ucCanDevice_ExitInitMode()`（封装 `HAL_CAN_Stop()` / `HAL_CAN_Start()`，即请求进/出初始化模式；内含 HAL 状态锁 ERROR 时重跑 `HAL_CAN_Init()` 解锁），退出初始化后硬件仍需检测到 128 个连续隐性位才真正完成 Bus-Off 恢复；
5. **判定**：观察窗口 `CanSMBorTimeTxEnsured` 内无新 Bus-Off → 连续计数清零、恢复成功；窗口内再次 Bus-Off → 恢复失败，计数保留并重新评估 L1/L2。

恢复期间不重发被丢弃的报文，也不做发送重试（见 §9）。

### 报文超时监控

> 以下属于原有 `vtask()` 业务代码；当前发送板固件运行该任务链，接收板最小测试 App 不调用 `vtask()`。

`vCanTimeoutUpdate(ID)` 在收到目标报文时刷新最后接收时刻并清除超时标志（喂狗）；`vCanTimeoutTask()` 每圈判断"当前 tick − 最后接收 tick > 阈值"置超时标志；应用层 `ucCanTimeoutGetFlag(ID)` 查询并在对应行的数据区显示 `T-OUT`。当前监控两项：周期报文 `0x0789AB0F`（`Tim:` 行）和 ADC 上报帧 `0x400`（`Adc:` 行）。判断使用无符号减法，对 tick 溢出安全；`ucIsStarted` 防止上电未收到首帧时误报。配置（ID/阈值）在 `can_cfg`，状态在 `can_timeout_mid`，两者按下标一一对应。

### 原有 App 层 UDS 诊断服务（ISO-TP / ISO 14229）

在 CAN 驱动之上保留 ISO-TP 与 UDS 服务端，采用正常寻址：请求 `0x7E0`、响应 `0x7E8`。`can_tp_mid` 负责单帧/多帧收发与流控，`uds_mid` 维护会话、S3 超时和安全访问状态，`uds_app` 用 `static const` 服务表 + DID 表分发。

| 服务 | 说明 |
|---|---|
| `0x10` | 默认/编程/扩展会话，返回 P2/P2* |
| `0x3E` | TesterPresent，支持抑制肯定响应位 |
| `0x22` | 单 DID 读取：`F190` VIN、`F189` 软件版本、`F186` 当前会话、`F1A0` 自定义数据 |
| `0x2E` | 单 DID 写入：`F1A0`，需扩展/编程会话且安全解锁 |
| `0x27` | 种子/密钥；3 次错误锁定 10 秒，NRC `0x35/0x36/0x37` |

`0x27` 和 `0x2E` 仅在扩展/编程会话开放，默认会话返回 NRC `0x22`；`F1A0` 读写要求安全等级 1。固定种子 `0x1234`、Key 与 Seed 相同，仅用于台架验证。

> 这套 App 层 UDS 服务器当前只在接收板恢复调用 `vtask()` 的完整业务固件时运行；当前接收板最小测试 App 显示 `APP V2`，不执行 `vCanAppReceiverTask()` / `vUdsMainFunction()`。Bootloader 自身的 UDS 服务见 §3。

---

## 3. Bootloader 与 UDS 固件升级

### 3.1 Flash 分区与元数据

STM32F103C8T6 为 64KB Flash、1KB 页、16 位半字编程。本项目采用单 Bank 分区，参数定义在 `User/Config/project.h`：

| 区域 | 地址范围 | 大小 | 说明 |
|---|---|---|---|
| Bootloader | `0x08000000`–`0x08003FFF` | 16KB（4 页） | 上电启动、UDS 服务、擦写与跳转 |
| App 区 | `0x08004000`–`0x0800FBFF` | 47KB（`BOOT_APP_SIZE = 0xBC00 = 48,128` 字节） | 升级时整区擦除后写入；`0x31` 擦除 47 页 + 元数据 1 页 = 48 页 |
| 元数据页 | `0x0800FC00`–`0x0800FFFF` | 1KB（1 页） | 存放 16 字节 `stBootMetaTdf`，页内其余字节未使用 |

元数据结构（小端存储）：

```c
typedef struct
{
    uint32_t ulMagic;      // 固定 0x5A5A1234，标识元数据有效
    uint32_t ulAppLen;     // App 有效长度（字节），1..48128
    uint32_t ulCrc32;      // App 区前 ulAppLen 字节的 CRC32
    uint32_t ulVersion;    // App 版本号，当前固定写 1
} stBootMetaTdf;
```

- 元数据页由 Bootloader 在 `0x37` 服务中擦除并写入，正常升级不需要 ST-Link 单独烧录元数据；
- 首次直接用 ST-Link 烧录 App 到 `0x08004000` 时，若希望 Bootloader 直接跳转到该 App，需要同时烧录对应元数据；也可以不烧元数据，让接收板停留在 Bootloader 等待发送板升级；
- 元数据通过 `gen_meta.py <app.bin> <meta.bin>` 生成：魔数 `0x5A5A1234`、App 长度、`zlib.crc32(app)`、版本 `1`，按 `<IIII` 小端打包。

### 3.2 启动、校验与跳转

Bootloader 每次复位后先初始化 CAN/ISO-TP/UDS，然后在主循环中等待升级请求：

- 上电后 `BOOT_WAIT_MS = 1000ms` 内若收到 `10 02` 并成功进入编程会话，`ucBootIsProgrammingRequested()` 返回 1，主循环不再执行跳转，一直留在 Bootloader；
- 若未进入编程会话，上电满 1000ms 后调用一次 `vBootJumpToApp()`；不合法则返回并继续在主循环等待升级；
- 若未收到 `10 02`，但此前已处于编程会话后又通过 `10 01` 回到默认会话，会在下一次循环因已满 1000ms 而尝试跳转。

`vBootJumpToApp()` 执行以下校验，任一项失败均留在 Bootloader：

1. **MSP（栈顶地址）**：读取 `0x08004000` 处 4 字节，必须在 `0x20000000`–`0x20005000` 内且 8 字节对齐；
2. **复位向量**：读取 `0x08004004` 处 4 字节，必须在 `[BOOT_APP_BASE_ADDR, BOOT_APP_END_ADDR]` 内且 Thumb 位（bit0）为 1；
3. **元数据合法性**：`ulMagic == 0x5A5A1234`，且 `1 <= ulAppLen <= BOOT_APP_SIZE`；
4. **App 完整性**：对 `0x08004000` 起 `ulAppLen` 字节计算 CRC32，必须等于元数据中的 `ulCrc32`。

校验通过后依次执行：关闭 CAN 通知并停止 CAN → 关闭全局中断、停止 SysTick、清除挂起中断 → `SCB->VTOR = BOOT_APP_BASE_ADDR` → 设置 MSP 为 App 栈顶 → 跳转到 App 复位向量。App 的 `main.c` 在 `USER CODE` 中也设置了一次 `SCB->VTOR = BOOT_APP_BASE_ADDR`。

### 3.3 Bootloader UDS 服务

Bootloader 只实现升级所需的最小服务集，响应 ID 为 `0x7E8`，请求 ID 为 `0x7E0`；失败时主循环统一发送 `7F <SID> <NRC>`。与 `uds_cfg.h` 共用的时间参数为 `P2 = 50ms`、`P2* = 5000ms`。

| 服务 | 请求格式 | Bootloader 行为 |
|---|---|---|
| 诊断会话控制 `0x10` | `10 01` / `10 02`（支持抑制位 `0x80`） | 只支持默认会话 `01` 和编程会话 `02`；切换会话时清除安全解锁状态和全部下载状态；肯定响应 `50 <subFunc> 00 32 01 F4`，其中 `00 32` = 50ms，`01 F4` = 5000ms/10ms = 5000ms |
| 安全访问 `0x27` | `27 01`；`27 02 12 34` | 必须在编程会话；`01` 返回 `67 01 12 34`；`02` 校验 Key，当前固定 Seed=`0x1234`、Key=Seed；连续 3 次 Key 错误锁定 10 秒（NRC `0x37`），之前错误返回 `0x35`，达到上限返回 `0x36` |
| TesterPresent `0x3E` | `3E 00`（支持抑制位 `0x80`） | 返回 `7E 00`；当前未实现 S3 会话超时定时器 |
| ECU 复位 `0x11` | `11 01`（支持抑制位 `0x80`） | 返回 `51 01`；主循环等待 50ms 让响应发出后调用 `NVIC_SystemReset()` |
| 例程控制 `0x31` | `31 01 FF 00` | 必须在编程会话且已安全解锁；先发送 `7F 31 78`（响应挂起），再擦除元数据页 + 47 个 App 页（共 48 页），成功后返回 `71 01 FF 00`；擦除失败返回 NRC `0x72` |
| 请求下载 `0x34` | `34 00 44 <addr:4> <len:4>`（大端） | 必须在编程会话、已解锁且已执行 `0x31` 擦除；DFI 必须为 `0x00`，地址长度格式必须为 `0x44`；目标地址只允许 `0x08004000`，长度 `1..48128`；保存目标地址/总长度并进入下载状态；返回 `74 20 00 40`，即 `maxNumberOfBlockLength = 64` 字节 |
| 传输数据 `0x36` | `36 <blockSequenceCounter> <data:1..62>` | 必须在下载状态；块序列号从 1 开始，每次成功后加 1，到 `0xFF` 后回绕到 `0x00`；校验序列号、累计长度不越界；按 STM32F1 要求半字写入 Flash（奇数尾字节先缓存，下一块或 `0x37` 时补 `0xFF` 凑成半字）；成功返回 `76 <seq>`；序列号错误返回 NRC `0x73` |
| 请求退出下载 `0x37` | `37` | 必须已收满总长度；先发送 `7F 37 78`，处理尾字节，重新对 Flash 中的 App 计算 CRC32，擦除并写入元数据页，返回 `77`；Flash 操作失败返回 NRC `0x72` |

实现细节：

- `0x34` 响应 `74 20 00 40` 中的 `0x40` 是 UDS 报文最大块长度 64 字节；一条 `0x36` 请求包含 SID（1 字节）+ 块序列计数器（1 字节）+ 数据，因此每块最多携带 **62 字节**固件数据；
- 发送板每发送一块 `0x36` 都等待对应的 `76 <seq>`，确认后才推进偏移和序列号；
- `0x31` 和 `0x37` 都会先返回 `7F <SID> 78`，发送板收到后把当前等待超时从普通 1000ms 切换到 P2* 5000ms，避免擦除或 CRC 计算耗时导致误判超时；
- Bootloader 接收 0x7E0 前先检查 `IDE == CAN_ID_STD`；`can_device.c` 读取接收队列槽位前先清零 `StdId/ExtId`，避免扩展帧（`HAL_CAN_GetRxMessage()` 不写 `StdId`）复用槽位时残留旧的 `0x7E0` 被误判为诊断请求。

### 3.4 发送板升级状态机

发送板在当前工程编译配置 `CAN_NODE_ROLE == CAN_NODE_SENDER` 下，单击 PB11（`BUTTON_UP` 单击事件）置位 `ucUpgradeStartReq`，由 `vSenderUpgradeTask()` 在 `UPG_IDLE` 中初始化状态：`s_ulUpgOffset = 0`、`s_ucUpgBlockSeq = 1`、`s_ulUpgBinLen = s_ulTestAppBinLen`（18,196 字节，`0x4714`），随后按以下状态顺序自动执行：

```text
10 02                → 等待 50 02 00 32 01 F4
27 01                → 等待 67 01 12 34
27 02 12 34          → 等待 67 02
31 01 FF 00          → 等待 7F 31 78（切换 P2* = 5000ms）→ 等待 71 01 FF 00（擦除 48 页）
34 00 44 08 00 40 00 00 00 47 14
                     → 等待 74 20 00 40
0x36 循环            → 每块最多 62 字节，等待 76 <seq>；共 294 块
37                   → 等待 7F 37 78（切换 P2* = 5000ms）→ 等待 77
等待 100ms           → 给 0x77 留出 CAN 发送完成时间
11 01                → 发送成功：清屏并显示 "success"
```

- **数据分块**：内嵌测试 App 长度 18,196 字节，按每块 62 字节发送：`293 × 62 = 18,166` 字节，最后一块 30 字节，共 **294 块**。块序列号从 1 开始，第 255 块为 `0xFF`，第 256 块回绕为 `0x00`，最后一次为 `0x26`（38），完整覆盖了 `0xFF → 0x00` 的回绕路径；
- **超时规则**：普通响应等待超时 `1000ms`；收到 `7F <SID> 78` 后当前状态等待超时切换为 `UDS_P2_STAR_MS = 5000ms`；ISO-TP 发送失败时在 `UPG_TX_RETRY_TIMEOUT_MS = 500ms` 内重试，超时进入错误状态；
- **错误显示**：收到非 `0x78` 的 `7F <SID> <NRC>` 或等待超时后进入 `UPG_ERROR`，OLED 显示 `NRC:%02X(SID:%02X)`；本地错误码 `0xF0` 表示等待响应超时，`0xF1` 表示 ISO-TP 发送失败，二者不是标准 UDS NRC；错误界面停留 2000ms 后自动回到 `UPG_IDLE`，可再次触发；
- **成功显示**：发送 `11 01` 成功后清屏显示 `success`。接收板收到 `11 01` 应答 `51 01` 后复位；复位后 Bootloader 等待 1000ms，校验新写入的 App 和元数据通过后跳转到 App。当前测试 App 在 OLED 显示 `APP V2`。

### 3.5 关键实现与问题修复

1. **ISO-TP 连续帧发送顺序**
   - 问题现象：`0x34` 之前一直正常；发送板去掉每轮 OLED 刷新后主循环变快，`0x36` 第一块就失败，接收端报告连续帧序列错误，不返回 `76`，发送板超时后显示 `NRC:F0(SID:36)`。
   - 根本原因：原 `TXFP=0` 时，bxCAN 在多个待发邮箱之间按「标识符优先、编号小的邮箱优先」仲裁发送。所有连续帧都使用同一个标准 ID `0x7E0`，后装入低号邮箱的连续帧会先于较早装入高号邮箱的连续帧发出，导致接收端收到的连续帧序列号乱序。
   - 修复：App 与 Bootloader 均设置 `TransmitFifoPriority = ENABLE`（按装入邮箱的顺序发送）；同时 `can_tp_mid.c` 在 `emTpTxSendCF` 中仅当 3 个发送邮箱全部空闲时才装入下一帧连续帧。该修复与 `0x34` 的单帧请求无关，因此之前单帧流程未能暴露问题。
2. **扩展帧复用接收队列槽位**
   - `HAL_CAN_GetRxMessage()` 接收扩展帧时只写 `ExtId`、不写 `StdId`；环形队列槽位复用时可能残留上一次标准帧的 `StdId = 0x7E0`。已在读取前清零槽位 `StdId/ExtId`，并在 Bootloader 中同时检查 `IDE == CAN_ID_STD` 和 `StdId == CAN_ID_DIAG_REQ`。
3. **擦除/CRC 写元数据耗时**
   - `0x31` 擦除 48 页、`0x37` 计算 18KB 级 CRC32 并擦写元数据页均可能超过 1 秒，Bootloader 先回 `7F xx 78` 响应挂起，发送板按 P2* 5000ms 等待。

### 3.6 回归测试结果

已完成整链路回归测试（2026-12-28）：

- 发送板点击 PB11 启动升级，OLED 最终显示 `success`；
- 接收板收到 `11 01` 后复位，Bootloader 校验元数据与 CRC32 通过并跳转到新 App，OLED 显示 `APP V2`；
- 测试镜像 18,196 字节，共 294 个 `0x36` 数据块，包含块序列号 `0xFF → 0x00` 回绕；
- 回归测试覆盖升级主链路；原有通信、滤波和 App 层 UDS 服务端功能未在本次回归中逐项复测。

---

## 4. 编译期配置

`User/Config/project.h` 中的主要宏：

| 宏 | 当前取值 | 作用 |
|---|---|---|
| `CAN_TEST_PROFILE` | `ALL_PASS` / `16BIT_LIST` / `16BIT_MASK` / `32BIT_LIST` / `32BIT_MASK` | 选择原业务滤波器配置和发送帧表；Bootloader 固定使用全通滤波器，不受该宏影响 |
| `CAN_NODE_ROLE` | `SENDER` / `RECEIVER` | 选择 App 节点类型：发送板运行升级状态机，接收板当前为显示 `APP V2` 的最小测试 App |
| `BOOT_APP_BASE_ADDR` | `0x08004000` | App 起始地址（16KB Bootloader 之后） |
| `BOOT_APP_END_ADDR` | `0x0800FBFF` | App 结束地址（App 区共 47KB） |
| `BOOT_META_ADDR` | `0x0800FC00` | 元数据页地址（最后 1KB 页） |
| `BOOT_WAIT_MS` | `1000` | 上电后等待进入编程会话的时间（ms） |
| `BOOT_APP_SIZE` | `0xBC00`（48,128） | App 区总大小（字节） |
| `BOOT_MAGIC` | `0x5A5A1234` | 元数据魔数 |

UDS 参数在 `User/Config/uds_cfg.h`：`UDS_P2_MS = 50`、`UDS_P2_STAR_MS = 5000`、`UDS_S3_MS = 5000`、SID/NRC、DID、0x27 最大尝试次数 `UDS_SEC_MAX_ATTEMPTS = 3` 与锁定时间 `UDS_SEC_LOCKOUT_DELAY_MS = 10000`。发送板升级状态机使用其中的 SID 和 P2/P2* 参数；当前 Bootloader 仅使用 `0x10/0x27/0x3E/0x11/0x31/0x34/0x36/0x37` 所需子集，`S3` 超时未在 Bootloader 中实现。

运行期策略参数在 `User/Config/can_cfg.c/.h`：

| 参数 | 当前值 | 用途 |
|---|---|---|
| `CanSMBorCounterL1ToL2` | 2 | 连续 Bus-Off 次数达到该值转入 L2 慢恢复 |
| `CanSMBorTimeL1` | 100 ms | L1 快恢复等待时间 |
| `CanSMBorTimeL2` | 2000 ms | L2 慢恢复等待时间 |
| `CanSMBorTimeTxEnsured` | 300 ms | 恢复后观察窗口 |
| `CAN_ID_TIMING_MSG` / `CAN_TIMEOUT_TIMING_MS` | `0x0789AB0F` / 300 ms | 超时监控表条目（周期报文） |
| `CAN_ID_ADC_MSG` / `CAN_TIMEOUT_ADC_MS` | `0x400` / 300 ms | 超时监控表条目（ADC 周期上报帧） |
| `CAN_TIMEOUT_MONITOR_NUM` | 2 | 监控表条目数量 |
| `RX_QUEUE_SIZE` | 16 | 接收环形队列深度（`can_cfg.h`，取值 2~255；实际可存 15 帧） |
| `CAN_ID_DIAG_REQ` / `CAN_ID_DIAG_RESP` | `0x7E0` / `0x7E8` | UDS 诊断请求/响应标准 ID |
| `CAN_TP_RX_BUF_SIZE` | 64 | ISO-TP 单次重组缓冲大小；`0x36` 最大报文 64 字节（最多 62 字节数据） |
| `CAN_TP_N_CR_MS` / `CAN_TP_N_BS_MS` / `CAN_TP_N_CS_MS` | 1000 ms | ISO-TP 接收连续帧/等待流控/发送连续帧超时 |

常用固件组合：

| 场景 | 板 | `CAN_TEST_PROFILE` | `CAN_NODE_ROLE` | 说明 |
|---|---|---|---|---|
| 固件升级（当前主流程） | 发送板 | `ALL_PASS` | `SENDER` | 内置测试 App 镜像，PB11 单击启动 UDS 升级 |
| 固件升级（当前主流程） | 接收板 | `ALL_PASS` | `RECEIVER` | 最小测试 App（`APP V2`），同时需烧 Bootloader |
| 原业务全通联调 | A（发送板）、B/C（接收板） | `ALL_PASS` | `SENDER` / `RECEIVER` | 需恢复接收板 `vtask()` 并启用发送板原有触发分支 |
| 原滤波实验 | A（发送板）、B（被测接收板） | 相同目标测试配置 | `SENDER` / `RECEIVER` | 接收板需恢复 `vtask()` 才能显示滤波结果 |

工程当前设置为 `CAN_TEST_PROFILE = ALL_PASS`、`CAN_NODE_ROLE = SENDER`，直接编译得到发送板 App；烧录接收板需把 `CAN_NODE_ROLE` 改为 `RECEIVER` 重新编译。改宏之后必须重新编译再烧录，注意发送板 App 内嵌的测试 App 镜像仍是接收板固件。

---

## 5. 全通模式：五种业务通信行为

> 以下为原有发送/接收业务实现，位于 `vCanAppSenderTask()` / `vCanAppReceiverTask()`。当前接收板最小测试 App 不调用 `vtask()`，且发送板 PB11 单击已用于启动升级状态机，因此触发发送 `0x555` 的分支当前未启用；需要通过取消相关条件编译/注释恢复原业务联调。

全通配置下，发送板使用业务帧，不使用测试帧表；接收板按 ID 和帧类型分类显示。

| # | 行为 | 发起板 | 触发条件 | 发出的帧 | 对方动作与显示 |
|---|---|---|---|---|---|
| 1 | 定时发送 | A 板 | 上电自动，TIM2 每 100ms | `0x0789AB0F` 扩展数据帧，DLC=4 | 两板 `Tim:` 显示一致、同步递增 |
| 2 | 触发发送 | A 板 | 单击 PB11（KEY_UP） | `0x555` 标准数据帧，DLC=4 | 两板 `Tri:` 显示一致 |
| 3 | 请求—应答（数据帧请求） | B 板 | 单击 PB1（KEY_DOWN） | `0x777` 标准数据帧，DLC=0，仅作触发 | A 板回 `0x666` 标准数据帧，两板 `Req:` 更新 |
| 4 | 请求—应答（遥控帧请求） | B 板 | 单击 PB11（KEY_UP） | `0x789` 标准遥控帧，DLC=0 | A 板同样回 `0x666`，两板 `Req:` 更新 |
| 5 | ADC 周期上报 | A 板 | 上电自动，TIM2 每 100ms | `0x400` 标准数据帧，DLC=3（码值低字节在前，第 3 字节为序号） | B 板 `Adc:` 行显示十进制码值 |

显示细节：

- `Tim:`/`Tri:`/`Req:` 三条发送流各用独立数据缓冲、各自递增，互不影响；ADC 帧用独立缓冲，每次上报覆盖为本次采样值；
- 顺序固定为"先自增 → 再发送 → 再刷新"，发送板显示的就是实际发出的帧内容，两板数值一致；
- 发送失败（邮箱满或控制器未就绪）时：定时帧和 ADC 帧丢弃该周期，下一周期发送新值；触发/请求帧保持待发状态，重试的是已经准备好的同一帧数据，计数不会随重试累加；
- ADC 值发送板和接收板都显示 12 位十进制码值，5 字符定宽，便于两板逐值对照。

### OLED 布局（原发送/接收业务）

```
Tx:  / Rx:      第 1 行 (y=0)
Tim:            第 2 行 (y=12)   超时后数据区显示 "T-OUT"
Req:            第 3 行 (y=24)
Tri:            第 4 行 (y=36)
Adc:            第 5 行 (y=48)   十进制码值（5 字符定宽）；超时后同一区域显示 "T-OUT"
```

超时标记写在各自行的数据区，恢复后数据会覆盖标记，不需要额外的清除分支。当前升级固件不使用该布局：发送板只在升级完成/失败时显示 `success` 或 `NRC:%02X(SID:%02X)`，接收板最小测试 App 显示 `APP V2`。

### 原全通联调步骤（需恢复 `vtask()`）

1. A 板烧 `SENDER + ALL_PASS`（接收板需恢复接收任务），B 板烧 `RECEIVER + ALL_PASS` 完整业务固件，接好总线上电。
2. A 板开始定时发送，两板 `Tim:` 行数值一致并递增。
3. 按 B 板 PB1（数据帧请求）或 PB11（遥控帧请求），A 板均回 `0x666`，两板 `Req:` 行更新。
4. 超时实验：拔掉 B 板 CANH 线（或停掉 A 板）→ 约 300ms 后 `Tim:` 和 `Adc:` 两行数据区都变成 `T-OUT`；恢复接线后两行恢复为最新数据。ADC 帧单独停发时只有 `Adc:` 行超时，可用来验证两条监控项互不影响。

---

## 6. 四种硬件滤波器测试配置

> 以下为原有滤波实验源码行为；当前升级固件的 Bootloader 固定全通滤波，接收板最小测试 App 不运行滤波显示分支。进行滤波实验时需将接收板切换为调用 `vtask()` 的完整业务固件，并让发送板/接收板使用相同测试配置。

选中任一滤波配置后，发送板和接收板的行为一起切换：

- 发送板：按一次 PB11 发送测试帧表里的下一帧，测试数据首字节自增；OLED 显示 `Tx 序号/总数 累计次数`。
- 接收板：通用显示最近一帧通过滤波器的报文：第一行 `Std-D / Std-R / Ext-D / Ext-R 0xID`，第二行数据，第三行 `DLC` 和累计计数。
- `ALL_PASS` 仍保持 §5 的业务行为，不使用测试帧表。

### 配置明细

| 配置 | 滤波器设置 | 测试帧表 | 预期通过帧 |
|---|---|---|---|
| `ALL_PASS` | 32 位掩码，ID=0，掩码=0，全部放行 | 8 帧（不参与发送） | 全部通过 |
| `16BIT_LIST` | 16 位列表，Bank 0 的 4 个列表项：`0x345`、`0x000`、`0x234`、`0x567`（均为标准数据帧项） | 6 帧 | `0x345`、`0x567`（2/6） |
| `16BIT_MASK` | 16 位掩码，两组：`0x320~0x32F` 和 `0x200~0x2FF` 的标准数据帧（掩码含 IDE/RTR 匹配位 `0x10|0x08`） | 16 帧 | 两段范围内的 6 个数据帧（6/16） |
| `32BIT_LIST` | 32 位列表，两个列表项：标准 `0x123` 数据帧、扩展 `0x12345678` 数据帧 | 6 帧 | `0x123`、`0x12345678`（2/6） |
| `32BIT_MASK` | 32 位掩码，扩展 ID 的 bit8~bit28 等于 `0x123456`（即 `0x123456xx`），要求扩展帧、数据帧 | 8 帧 | `0x12345600/01/03/FF`（4/8） |

- `16BIT_MASK` 的掩码要求标准数据帧，帧表中 `0x201`、`0x321` 两个遥控帧被挡掉；若要放行需清掉 `0x10|0x08` 匹配位。
- `16BIT_LIST` 帧表中的 `0x234` 是遥控帧、列表项是数据帧项，因此不通过。
- 以上通过数量按当前代码与 RM0008 寄存器位布局推导，台面实测回填见 §9。

### 测试帧表概况

| 配置 | 条数 | 内容 |
|---|---|---|
| `ALL_PASS` | 8 | `0x12345600/01/03/FF`、`0x0789AB00/01/03/0F`，全部扩展数据帧 |
| `32BIT_MASK` | 8 | 与 `ALL_PASS` 相同 |
| `32BIT_LIST` | 6 | 标准 `0x123/0x234/0x345/0x456`、扩展 `0x12345678`、`0x0789ABCD` |
| `16BIT_MASK` | 16 | 四段 `0x100x/0x200x/0x300x/0x320x` 各 4 帧；每段第 2 帧为遥控帧 |
| `16BIT_LIST` | 6 | 标准 `0x123`、`0x234`（遥控）、`0x345`、`0x456`、`0x567`、`0x678` |

---

## 7. 滤波实验方法

```
A 板（SENDER + 目标测试配置）
   │ 每按一次 PB11，按顺序发送测试帧表里的下一帧；数据首字节自增
   ▼
B 板（RECEIVER + 同一测试配置，完整业务固件）
   通用显示最近一帧通过滤波器的报文，累计计数
```

1. A 板烧 `SENDER + 目标测试配置`，B 板烧 `RECEIVER + 同一测试配置`（接收板需恢复 `vtask()`），接同一条总线上电。
2. 反复按 A 板 PB11 直到帧表轮完一遍，记录 B 板显示的 ID 与计数。
3. 与 §6 的预期通过集合对照。

注意：

- 当前发送板 PB11 单击默认启动 Bootloader 升级状态机，进行滤波实验前需临时恢复原 `0x555`/测试帧发送分支，或使用独立测试分支；升级功能和滤波实验不要同时从 PB11 触发。
- `ALL_PASS` 接收分支只按固定 ID 显示业务帧（定时、触发、应答、ADC），不能当作"显示全部帧"的对照板。需要对照时用 CAN 分析仪，或给显示分支补通用模式。

---

## 8. 编译与烧录

### 8.1 Keil 工程与编译

1. Keil MDK-ARM 打开 `MDK-ARM/STM32-CAN.uvprojx`。
2. 工具栏 Target 下拉框选择目标：
   - `Bootloader`：输出 `STM32-CAN-Bootloader.hex`，链接地址 `0x08000000`，范围 `0x4000`（16KB）；
   - `STM32-CAN`：输出 `STM32-CAN-App.hex` / `.bin`，链接地址 `0x08004000`，范围 `0xBC00`（48,128 字节）。
3. 编译 App 前按 §4 修改 `User/Config/project.h` 的 `CAN_NODE_ROLE`（以及需要时的 `CAN_TEST_PROFILE`）。
4. F7 编译，F8 下载（ST-Link / J-Link）。Bootloader 和 App 是两个独立目标，修改后分别编译/烧录。

工具链：Keil μVision V5.24.2 + ARMCC V5.06 update 5（build 528），C99，-O1，microlib。编译产物在 `MDK-ARM/STM32-CAN/`。

- 新增 `.c/.h` 必须手动加入对应 Keil 目标分组（`User/Config` 已在头文件搜索路径）；`Boot/*.c` 属于 `Bootloader` 目标，`User/APP/test_app_bin.c` 只在 `CAN_NODE_ROLE == SENDER` 时参与 App 编译。
- Bootloader 目标不包含 `stm32f1xx_it.c`，由 `boot_main.c` 自己实现 `SysTick_Handler()`；App 目标使用 CubeMX 生成的启动与外设初始化。
- 最近一次干净构建参考占用（发送板 App，含 18,196 B 测试 App 镜像）：Code 20,016 B、RO-data 24,716 B、RW-data 316 B、ZI-data 3,172 B；Bootloader：Code 11,880 B、RO-data 372 B、RW-data 104 B、ZI-data 1,800 B。源码微调或重新生成代码后数值会有少量变化，App 占用必须保持在 `0xBC00` 以内。
- 工程由 CubeMX 生成，用户代码位于 `USER CODE BEGIN/END` 标记内；`.ioc` 已配置 CAN `Transmit Fifo Priority = Enabled`，重新生成后应确认 `main.c` 中 `TransmitFifoPriority = ENABLE` 仍存在。Bootloader 的 CAN 初始化在 `boot_main.c` 中独立维护，不受 CubeMX 重新生成影响。
- 编译可能出现条件编译下业务帧结构体未引用（`#177-D`）等警告，不影响功能。

### 8.2 烧录镜像与地址

项目根目录保留的参考产物：

| 文件 | 大小 | 烧录地址 | 说明 |
|---|---|---|---|
| `STM32-CAN-Bootloader.hex` | 34,812 B（Hex 文件） | `0x08000000` | Bootloader 固件 |
| `STM32-CAN-App-Sender.bin` | 44,804 B（`0xAF04`） | `0x08004000` | 发送板 App（内置 18,196 B 测试 App 镜像） |
| `STM32-CAN-App-Receiver.bin` | 18,196 B（`0x4714`） | `0x08004000` | 接收板最小测试 App（显示 `APP V2`） |
| `STM32-CAN-meta-Sender.bin` | 16 B | `0x0800FC00` | 发送板 App 元数据（`gen_meta.py` 生成） |
| `STM32-CAN-meta-Receiver.bin` | 16 B | `0x0800FC00` | 接收板最小测试 App 元数据 |

说明：

- 上述根目录镜像为 `2026-12-28` 的参考产物；若在 CubeMX 重新生成或修改源码后重新编译，请用新产物覆盖/重新生成对应 bin 和元数据；
- 元数据生成命令：`python gen_meta.py <app.bin> <meta.bin>`；若直接用 ST-Link 烧录 App，需同时烧写对应元数据到 `0x0800FC00`；若通过发送板升级接收板，Bootloader 会在 `0x37` 自动写入元数据页，不需要预先烧录元数据；
- `app_hex.txt` 为生成 `test_app_bin.c` 时使用的测试 App 字节数组文本，不参与 Keil 编译。

### 8.3 升级操作步骤（无 CAN 分析仪）

1. **准备两块板**
   - 两块板都烧录 Bootloader（`0x08000000`）；
   - 发送板烧录 `STM32-CAN-App-Sender.bin`（`0x08004000`）和 `STM32-CAN-meta-Sender.bin`（`0x0800FC00`），使其上电后能由 Bootloader 跳转到发送板 App；
   - 接收板首次可直接烧录 `STM32-CAN-App-Receiver.bin` + `STM32-CAN-meta-Receiver.bin`（或保持 App/元数据为空，让接收板每次上电都停留在 Bootloader 等待升级）。
2. **接线与上电**
   - 连接两板 CANH、CANL 和 GND，终端电阻按总线情况接入；
   - 两块板上电，接收板显示 `APP V2` 说明初始固件和跳转正常。
3. **启动升级**
   - 若接收板当前 App 合法，需要复位接收板，在 Bootloader 启动后的 **1000ms 等待窗口内**单击发送板 PB11；若超过 1000ms，接收板已跳转到 `APP V2`，不会处理 `10 02`，需要再次复位接收板并在 1 秒内点击发送板 PB11；
   - 若接收板没有合法 App/元数据，Bootloader 会一直停留在主循环，发送板随时单击 PB11 都可以开始升级；
   - Bootloader 收到 `10 02` 后进入编程会话并停止跳转检查，随后两板自动完成擦除、传输、CRC 校验、元数据写入、`11 01` 复位和跳转，无需按键或 CAN 分析仪；
4. **结果确认**
   - 升级成功：发送板 OLED 显示 `success`；接收板复位后 Bootloader 校验新 App 通过并跳转，OLED 显示 `APP V2`；
   - 升级失败：发送板显示 `NRC:<NRC>(SID:<SID>)` 2 秒后回到空闲；若接收板已被擦除，则停留在 Bootloader，可再次点击发送板 PB11 重试（从头执行 `10 02 → ... → 31 01 FF 00` 重新擦除并升级）。

---

## 9. 已知限制与后续计划

已实现并回归验证的主链路：Bootloader（`0x10/0x27/0x3E/0x11/0x31/0x34/0x36/0x37`）、单 Bank Flash 分区（16KB Bootloader / 47KB App / 1KB 元数据页）、元数据魔数/长度/CRC32 校验、MSP/复位向量/Thumb 位校验、发送板自动升级状态机（294 块、含块序列号 `0xFF → 0x00` 回绕）、OLED `success`/`NRC:%02X(SID:%02X)` 显示、ISO-TP 连续帧按序发送修复（`TXFP=1` + 发送邮箱全空闲才装入下一帧 CF）、CAN 接收槽位 `StdId` 残留与 `IDE` 过滤修复。

原有功能仍保留在源码中：ABOM=0 软件 Bus-Off 检测与 L1/L2 恢复、ESR/TEC/LEC 快照、报文超时监控（`0x0789AB0F` 与 `0x400` 各自独立判断）、ADC1_IN0 轮询采样与 `0x400` 周期上报、16 槽接收环形队列（实际可存 15 帧，满时丢最新帧）、发送结果检查与失败计数、恢复前中止挂起邮箱、ISO-TP 单帧/多帧收发（正常寻址 `0x7E0/0x7E8`）、App 层 UDS 服务 `0x10/0x3E/0x22/0x2E/0x27`（表驱动分发、会话/安全鉴权、3 次错误锁定 10 秒）。

已知限制：

- [ ] **单 Bank 擦除风险**：`0x31` 会先擦除元数据页和全部 47 个 App 页再开始 `0x36` 写入，升级中途掉电或总线长时间中断会使 App 区不完整；Bootloader 仍在，但必须重新升级或通过 ST-Link 重新烧录。无 A/B 双 Bank 回滚机制。
- [ ] **安全访问强度不足**：Bootloader 与 App 层 `0x27` 均为固定 Seed `0x1234`、Key=Seed，仅用于台架验证；未实现随机种子和实际种子-密钥算法。
- [ ] **S3 会话超时**：`uds_cfg.h` 定义了 `UDS_S3_MS`，当前 Bootloader 未实现 S3 超时定时器（进入编程会话后保持到会话切换或复位）；按要求未进行 S3 超时测试，列为已知限制。
- [ ] **Bootloader 协议范围有限**：只支持正常寻址 `0x7E0/0x7E8`；`0x10` 仅支持默认/编程会话；`0x34` 仅支持 `DFI=0x00`、`ALFID=0x44`、固定地址 `0x08004000` 和 4 字节长度；`0x36` 每块最多 62 字节；未实现 `0x36` 块级重传/断点续传，失败后需从 `0x31` 重新擦除。
- [ ] **字库/OLED 与显示限制**：Bootloader 没有 OLED 输出，升级过程只能通过发送板结果判断；发送板升级失败只显示 NRC 和 SID，不显示失败时的块序号/偏移；本地错误码 `0xF0`（等待超时）和 `0xF1`（ISO-TP 发送失败）不是标准 UDS NRC。
- [ ] **元数据与固件安全**：元数据只有一份，`0x37` 会把 CRC32 写入元数据页但不回读校验元数据内容；无固件数字签名、安全启动和版本防回滚；`ulVersion` 固定写 1。
- [ ] **测试 App 与接收板功能**：发送板内嵌固定最小测试 App（18,196 字节，`APP V2`），仅用于验证升级链路；当前接收板最小测试 App 只刷新 OLED，不运行原 CAN 业务、滤波实验或 App 层 UDS 服务器；要升级真实接收板业务 App，需要将新 App 二进制重新生成到 `test_app_bin.c` 并重新编译发送板。
- [ ] **升级结果校验有限**：发送板校验每个 `76 <seq>` 响应，但升级后不通过 `0x22` 回读软件版本/DID，也没有额外的应用层确认；升级后版本一致性依赖 Bootloader 的 CRC32 校验。
- [ ] **原有业务限制**：`0x22` 只支持单 DID；`0x2E` 只实现 `F1A0` 一个可写 DID，多 DID/变长 DID 尚未支持；App 层 `0x27` 固定种子 `0x1234`；Bus-Off 恢复不重发故障期间丢弃的报文，故障期间发送失败的事件帧由应用层重试，后续补发送队列；接收队列溢出计数 `ulDeviceCan_GetRxOverflowCount()` 和发送失败计数 `ulDeviceCan_GetTxFailCount()` 尚未在 OLED 显示；ADC 帧第 3 字节序号只发送不统计，接收端尚未用序号计算丢帧数。
- [ ] **滤波实验**：滤波配置通过集合尚未台面实测回填，`16BIT_MASK` 的遥控帧匹配位和 `16BIT_LIST` 的 `0x234` 列表项需实测确认；当前接收板最小测试 App 不运行滤波显示，恢复完整接收业务固件后才能做滤波实验。
- [ ] **帧数据完整性**：业务帧数据完整性只校验 DLC，没有 CRC 或帧计数域（升级传输由 UDS `0x36` 块序列号和 Bootloader CRC32 保护）。
- [ ] **按键**：PB12/PB13 已在按键模块注册，但 GPIO 初始化未配置；当前 CAN 业务不使用这两个按键。

---

## 10. 相关项目

- 多任务系统与分层架构实践：[DingDa-H/stm32f1_rtos](https://github.com/DingDa-H/stm32f1_rtos)（FreeRTOS + 四层架构，本项目 Config/Device/Middle/APP 分层与其同源）
