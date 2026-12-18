---
id: parse-error-400-before-close
title: "解析错误先回 400 再关连接"
category: decision
status: active
tags: [connection, http, rfc9112, error-handling]
created: "2026-12-18T21:49:24"
updated: "2026-12-18T22:10:18"
---

<!-- compiled_truth -->
# 解析错误先回状态行再关连接

## 问题

llhttp 对语法错误（超长 URL/header、重复 Content-Length、TE+CL、裸 LF……）
返回错误码后，`process_http_buffer` 只记日志并 `uvhttp_connection_close`。
客户端收到的是静默 TCP 关闭，没有任何状态行。RFC 9112 §9.6 要求服务端对
无效请求回 400 并关闭连接。

## 修复

第一条（754f80e）在错误分支写响应：

- `conn->response` 存在时先 `keepalive = 0` 并 `uv_read_stop`，再判断：
  - 未发送（`sent == 0`）：写状态行并带 `Connection: close`；写完成回调
    因 keepalive=0 关闭连接。
  - 已发送（单响应对象已被占用）：不再注入第二个响应，只靠
    keepalive=0 让在途写完成后关闭。
- `uv_read_stop` 是关键：发送后若继续读，下一次 on_read 会再次进入错误
  分支，在写完成前调用 close，uv_close 会取消待写请求，响应丢失。
- 没有 response 的退化情况保持原来的立即 close。

第二条（8f435c4）细分状态：

- `uvhttp_connection_t::parse_error_status`（原 dead 字段
  `_padding_keepalive`，改名不改变布局）由回调记录：
  on_url 超长 → 414；on_header_field/on_header_value 超长 → 431；
  add_header 满 → 431、OOM → 500。
- 错误分支优先用它，没记录时退回 400（`HPE_INTERNAL` 为 500）。
- `restart_read` 重置该字段；`get_status_text` 补 431 reason phrase。

## 流水线

`on_message_begin` 在上一响应在途时暂停解析，响应写完成后才重启，因此
流水线是串行的：`200 200 BOGUS` 得到 `200`、`200`、`400`，顺序不乱。

## 测试

`test/unit/test_http_response_semantics.cpp`：

- `MalformedRequestGetsStatusAndClose`：超长 URL→414、重复 CL→400、
  TE+CL→400、超长 header→431，均断言 `Connection: close`。
- `MalformedPipelineKeepsEarlierResponses`：断言 200、200、400 的相对顺序。

变异负控：恢复旧的直接 close → 两条都红；忽略 parse_error_status →
第一条红。

## 验证

默认 140/140、Release 150/150、minimal 103/103、ASan 150/150。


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

- time: 2026-12-18T22:10:18
  kind: decision
  summary: "语法错误回状态行后关闭；超长为 414/431；停读避免取消在途写"
  source: 8f435c4
  affects: [parse-error-400-before-close]

- time: 2026-12-18T22:10:18
  kind: decision
  summary: "8f435c4 细分 414/431：parse_error_status 由回调记录，dead 字段改名复用"
  source: 8f435c4
  affects: [parse-error-400-before-close]
