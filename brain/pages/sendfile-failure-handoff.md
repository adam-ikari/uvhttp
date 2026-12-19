---
id: sendfile-failure-handoff
title: "sendfile 失败/超时：连接必须关闭，阻塞线程需唤醒"
category: project
status: active
tags: [static, sendfile, timeout, use-after-free, test]
created: "2026-12-20T00:04:37"
updated: "2026-12-20T00:04:37"
---

<!-- compiled_truth -->
# sendfile 失败/超时：连接必须关闭，阻塞线程需唤醒

## 现象

- sendfile 中途失败（重试耗尽）或超时后，`sendfile_finish_connection` 仍按 keep-alive 重启 HTTP 读。响应头已带完整 Content-Length，body 却截断，client 与 server 分帧失步。
- 超时时 sendfile 线程池请求可能正阻塞在 socket poll 上，`uv_cancel` 失败；回调不返回，`on_file_close` 永远不来。若此时 server 被释放，`ctx->response` 已 free，`sendfile_finish_connection` 触发 heap-use-after-free（ASan）。
- TCP_CORK 在超时路径未关闭，已排队数据可能继续滞留。

## 根因

`on_file_close` 是成功/错误/超时/HEAD 共用的终点，但它无条件把连接交还读状态机；失败状态没有传下去。超时只停止定时器并 cancel，没有唤醒阻塞在 poll 的 sendfile，也没有解除 cork。

## 修复（a490ff6）

- `sendfile_context_t` 增加 `failed`；超时、重试耗尽、同步/异步 sendfile 失败、响应头构造/发送失败都置位。
- `sendfile_finish_connection(resp, failed)`：失败与 `!keepalive` 一样直接 `uvhttp_connection_close`，只有成功或 HEAD 才重启读。
- 超时回调关闭 TCP_CORK 并 `shutdown(out_fd, SHUT_WR)`：阻塞的 sendfile 被唤醒返回错误，待决回调得以运行，连接只由 `on_file_close` 终结一次。

## 测试（test/unit/test_static_sendfile_timeout.cpp）

原 `test_sendfile_timeout.cpp` 只创建文件并断言 1MB < 10MB，从不触发超时。重写为真实 socket：16MB 文件、4KB 接收窗口、1MB 分块、200ms 超时、1 次重试，客户端不读。

- 断言 client 收到 EOF，且客户端 socket 仍打开时 `active_connections == 0`；
- 断言失败传输后新连接仍能拿到完整小文件响应。

变异负控：

- 去掉 `failed ||`：`active_connections` 断言红；
- 去掉 `shutdown`：EOF 断言红，随后 ASan 报 heap-use-after-free。

## 验证

ASan+static 154/154、UBSan+static 154/154、默认 143/143；格式棘轮无新增违规。默认配置不再注册该文件（static OFF），144→143：删掉的是从不验证的假测试，真测试只在 static 配置运行。

## 教训

异步终点的每个分支都要说明连接归谁；「错误」不是「成功」。线程池里的阻塞请求 cancel 不掉，超时处理必须主动让它失败，而不是等它自己回来。


## Timeline

- time: 2026-12-20T00:04:37
  kind: decision
  summary: "Created this page: sendfile 失败/超时：连接必须关闭，阻塞线程需唤醒"
  source: "2026-12-20 巡检：sendfile 超时路径"
  affects: [sendfile-failure-handoff]

- time: 2026-12-20T00:04:37
  kind: decision
  summary: "sendfile 失败/超时后强制关闭连接；超时 shutdown 唤醒阻塞线程池请求；真实 socket 测试与两条变异负控"
  source: a490ff6
  affects: [sendfile-failure-handoff]
