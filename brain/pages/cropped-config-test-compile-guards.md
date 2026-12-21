---
id: cropped-config-test-compile-guards
title: "裁剪配置下测试编译失败与空壳注册"
category: project
status: active
tags: [test, ci, feature-crop, false-positive]
created: "2026-12-17T09:00:02"
updated: "2026-12-20T06:54:49"
---

<!-- compiled_truth -->
# 裁剪配置下测试编译失败与空壳注册

## 现象

CI 的 build-matrix 与 release-gate 会跑 `minimal`（WS/HTTPS/static/compression 全关）
和 `no-compression` 配置，但这些配置此前只验证过编译，最近新增的测试让它们变红：

- `test_gzip_cache` / `test_gzip_cache_replace`：`#endif` 在文件中部，
  后加的用例在 `#if UVHTTP_FEATURE_COMPRESSION` 外引用 gzip cache API →
  compression 关闭时编译失败。
- `test_ws_subprotocol`：同类，`#endif` 提前，后加的两个用例在 websocket 守卫外。
- `test_server_boost_coverage`：`WSConnectionManagementTest` 在 websocket 守卫内，
  但 `ServerFreeReleasesWsManagerAndRoutes` 用例在守卫外。
- `test_request_boost_coverage`：minimal 配置下 `uvhttp_connection.h` 不再被间接包含。
- `test_protocol_upgrade_api_coverage`：registry 是首次注册时惰性创建，
  minimal 配置下 `server_new` 后为 NULL，测试却断言非空。

修好编译后，minimal 配置还有 4 个空壳（gtest 0 用例、退出码 0、ctest 记 PASS）：
test_gzip_cache、test_gzip_cache_replace、test_upgrade_token、test_ws_subprotocol。

## 修复

- 守卫移到文件末尾 / 包住漏掉的用例；补显式 include；registry 基准数按 0 处理。
- CMake 注册循环：compression 关闭时跳过 `.*gzip_cache.*`；
  websocket 关闭时跳过 `.*upgrade_token.*` 与 `.*ws_subprotocol.*`。

## 验证

- minimal（四特性全关）：修复前 107 项且 4 个空壳，修复后 103 项全非空，103/103。
- 默认 140/140，static 151/151；`check_test_validity --strict` PASS。
- no-compression 配置：gzip_cache 目标不再注册，ws 测试保留（有真实用例）。

## 教训

`#if` 守卫的边界会随着后来者追加用例而失效：新增用例要加在守卫内，或者守卫留在文件末尾。
裁剪配置的“编译通过”不等于测试有效，ctest 数字也要对得上。


## Timeline

- time: 2026-12-17T09:00:02
  kind: decision
  summary: "Created this page: 裁剪配置下测试编译失败与空壳注册"
  source: "2026-12-17 minimal 构建验证"
  affects: [cropped-config-test-compile-guards]

- time: 2026-12-17T09:00:15
  kind: decision
  summary: Rewrote compiled_truth to the new best understanding
  source: "2026-12-17 提交 e32c940"
  affects: [cropped-config-test-compile-guards]

- time: 2026-12-17T09:16:03
  kind: evidence
  summary: "router-cache 配置同类空壳：test_router_child_limit 整文件 #if !UVHTTP_FEATURE_ROUTER_CACHE，cache 打开时 0 用例。CMake 在 BUILD_WITH_ROUTER_CACHE 时跳过注册，build_router_cache 140 → 139，139/139。"
  source: "2026-12-17 build_router_cache 验证"
  affects: [cropped-config-test-compile-guards]

- time: 2026-12-20T06:26:56
  kind: decision
  summary: "minimal 配置再次编译失败：E2EAutomatedTest 的 tls_ctx_ 成员与 tls_context() 访问器缺 UVHTTP_FEATURE_TLS 守卫（TLS e2e 测试引入）。加守卫后 minimal 103/103、all-on 151/151、默认 143/143、ASan 154/154（f07ffba）"
  source: f07ffba
  affects: [cropped-config-test-compile-guards]

- time: 2026-12-20T06:54:49
  kind: decision
  summary: "i386 门禁本地跑通：test_cookie 的 2147483648L 在 32 位 long 下 -Wnarrowing 编译失败，用 #if LONG_MAX > INT_MAX 守住（32 位 long==int，该性质无可证明值）；之后 -m32 全量构建通过、ctest 143/143（7ee5d30）"
  source: 7ee5d30
  affects: [cropped-config-test-compile-guards]
