---
id: static-off-inm-test-noop
title: "static 关闭时条件请求测试恒绿（空壳）"
category: project
status: active
tags: [test, static-files, ci, false-positive]
created: "2026-12-16T22:41:18"
updated: "2026-12-21T08:37:18"
---

<!-- compiled_truth -->
# static 关闭时条件请求测试恒绿（空壳）

## 现象（已修复）

- `test/unit/test_static_conditional_request.cpp` 整个文件被 `#if UVHTTP_FEATURE_STATIC_FILES` 包住。
- 默认构建 `BUILD_WITH_STATIC_FILES=OFF`（CMakeLists.txt:18），二进制里 0 个用例，
  `[ PASSED ] 0 tests`、退出码 0，ctest 记为通过。
- nightly 运行 48786891322（issue #528）的 test-coverage / test-ubsan 中，
  test #106 失败于 `ConditionalRequest.IfNoneMatchTakesPrecedenceOverIfModifiedSince`
  （期望 0，实得 1，test_static_conditional_request.cpp:189）。

## 修复（fd413c1，方案①）

- 调用点由 `uvhttp_static_check_conditional_request` 改为常编译的
  `uvhttp_request_is_not_modified`（前者只是后者的转发，src/uvhttp_static.c:865）。
- 删除整文件 `#if`，include 改为 `uvhttp_conditional.h` + `uvhttp_request.h`。
- 文件更名 `test_conditional_request.cpp`，与既有 `test_conditional.cpp` 区分。
- 默认构建与 static 构建都真实执行 20 个用例。
- 验证：默认 ctest 149/149，static ctest 150/150。

## 遗留

- 本机两套构建都通过，CI 上“期望 0 实得 1”的成因未能复现：
  CI job 使用下载的构建产物，可能落后于 main。若 nightly 再次失败，
  应检查该 job 构建的 uvhttp_conditional.c 版本。

## 教训

空壳测试（整文件被 feature 宏关掉）在 ctest 里显示 PASSED，会掩盖真实失败。
同类：[[silent-skip-audit-101-to-18]]、[[test-validity-always-green]]。


## Timeline

- time: 2026-12-16T22:41:18
  kind: decision
  summary: "Created this page: static 关闭时条件请求测试恒绿（空壳）"
  source: "2026-12-16 定位 nightly #528 的 test-coverage/test-ubsan 失败"
  affects: [static-off-inm-test-noop]

- time: 2026-12-16T22:42:16
  kind: decision
  summary: Rewrote compiled_truth to the new best understanding
  source: "2026-12-16 对照 CI 运行 48786891322 日志与本地 build/build_static"
  affects: [static-off-inm-test-noop]

- time: 2026-12-16T23:14:46
  kind: decision
  summary: Rewrote compiled_truth to the new best understanding
  source: "2026-12-16 方案①落地，提交 fd413c1"
  affects: [static-off-inm-test-noop]

- time: 2026-12-16T23:38:28
  kind: reversal
  summary: "#528 根因是测试期待旧行为，不是 CI 产物落后：ed4b2e9（2026-12-14）已把期望从 1 改为 0 并注明 INM 优先语义；此前 '## 遗留' 的产物落后猜测作废"
  source: "2026-12-16 核对 e59920a 的测试文件与提交历史"
  affects: [static-off-inm-test-noop]

- time: 2026-12-20T19:38:41
  kind: decision
  summary: "目录 URL 缺尾斜杠时 301 到带斜杠（Location 保留查询串）：清单/index 的链接都是相对路径，/sub 下全部失效；nginx/Apache 同样先重定向。/sub/ 行为不变。真实 server 用例 + 变异负控；默认 143/143、ASan/UBSan 154/154（6eca815）"
  source: 6eca815
  affects: [static-off-inm-test-noop]

- time: 2026-12-21T08:37:18
  kind: reversal
  summary: "遗留里的「CI 期望 0 实得 1 未复现」已由其后的时间线解决：根因是测试期待旧行为，ed4b2e9 已把期望改为 0；本条只作历史记录"
  source: "2026-12-21 巡检"
  affects: [static-off-inm-test-noop]
