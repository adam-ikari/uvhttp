---
id: integration-tests-are-servers
title: "test/integration 下 19 个文件不是测试：长驻 server + 无自验证，其中 4 个的 assert 在 Release 下全失效"
category: decision
status: active
tags: [test, integration, assert, ci, cleanup]
created: "2026-09-30T16:31:48"
updated: "2026-12-19T00:01:58"
---

<!-- compiled_truth -->
# test/integration 下 19 个文件不是测试

## 结论

`test/integration/*.c` 的 19 个文件**没有一个是自动化测试**。它们全部是
「启动一个长驻 HTTP server，等外部 curl/wrk 驱动，靠人看输出或计数」的手动
工具。CMake 的 `add_test` 只注册 `test/unit/*.cpp`（gtest），integration 目录
仅被编译、从不进入 ctest——这是有意的：它们跑
`uv_run(loop, UV_RUN_DEFAULT)` 永不返回，注册进去会撞 `ctest --timeout 90`。

## 更严重的一类：assert 在 Release 下全部失效

其中 4 个文件（42 处）只依赖 `assert()`：`test_middleware_compile_time.c`(15)、
`test_e2e_real.c`(14)、`test_https_e2e.c`(11)、`test_e2e_simple.c`(2)。
Release 定义 `NDEBUG`，断言全部展开为 no-op（`nm ... | grep -c __assert_fail`
= 0）。exit=0 不是「通过」，是「什么都没检查」——比没有测试更糟，因为它伪装成
验证。

## 处置（已执行，61dbd69 / #411）

1. 删除 4 个纯 assert 文件（Release 下无验证能力）。
2. 其余 15 个长驻 server + `test_static/` + `websocket_test.html` 移到仓库根
   `manual/`；`manual/README.md` 写明非自动化、需手动启动、assert 无效。
3. CMake glob 从 `test/integration/*.c` 改为 `manual/*.c`（仍编译，仍不注册
   ctest），`test/integration` 目录删除。
4. 文档同步：CONTRIBUTING「选择测试形态」明确 `manual/*.c` 不注册 ctest，
   要进 CI 必须放 `test/unit/`；TESTING_STANDARDS（EN/ZH）与 test/README 同步。

## 判据（保留）

- 名字（`_e2e`、`_integration`）不改变「需要外部驱动」的事实，分类按结构。
- 验证手段在目标构建类型下必须真实存在：Release + assert = 恒真。
- 目录位置本身就是信号：放在 `test/` 下会让人以为 CI 在跑。

## 顺带：本地构建的盲区

`src/uvhttp_lru_cache.c` 整个内容被 `#if UVHTTP_FEATURE_STATIC_FILES` 包裹，
默认构建根本不编译它。改 `.c` 前先
`grep -rn 'if UVHTTP_FEATURE' src/<file>.c` 确认它在哪些配置下被编译；
被整体包裹时，本地默认构建的通过不构成证据。


## Timeline

- time: 2026-09-30T16:31:48
  kind: decision
  summary: "Created this page: test/integration 下 19 个文件不是测试：长驻 server + 无自验证，其中 4 个的 assert 在 Release 下全失效"
  source: "integration 测试清理调研（2026-09-30）"
  affects: [integration-tests-are-servers]

- time: 2026-09-30T16:32:08
  kind: decision
  summary: "19 个 integration 文件全是长驻 server 无自验证；其中 4 个纯 assert 文件的 42 处断言在 Release（NDEBUG）下全部不执行，exit=0 是虚假绿灯；处置建议待决策"
  source: "integration 测试清理调研（2026-09-30）"
  affects: [integration-tests-are-servers]

- time: 2026-10-01T01:40:43
  kind: decision
  summary: "19 个 integration 文件处置完毕：删 4 个纯 assert + 移 15 个长驻 server 到 manual/，test/integration 目录删除，全部文档同步"
  source: "处置执行（2026-09-30）"
  affects: [integration-tests-are-servers]

- time: 2026-12-18T21:31:35
  kind: decision
  summary: "已处置：4 个纯 assert 文件删除，15 个长驻 server 移到 manual/，test/integration 删除"
  source: "61dbd69 (#411)"
  affects: [integration-tests-are-servers]

- time: 2026-12-18T21:31:35
  kind: evidence
  summary: "compiled truth 与已执行的处置对齐：test/integration 已删除，15 个 server 在 manual/，4 个 assert 文件已删"
  source: 61dbd69
  affects: [integration-tests-are-servers]

- time: 2026-12-19T00:01:58
  kind: evidence
  summary: "manual TLS 工具按 README 从仓库根目录运行时找不到 test/certs：改为根目录优先、build/ 兜底（efed5d9）"
  source: efed5d9
  affects: [integration-tests-are-servers]
