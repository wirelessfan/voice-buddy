---
name: voice-buddy-ci
description: 为 voice-buddy 建立或维护 GitHub CI 回归：多平台编译矩阵、C 静态检查、host 侧单元测试、固件体积与 RAM/栈预算、端云协议一致性、OTA/低功耗门禁，以及硬件在环的可选验证。
---

# voice-buddy CI 与回归维护

目标（`products/目标.txt` 6.5）：利用 AI 开发，并能通过 GitHub CI 集成回归与长期维护。本 skill 用于编写/修改 `.github/workflows/`、CMake/Makefile 与测试脚本。

## 1. 门禁分层

| 层级 | 触发 | 内容 | 失败处理 |
|---|---|---|---|
| L1 快速门禁 | 每次 push / PR | C 编译（host/linux 目标）、静态检查、格式检查、单元测试 | 阻断合并 |
| L2 平台矩阵 | PR / main | `xr-buddy`、`esp-buddy`、`bk-buddy`、`linux-buddy`、`win-buddy` 交叉编译 | 阻断合并（未就绪平台标记 allowed-to-fail 并列出issue） |
| L3 资源预算 | PR | 固件体积、`.bss`/`.data`、堆峰值、任务栈高水位 | 超阈值阻断或告警 |
| L4 端云/协议 | PR | 协议帧编解码、会话恢复、记忆同步的 host 侧模拟测试 | 阻断合并 |
| L5 硬件在环 | 手动/定时 | 真板烧录、音频/AEC、WiFi、OTA 掉电、功耗测量 | 自托管 runner，失败记录日志，不伪造通过 |

## 2. 必查项目

- **工具链可复现**：固定编译器版本与 SDK 版本；外部 gitee 依赖用固定 tag/commit 拉取并缓存，不使用浮动 `master`。
- **静态检查**：`gcc -Wall -Wextra -Werror`（host 目标）、`cppcheck` 或等价工具；重点查未初始化变量、数组越界、格式化字符串、资源泄漏。
- **格式一致**：统一 clang-format 配置，CI 中 `--dry-run --Werror`。
- **单元测试**：OSAL 在 host 上有 mock/pthread 实现，使 `sdk/` 与 `app/` 的核心状态机（会话、OTA、低功耗、协议编解码）无需硬件即可回归。
- **资源预算**：每次构建产出 `size` 报告并与基线对比；音频/网络热路径禁止新增动态分配。
- **密钥安全**：CI 中使用 GitHub Secrets 注入凭证；扫描提交中是否误入 token、私钥、设备证书、本机绝对路径。
- **许可证**：引入第三方代码时记录来源与许可，禁止许可不明的整块源码合入。

## 3. 推荐工作流骨架

```yaml
name: ci
on: [push, pull_request]
jobs:
  host-check:
    runs-on: ubuntu-latest
    steps:
      - uses: actions/checkout@v4
      - name: static check
        run: |
          cppcheck --enable=warning,performance,portability --error-exitcode=1 sdk products
      - name: host unit tests
        run: cmake -S . -B build-host -DVB_TARGET=linux && cmake --build build-host && ctest --test-dir build-host --output-on-failure
      - name: size report
        run: python3 tools/size_report.py build-host
```

平台编译矩阵按各平台工具链就绪程度逐步加入，未就绪平台以显式注释和 issue 链接标记，不静默跳过。

## 4. 与硬件赛道的边界

- `hw_design/` 的 EDA 流程与比赛规则见 `hw_design/workflow/`；硬件侧不纳入固件编译矩阵。
- CI 可读取 `hw_design/` 导出的引脚/配置清单做一致性检查（避免板级引脚与 `products/*/config/` 漂移），但不直接读写 `.eprj3`。

## 5. 交付前自检

- [ ] 本地执行与 CI 完全相同的命令并通过？
- [ ] 新增或修改的代码是否被至少一项 L1–L4 检查覆盖？
- [ ] 资源预算（体积 / RAM / 栈）有基线与对比结果？
- [ ] 外部依赖固定版本，无浮动分支与本机绝对路径？
- [ ] 无密钥泄露，第三方代码来源与许可已登记？
- [ ] 硬件在环未实际运行的项是否标注为「待样机验证」而非通过？
