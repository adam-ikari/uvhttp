---
id: dev-mode-not-in-ci
title: "ENABLE_DEV_MODE 从未进 CI"
category: project
status: active
tags: [ci, logging, cmake]
created: "2026-12-19T04:05:37"
updated: "2026-12-19T04:05:37"
---

<!-- compiled_truth -->
# ENABLE_DEV_MODE 从未进 CI

## 现象

`ENABLE_DEV_MODE` 默认 OFF（CMakeLists.txt:63），`.github/workflows` 里
没有任何配置打开它。它决定 `UVHTTP_FEATURE_LOGGING`：关闭时所有日志宏
被编成 no-op，日志调用点与 `uvhttp_logging` 的真实展开从未进过门禁。

这与 [[async-stop-untested-config]] 同一类：opt-in 开关存在，但没有任何
配置编译它。

## 验证

本地 `-DENABLE_DEV_MODE=ON` 完整构建并运行 ctest：143/143 通过，
说明该配置当前是健康的，缺的只是门禁。

## 修复（2754431）

- `.github/workflows/ci-pr.yml` build-matrix 增加 `dev-mode`（编译）
- `.github/workflows/ci-release-gate.yml` build-matrix 增加 `dev-mode`
  （run-tests: true）

## 教训

CMake option 与 CI matrix 应逐项对照：默认 OFF 的开关如果从未被打开，
它保护的代码就只是源码里的一段死路径。


## Timeline

- time: 2026-12-19T04:05:37
  kind: decision
  summary: "Created this page: ENABLE_DEV_MODE 从未进 CI"
  source: "2026-12-19 巡检：CMake option 与 CI matrix 对照"
  affects: [dev-mode-not-in-ci]

- time: 2026-12-19T04:05:37
  kind: decision
  summary: "dev-mode 已在 PR build-matrix 与 release-gate 中；本地 143/143"
  source: 2754431
  affects: [dev-mode-not-in-ci]

- time: 2026-12-19T04:05:37
  kind: decision
  summary: "dev-mode 进 PR/release-gate；本地 143/143"
  source: 2754431
  affects: [dev-mode-not-in-ci]
