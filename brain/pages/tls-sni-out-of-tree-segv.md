---
id: tls-sni-out-of-tree-segv
title: "test_tls_sni：相对证书路径 + 未初始化 TearDown 导致 SEGV"
category: project
status: active
tags: [test, tls, portability, asan]
created: "2026-12-17T09:36:44"
updated: "2026-12-17T09:36:57"
---

<!-- compiled_truth -->
# test_tls_sni：相对证书路径 + 未初始化 TearDown 导致 SEGV

## 现象

在源码树外构建（`cmake -B /tmp/.../uvhttp-asan`，ASan，static+router-cache ON）时
`test_tls_sni` 崩溃：

1. `CertDir()` 返回相对路径 `../test/certs/`，只有 build/ 位于项目根内时才可达。
   树外构建下 `uvhttp_tls_context_load_cert_chain` 失败（test_tls_sni.cpp:69）。
2. SetUp 的 `ASSERT_*` 失败后提前返回，但 gtest 仍运行 TearDown，
   它对从未初始化的 `client_` / `client_conf_` / `ca_` 调 mbedtls free，
   ASan 报 SEGV（mbedtls_ssl_free → mbedtls_debug_print_msg）。

## 修复

- `CertDir()` 改用 `test_cert_path.h` 的 `uvhttp_test_cert_dir()`（按 `__FILE__`
  定位项目根，与 `uvhttp_test_cert_path` 同一来源）。
- 三个 mbedtls 成员零初始化 `{}`，free 在未 init 状态下也是安全的空操作。

## 验证

- 树外 ASan 构建：test_tls_sni 5/5；全套 150/150。
- 默认构建 test_tls_sni 通过。

## 教训

测试里任何相对路径都隐含“工作目录”假设，构建目录被移出源码树就会暴露。
fixture 的成员若在 SetUp 里才 init，就必须先零初始化再允许 TearDown 无条件 free。


## Timeline

- time: 2026-12-17T09:36:44
  kind: decision
  summary: "Created this page: test_tls_sni：相对证书路径 + 未初始化 TearDown 导致 SEGV"
  source: "2026-12-17 源码树外 ASan 构建"
  affects: [tls-sni-out-of-tree-segv]

- time: 2026-12-17T09:36:57
  kind: decision
  summary: Rewrote compiled_truth to the new best understanding
  source: "2026-12-17 提交 580e455"
  affects: [tls-sni-out-of-tree-segv]
