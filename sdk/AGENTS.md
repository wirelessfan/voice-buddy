# sdk/ — 设备无关公共层契约

> 本目录只放与具体芯片/板卡无关的公共抽象与可复用组件。平台实现一律放 `products/<platform>-buddy/`。分层依据见 `sdk/readme.txt`。

## 1. 分层与依赖方向

```
products/<platform>-buddy/  ──依赖──>  sdk/  <──依赖──  products/<platform>-buddy/（仅通过注册回调）
```

- `sdk/` **不得** include 任何芯片 SDK 头文件、WiFi 驱动头文件或板级引脚宏。
- `products/` 通过 `register` 把平台能力注入 `sdk/`，`sdk/` 通过 `callback` 把事件通知给上层；禁止反向直接调用平台函数。
- **公共框架落点**：`sdk/common/` 已实现设备无关的 `vb_platform_register()` 与 osal / wifi / net / audio / aec / pm / ota / cloud / log 契约头文件，XR872 × BK7258 共性调研见 `sdk/common/README.md`；新平台只需在 `products/<platform>-buddy/port/` 实现 ops 并注册，不改公共头。
- 建议的模块划分（按实际进度逐步建立，不要一次性铺空目录）：

| 模块 | 职责 |
|---|---|
| `osal/` | 任务、互斥/信号量、事件、定时器、队列、时间、内存统计 |
| `net/` | WiFi 配网/连接、lwIP 适配、HTTP/MQTT/WebSocket 抽象 |
| `audio/` | 麦克风/扬声器采集播放、AEC/唤醒/ASR 前端抽象 |
| `cloud/` | VPS 网关协议、对话会话、长期记忆、多模型适配 |
| `ota/` | 固件包校验、双分区切换、回滚标记 |
| `pm/` | 低功耗状态机、唤醒源管理 |
| `script/` | JerryScript 扩展点与安全沙箱边界 |

## 2. 第一批必做抽象（对应 `sdk/readme.txt`）

1. **`osal`**：统一 RTOS 接口，第一步对接 FreeRTOS → OSAL。至少覆盖 task、mutex、semaphore、queue、timer、sleep、tick/millis、malloc/free 统计。
2. **`wifi` / `lwip`**：统一 WiFi 扫描/连接/状态回调与 TCP/UDP/DNS 接口；**先以 xradio 的接口形态定基准**，再泛化到 ESP/BK/Linux/Win。
3. **`voice` / `aec`**：统一音频帧输入/输出、AEC 使能、打断唤醒事件与 ASR 结果事件；**先以 xradio 为准**，供 `xr-buddy` 与后续平台复用。

## 3. register + callback 解耦约定

统一采用「对象实例 + 函数表 + 注册」的轻量 C 面向对象写法，避免全局静态变量与平台宏扩散：

```c
/* sdk/ 中定义接口，不依赖任何平台实现 */
typedef struct {
    int (*init)(void *ctx);
    int (*connect)(void *ctx, const char *ssid, const char *pass);
    int (*send)(void *ctx, const void *buf, unsigned len);
    void (*on_event)(void *ctx, int event, const void *data); /* 平台/上层注入的回调 */
} vb_wifi_ops_t;

int vb_wifi_register(const vb_wifi_ops_t *ops, void *ctx);
int vb_wifi_start(void);
```

约定：
- 每个抽象模块只暴露 `vb_<module>_register()` / `vb_<module>_start()` / `vb_<module>_stop()` 与事件回调类型，业务代码面向接口编程。
- **禁止大量静态变量**：实例状态放在显式上下文结构体中，由注册时传入 `ctx`；确需单例时最多一个，并注明生命周期。
- **不过度保护**：不层层套宏、不做无意义的动态反射；只在对外边界（网络输入、OTA 包、音频帧长度）做必要校验。
- 头文件写清所有权（谁分配、谁释放）、线程上下文（是否可在 ISR 调用）与失败语义。

## 4. 横切约束

- **内存与栈**：资源受限于玩具级 SoC，关注静态 RAM、堆峰值与任务栈；禁止在高频音频/网络路径频繁 malloc；所有缓冲尺寸显式定义并可在 CI 中统计。
- **日志**：统一 `VB_LOG(level, fmt, ...)` 经 OSAL 输出，支持编译期裁剪；不直接 printf 到平台串口。
- **错误码**：统一负值错误码枚举，模块分段，禁止平台原始错误码穿透到应用层。
- **OTA**：固件包需签名/校验、双分区或安全回滚；升级过程掉电不能变砖；状态与版本可通过统一接口查询。
- **低功耗**：`pm` 管理运行/待机/深度睡眠状态机与唤醒源；WiFi/音频/云连接按状态启停，睡眠前释放或挂起外设。
- **脚本扩展**：JerryScript 仅通过受限绑定访问白名单能力（对话策略、灯效、表情、本地规则），不得直接操作底层内存或外设寄存器。

## 5. 修改本目录时的检查清单

- [ ] 新增/修改的头文件是否完全平台无关？
- [ ] 平台差异是否都通过 register + callback 注入，而非 `#ifdef`？
- [ ] 是否有新增全局/静态变量？能否改为实例 `ctx`？
- [ ] 是否定义了回调的线程上下文与重入约束？
- [ ] 是否补充了完整注释与单元测试/CI 编译覆盖？
- [ ] OTA / 低功耗 / 内存预算是否受影响？

配套 skill：`voice-buddy-c-style`、`voice-buddy-osal-port`、`voice-buddy-ota-lowpower`、`voice-buddy-ci`（见 `products/skills/README.md`）。
