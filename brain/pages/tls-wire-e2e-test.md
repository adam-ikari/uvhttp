---
id: tls-wire-e2e-test
title: "真实 TLS 握手与 HTTPS 请求的线级测试"
category: decision
status: active
tags: [tls, test, e2e, curl]
created: "2026-12-18T23:01:23"
updated: "2026-12-18T23:01:23"
---

<!-- compiled_truth -->
# 真实 TLS 握手与 HTTPS 请求的线级测试

## 问题

TLS 的握手、加密读写在测试里没有线级覆盖：单元测试只到 tls API 的
纯函数/配置层，4 个 assert-only 的 https e2e 在 #411 被删。覆盖率里
`mbedtls_bio_recv/send`、`tls_decrypt_pending`、`on_tls_writable` 等
都是 0。TLS 路径同时是安全关键路径。

## 修复（f649944）

`test/unit/test_e2e_automated.cpp`：

- `E2ETestServer::enable_tls()`：`uvhttp_tls_context_new` +
  `load_cert_chain(test/certs/server.crt)` +
  `load_private_key(test/certs/server.key)`，再
  `uvhttp_server_enable_tls`（server 接管 context 所有权，free 时释放）。
- `url()` 按是否启用 TLS 选择 `http`/`https`；curl 命令统一加 `-k`
  （自签证书；对 http 无影响）。
- 新用例 `HttpsGetOverTls`：GET /tls-test，断言 200 与 body。
- `enable_tls()` 与用例都在 `#if UVHTTP_FEATURE_TLS` 内，TLS 关闭的
  配置照常编译。

## 变异负控（已执行）

- 去掉 `enable_tls()` 调用 → `is_tls_enabled` 断言红。
- 保留 `tls_ = true` 但不调用 `uvhttp_server_enable_tls` → https 打到
  普通端口，curl 失败，用例红。

## 验证

默认 142/142、Release 152/152、minimal 105/105、ASan 152/152。

## 遗留

只覆盖了「握手成功 + 一次 GET」。客户端证书（mTLS）、TLS 会话复用、
握手 EAGAIN/WANT_WRITE 的 poll 路径仍未有线级覆盖。


## Timeline

- time: 2026-12-18T23:01:23
  kind: decision
  summary: "Created this page: 真实 TLS 握手与 HTTPS 请求的线级测试"
  source: "2026-12-18 巡检：TLS 覆盖率"
  affects: [tls-wire-e2e-test]

- time: 2026-12-18T23:01:23
  kind: decision
  summary: "E2ETestServer 可启用 TLS，curl -k 驱动真实 mbedtls 握手"
  source: f649944
  affects: [tls-wire-e2e-test]

- time: 2026-12-18T23:01:23
  kind: decision
  summary: "curl -k 驱动真实 TLS 握手；两条变异负控；全配置绿"
  source: f649944
  affects: [tls-wire-e2e-test]
