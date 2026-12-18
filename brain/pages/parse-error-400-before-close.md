---
id: parse-error-400-before-close
title: "解析错误先回 400 再关连接"
category: decision
status: active
tags: [connection, http, rfc9112, error-handling]
created: "2026-12-18T21:49:24"
updated: "2026-12-18T21:49:24"
---

<!-- compiled_truth -->
# 解析错误先回 400 再关连接

## 问题

llhttp 对语法错误（超长 URL/header、重复 Content-Length、TE+CL、裸 LF……）
返回错误码后，`process_http_buffer` 只记日志并 `uvhttp_connection_close`。
客户端收到的是静默 TCP 关闭，没有任何状态行。RFC 9112 §9.6 要求服务端对
无效请求回 400 并关闭连接。

## 修复（754f80e）

`src/uvhttp_connection.c` 的错误分支：

- `conn->response` 存在时先 `keepalive = 0` 并 `uv_read_stop`，再判断：
  - 未发送（`sent == 0`）：写 400 Bad Request（`HPE_INTERNAL` 为
    500 Internal Server Error）并带 `Connection: close`；写完成回调因
    keepalive=0 关闭连接。
  - 已发送（单响应对象已被占用）：不再注入第二个响应，只靠
    keepalive=0 让在途写完成后关闭。
- `uv_read_stop` 是关键：发送 400 后若继续读，下一次 on_read 会再次进入
  错误分支，在写完成前调用 close，uv_close 会取消待写请求，400 丢失。
- 没有 response 的退化情况保持原来的立即 close。

## 流水线

`on_message_begin` 在上一响应在途时暂停解析，响应写完成后才重启，因此
流水线是串行的：`200 200 BOGUS` 得到 `200`、`200`、`400`，顺序不乱。

## 测试

`test/unit/test_http_response_semantics.cpp`：

- `MalformedRequestGets400AndClose`：超长 URL、重复 CL、TE+CL、超长 header
  四种输入，断言 400 且 `Connection: close`。
- `MalformedPipelineKeepsEarlierResponses`：断言 200、200、400 的相对顺序。

变异负控：恢复旧的直接 close → 两条都红。

## 验证

默认 140/140、Release 150/150、minimal 103/103、ASan 150/150。

## 遗留

超长 header 目前也是 400，不是 431；超长 URL 不是 414。llhttp 本版本
没有独立的 overflow 错误码（由回调返回 -1 变成 HPE_USER），要区分需在
回调里记录具体原因。


## Timeline

- time: 2026-12-18T21:49:24
  kind: decision
  summary: "Created this page: 解析错误先回 400 再关连接"
  source: "2026-12-18 巡检：畸形请求探测"
  affects: [parse-error-400-before-close]

- time: 2026-12-18T21:49:24
  kind: decision
  summary: "语法错误回 400/500 后关闭；停读避免取消在途写"
  source: 754f80e
  affects: [parse-error-400-before-close]

- time: 2026-12-18T21:49:24
  kind: decision
  summary: "解析错误回 400/500 后关闭；停读避免取消在途写；两条线级测试 + 变异负控"
  source: 754f80e
  affects: [parse-error-400-before-close]
