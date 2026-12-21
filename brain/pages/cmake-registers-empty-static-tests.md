---
id: cmake-registers-empty-static-tests
title: "static 关闭时空壳测试仍被 ctest 注册"
category: project
status: active
tags: [test, static-files, ci, cmake, false-positive]
created: "2026-12-16T23:58:13"
updated: "2026-12-16T23:58:44"
---

<!-- compiled_truth -->
# static 关闭时空壳测试仍被 ctest 注册

## 现象

默认构建 `BUILD_WITH_STATIC_FILES=OFF`（CMakeLists.txt:18）。多个测试文件整文件被
`#if UVHTTP_FEATURE_STATIC_FILES`（或 `UVHTTP_FEATURE_LRU_CACHE`，它跟随 static 开关）
包住，编译出的二进制 0 用例，gtest 退出码 0，ctest 记为 PASSED：

- test_static_api_coverage / _comprehensive_coverage / _conditional_request /
  _coverage / _enhanced_coverage / _extended_coverage / _file_operations /
  _more_coverage / _range / _sendfile_keepalive
- test_lru_cache_capacity / test_lru_cache_full_coverage

## 修复（7de0b39）

CMakeLists.txt 测试注册循环里，`BUILD_WITH_STATIC_FILES` 为 OFF 时跳过名字匹配
`.*static.*` 或 `.*lru_cache.*` 的目标。已有先例：`.*static_sendfile.*` 与
`.*websocket.*` 同样按 feature 跳过。

- 默认构建：149 → 139 项
- static 构建：仍 150 项

## 验证

- 默认 `ctest`：139/139
- static `ctest`：150/150

## 教训

二进制存在 ≠ 测试存在。整文件被 feature 宏关掉时，退出码 0 只说明“没跑”。
CTest 的通过数因此不能单独作为证据，必须结合“该配置下应有多少用例”。
同类：[[silent-skip-audit-101-to-18]]、[[test-validity-always-green]]、
[[static-off-inm-test-noop]]。


## Timeline

- time: 2026-12-16T23:58:13
  kind: decision
  summary: "Created this page: static 关闭时空壳测试仍被 ctest 注册"
  source: "2026-12-16 修复，提交 7de0b39"
  affects: [cmake-registers-empty-static-tests]

- time: 2026-12-16T23:58:44
  kind: decision
  summary: Rewrote compiled_truth to the new best understanding
  source: "2026-12-16 修复，提交 7de0b39"
  affects: [cmake-registers-empty-static-tests]
