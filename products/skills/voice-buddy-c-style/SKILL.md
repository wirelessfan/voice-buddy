---
name: voice-buddy-c-style
description: 为 voice-buddy 编写或修改 C 代码时应用项目编码宪法：精简 C、不用 C++、结构体+函数表的轻量 OOP、register+cb 解耦、克制静态变量与宏、完整注释、低内存开销，并为 JerryScript 扩展预留边界。
---

# voice-buddy C 编码风格与轻量 OOP

当在 `sdk/` 或 `products/*-buddy/` 中新增、重构、评审 C 代码时使用本 skill。风格约束来自 `products/目标.txt` 第 6.4、7 条，是硬性要求而非偏好。

## 1. 不可违背的原则

1. **纯 C（C99/C11），不使用 C++ 框架**，不引入 C++ 编译器依赖。
2. **轻量 OOP**：用「实例结构体 + 操作函数表 + 注册」实现复用，不用继承链、不用复杂宏框架。
3. **register + callback 解耦**：平台/上层通过注册注入能力，公共代码不 `#ifdef` 平台分支。
4. **不过度保护**：只在外部边界（网络输入、OTA 包、音频帧长度、缓冲区写入）做必要校验；不做层层断言与无意义的抽象间接层。
5. **不要大量静态变量**：状态放显式 `ctx`，由调用方持有；确需单例时全模块最多一个并注明生命周期与初始化顺序。
6. **开销轻**：避免高频音频/网络路径上的动态分配；缓冲区上限编译期可见，便于 CI 统计 RAM/栈。
7. **注释完整**：每个公开头文件说明职责、所有权、线程上下文与失败语义；非显然的算法与状态转换写「为什么」。

## 2. 命名与文件约定

| 对象 | 约定 |
|---|---|
| 公开 API | `vb_<module>_<verb>()`，如 `vb_osal_task_create()` |
| 类型 | `vb_<module>_t` / `vb_<module>_ops_t` / `vb_<module>_cfg_t` |
| 事件回调 | `vb_<module>_on_<event>` |
| 错误码 | 负值枚举 `VB_ERR_<MODULE>_<REASON>`，模块分段，平台错误码不得穿透到应用层 |
| 宏 | 仅用于常量、位标志与必要的编译期裁剪；不做代码生成式元编程 |
| 私有符号 | `static` 函数/文件作用域变量，且文件作用域变量需注明为什么不能用 `ctx` |

## 3. 标准对象模板

```c
/* vb_foo.h — 模块职责：一句话说明 */
#ifndef VB_FOO_H
#define VB_FOO_H

#include "vb_types.h"

typedef struct vb_foo vb_foo_t;

/* ops: 平台或上层注入的能力；on_event 可为 NULL */
typedef struct {
    int (*init)(void *ctx, const vb_foo_cfg_t *cfg);
    int (*read)(void *ctx, void *buf, unsigned cap);
    void (*on_event)(void *ctx, int event, const void *data);
} vb_foo_ops_t;

/* 注册实例；sdk 不拥有 ctx 的所有权，调用方须保证其生命周期 */
int vb_foo_register(vb_foo_t *inst, const vb_foo_ops_t *ops, void *ctx);
int vb_foo_start(vb_foo_t *inst);
void vb_foo_stop(vb_foo_t *inst);

#endif
```

要点：
- `inst` 由调用方分配，`sdk` 只保存指针，不隐式 `malloc` 全局对象。
- 每个回调注明调用上下文（任务 / ISR / 定时器），ISR 中只允许投递消息，不做阻塞或分配。
- 返回值只使用统一错误码；`void` 回调必须能容忍 `ctx == NULL`。

## 4. 反模式（发现即改）

- 用 `#ifdef CONFIG_XR872` / `#ifdef CONFIG_ESP32` 把平台代码塞进 `sdk/` 或 `app/`。
- 一个 `.c` 里堆十几个 `static` 全局状态，模块不可重入、不可测试。
- 为了「防御」在每层函数入口重复判空与复制缓冲，导致音频帧路径多次 memcpy。
- 把芯片 SDK 的头文件、寄存器位定义或默认引脚号直接引入公共头文件。
- 用 C++ 特性（类、模板、异常、STL）或隐式依赖 C++ 运行时。
- 注释只复述代码（"i++ // 自增"），不说明约束、所有权与边界条件。

## 5. 交付前自检

- [ ] 改动是否仍然只用 C99/C11，且无 C++ 依赖？
- [ ] 新增状态是否都在实例 `ctx` 中，没有新增全局/静态变量？
- [ ] 平台差异是否全部通过 register + callback 注入？
- [ ] 公开头文件是否写清所有权、线程上下文与失败语义？
- [ ] 热路径无频繁 malloc、无多余拷贝，缓冲区上限明确？
- [ ] 错误码与日志是否符合统一约定，无平台原始错误码泄漏？
- [ ] 能否在 `linux-buddy` 或 CI 中编译并通过基础测试？
