---
id: tls-wire-e2e-test
title: "真实 TLS 握手与 HTTPS 请求的线级测试"
category: decision
status: active
tags: [tls, test, e2e, curl]
created: "2026-12-18T23:01:23"
updated: "2026-12-21T04:10:50"
---

<!-- compiled_truth -->
# 真实 TLS 握手与 HTTPS 请求的线级测试

## 问题

TLS 的握手、加密读写在测试里没有线级覆盖：单元测试只到 tls API 的
纯函数/配置层，4 个 assert-only 的 https e2e 在 #411 被删。覆盖率里
`mbedtls_bio_recv/send`、`tls_decrypt_pending`、`on_tls_writable` 等
都是 0。TLS 路径同时是安全关键路径。

## 测试（test/unit/test_e2e_automated.cpp）

- `E2ETestServer::enable_tls(require_client_cert = false)`：
  `uvhttp_tls_context_new` + `load_cert_chain(test/certs/server.crt)` +
  `load_private_key(server.key)`，再 `uvhttp_server_enable_tls`
  （server 接管 context 所有权，free 时释放）。mTLS 时额外
  `load_ca_file(ca.crt)` + `enable_client_auth(tls, 1)`。
- `url()` 按是否启用 TLS 选择 `http`/`https`；curl 命令加 `-k`
  （自签证书；对 http 无影响）。
- `HttpsGetOverTls`（f649944）：GET /tls-test，断言 200 与 body。
- `MutualTlsRequiresClientCert`（b66d2fd）：带 `client.crt/key` 得到
  200；不带证书必须失败（http_code != 200）。
- `MutualTlsPeerCertSubjectVisible`（e637ac4）：handler 从
  `request->client->data` 取 connection->ssl，用公开 API
  `uvhttp_tls_get_peer_cert` + `uvhttp_tls_get_cert_subject` 回显对端
  subject，断言含 "Test Client"。
- 全部在 `#if UVHTTP_FEATURE_TLS` 内，TLS 关闭的配置照常编译。

## 变异负控（已执行）

- 去掉 `enable_tls()` 调用 → `is_tls_enabled` 断言红。
- 保留 `tls_ = true` 但不调用 `uvhttp_server_enable_tls` → https 打到
  普通端口，curl 失败，用例红。
- 去掉 `enable_client_auth(tls, 1)` → 无证书请求也得到 200，mTLS 用例红。
- `uvhttp_tls_get_peer_cert` 直接返回 NULL → subject 用例红。

## 验证

默认 142/142、Release 152/152、minimal 105/105、ASan 152/152。

## 遗留

TLS 会话复用、握手 EAGAIN/WANT_WRITE 的 poll 路径仍未有线级覆盖。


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

- time: 2026-12-18T23:14:01
  kind: decision
  summary: "真实 TLS 握手 + HTTPS；mTLS 双向都断言（b66d2fd）"
  source: b66d2fd
  affects: [tls-wire-e2e-test]

- time: 2026-12-18T23:14:02
  kind: decision
  summary: "mTLS 双向断言：带证书 200、不带证书失败；去掉 client auth 后用例红"
  source: b66d2fd
  affects: [tls-wire-e2e-test]

- time: 2026-12-18T23:23:08
  kind: decision
  summary: "真实 TLS/ mTLS 线级测试，含 handler 读对端证书 subject（e637ac4）"
  source: e637ac4
  affects: [tls-wire-e2e-test]

- time: 2026-12-18T23:23:08
  kind: evidence
  summary: "handler 在真实 mTLS 握手里读对端 subject；get_peer_cert 变异后用例红"
  source: e637ac4
  affects: [tls-wire-e2e-test]

- time: 2026-12-19T02:48:48
  kind: evidence
  summary: "HTTPS keep-alive 复用钉住：两次请求 num_connects 为 1、0；强制 TLS 响应 keepalive=0 后用例红（a1eda4b）"
  source: a1eda4b
  affects: [tls-wire-e2e-test]

- time: 2026-12-19T05:26:06
  kind: evidence
  summary: "wss 端到端：openssl s_client 发升级请求 + 同批掩码首帧，断言 101、Accept 与 TLS 上的 echo；去掉首帧交接后用例红（c9c7964）"
  source: c9c7964
  affects: [tls-wire-e2e-test]

- time: 2026-12-19T09:29:16
  kind: evidence
  summary: "TLS 流水线：一次写入两个 GET 得到两个 200；去掉 TLS 同步写后的 schedule_restart_read 变异后用例红（a028698），补上了此前 101 判断变异不红的分支"
  source: a028698
  affects: [tls-wire-e2e-test]

- time: 2026-12-19T16:39:11
  kind: evidence
  summary: "SNI 线级：servername 决定证书 subject；忽略 SNI 的变异使用例红 (ee7f9cf)"
  source: ee7f9cf
  affects: [tls-wire-e2e-test]

- time: 2026-12-19T16:49:33
  kind: evidence
  summary: "SNI 边界：大小写不敏感命中、未知主机回落默认证书；strncmp 变异使用例红 (4e68618)"
  source: 4e68618
  affects: [tls-wire-e2e-test]

- time: 2026-12-19T17:10:14
  kind: evidence
  summary: "SNI 表容量：第 9 个 hostname 返回 TLS_CONTEXT，满表仍可替换，空/超长 hostname 拒绝；静默覆盖的变异使用例红 (93e3d19)"
  source: 93e3d19
  affects: [tls-wire-e2e-test]

- time: 2026-12-19T17:24:52
  kind: evidence
  summary: "SNI 替换原子化：先解析后替换，失败保留旧证书；不存在的证书替换后第 9 个仍表满，用例红于旧实现 (bb9c4e6)"
  source: bb9c4e6
  affects: [tls-wire-e2e-test]

- time: 2026-12-19T17:45:45
  kind: evidence
  summary: "失败的 key 加载不破坏运行中的 TLS（先握手→坏加载失败→再握手 200）；parse 前 free 的变异使用例红（2dbc13c）"
  source: 2dbc13c
  affects: [tls-wire-e2e-test]

- time: 2026-12-19T18:03:58
  kind: evidence
  summary: "set_tls13_cipher_suites 对空/纯空白列表返回 OK 并禁用全部套件；现在拒绝并保留旧列表；删检查的变异使用例红 (8fadaf8)"
  source: 8fadaf8
  affects: [tls-wire-e2e-test]

- time: 2026-12-19T18:21:24
  kind: evidence
  summary: "空 ciphersuite 列表的线级观测：拒绝后第二次握手仍 200；删掉检查的变异使第二次握手失败、用例红，证实 mbedtls 对空列表的行为（97496ce）"
  source: 97496ce
  affects: [tls-wire-e2e-test]

- time: 2026-12-20T20:59:21
  kind: decision
  summary: "证书信息 API 不再把截断当成功：get_cert_subject/issuer/serial 返回 mbedtls 的长度，负值映射 0；旧实现 strlen(buf) 会在缓冲区不足时报正长度。8/512 字节对照用例 + 变异负控；默认 143/143、ASan/UBSan 154/154（611a382）"
  source: 611a382
  affects: [tls-wire-e2e-test]

- time: 2026-12-21T04:10:50
  kind: reversal
  summary: "「TLS 会话复用、握手 WANT_WRITE 无线级覆盖」的遗留作废：TlsSessionIsReused（7293707）与 TlsHandshakeResumesAfterWantWrite（36a210e）已覆盖"
  source: "2026-12-21 巡检"
  affects: [tls-wire-e2e-test]
