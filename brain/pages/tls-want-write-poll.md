---
id: tls-want-write-poll
title: "TLS 握手的 WANT_WRITE 轮询：不能复用 uv_tcp 的 fd"
category: project
status: active
tags: [tls, want-write, libuv, uv-poll, test]
created: "2026-12-20T01:25:30"
updated: "2026-12-20T05:50:33"
---

<!-- compiled_truth -->
# TLS 握手的 WANT_WRITE 轮询：不能复用 uv_tcp 的 fd

## 现象

握手记录写满 socket send buffer 后，mbedtls 返回 `MBEDTLS_ERR_SSL_WANT_WRITE`。`arm_tls_writable_poll` 在同一个 fd 上 `uv_poll_init_socket`，返回 `UV_EEXIST`(-17)，代码随即关闭连接。客户端只收到半截握手，然后 `close_notify`/EOF。

## 根因

`uv_tcp` 已经在该 loop 的 epoll 里注册了这个 fd；`uv_poll` 不能再注册同一个 fd。错误被当成普通失败处理，表面现象是「对端关闭」。

## 修复（36a210e）

- `uv_poll` 改用 `dup(fd)`：同一个 socket，不同 fd 号，epoll 允许并存。
- poll 句柄关闭时（`on_handle_close`）关闭 dup；libuv 不拥有传入的 fd。
- 连接关闭时只要 poll 已初始化就关闭它，即使当前是 stopped：否则握手成功后 libuv 句柄与 dup fd 都会泄漏。
- 成功握手或失败收尾仍由既有状态机处理，不新增第二个关闭路径。

## 测试（test/unit/test_e2e_automated.cpp，TlsHandshakeResumesAfterWantWrite）

真实 server + in-process mbedtls client：

- 服务端加 16 张额外证书，使握手 flight 超过刻意设小的 `SO_SNDBUF`（4608，内核翻倍 9216）。
- 客户端首个 `recv` 延迟 500ms，保证写满时无人排空。
- 断言 `mbedtls_ssl_handshake == 0`。

变异负控：

- 去掉 `arm_tls_writable_poll` 调用：握手失败（-26880）。
- 原实现（poll 直接用 socket fd）：`uv_poll_init_socket` 返回 -17，客户端得到 `PEER_CLOSE_NOTIFY`。
- 临时断言 `uv_loop_close == 0`：通过，证明 poll 句柄与 dup 已释放。

## 教训

在别人拥有的 fd 上做旁路 poll，先确认所有权；「关闭连接」会把资源注册失败伪装成对端正常关闭。


## Timeline

- time: 2026-12-20T01:25:30
  kind: decision
  summary: "Created this page: TLS 握手的 WANT_WRITE 轮询：不能复用 uv_tcp 的 fd"
  source: "2026-12-20 巡检：TLS 握手背压"
  affects: [tls-want-write-poll]

- time: 2026-12-20T01:25:30
  kind: decision
  summary: "uv_poll 不能与 uv_tcp 共用 fd（UV_EEXIST）；改用 dup 并在句柄关闭时释放；e2e 用延迟首读+超长证书链复现"
  source: 36a210e
  affects: [tls-want-write-poll]

- time: 2026-12-20T05:50:33
  kind: decision
  summary: "fast-math Release 构建在 -Werror=strict-aliasing 下失败：((uv_handle_t*)&tls_write_poll)->type 是 UB。uv_poll_t 以 UV_HANDLE_FIELDS 开头，直接读 .type；ENABLE_FASTER_MATH 构建恢复且 143/143（fb51f01）"
  source: fb51f01
  affects: [tls-want-write-poll]
