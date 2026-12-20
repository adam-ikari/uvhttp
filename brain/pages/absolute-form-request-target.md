---
id: absolute-form-request-target
title: "absolute-form 请求目标必须按路径路由"
category: decision
status: active
tags: [request, http, rfc9112, router]
created: "2026-12-18T21:38:05"
updated: "2026-12-21T04:10:50"
---

<!-- compiled_truth -->
# absolute-form 请求目标必须按路径路由

## 问题

`GET http://example.com/echo HTTP/1.1`（absolute-form，代理式请求行）是
合法请求（RFC 9112 §3.2.2）。uvhttp 之前把整个绝对 URI 存进
`request->url`，router 直接拿它匹配路径，于是所有 absolute-form 请求 404；
`get_path()` 也会把绝对 URI 当路径返回。

## 判据

- origin server MUST 接受 absolute-form（RFC 9112 §3.2.2）。
- MUST 使用请求目标里的 host，忽略 Host 头。
- 本库不做代理，authority 没有消费者。

## 修复（5ca712f）

`on_message_complete` 在分派前调用 `normalize_absolute_form`（原地）：

- `http://host` → `/`
- `http://host?x=1` → `/?x=1`
- `http://host/path?q` → `/path?q`
- 只认 http/https 前缀（大小写不敏感），其余目标形态不动。

规范化放在 on_message_complete 而不是 on_url 累计阶段：URL 可能跨多个读边界
分段到达，只有解析完成时才是完整字符串。

## 测试

`test_http_response_semantics.cpp` 的 `AbsoluteFormTargetRoutesByPath`：
4 种形态（带/不带 path 与 query）各发一个真实请求，断言 200。
变异负控：注释掉规范化调用 → 用例红。

## 验证

- 默认构建 140/140
- minimal（四特性全关）103/103
- ASan 全特性 150/150

## 遗留

`OPTIONS *`（asterisk-form）仍走 router 匹配得到 404，未处理。


## Timeline

- time: 2026-12-18T21:38:05
  kind: decision
  summary: "Created this page: absolute-form 请求目标必须按路径路由"
  source: "2026-12-18 巡检：真实 socket 探测"
  affects: [absolute-form-request-target]

- time: 2026-12-18T21:38:05
  kind: decision
  summary: "absolute-form 规范化到 origin-form 后再分派"
  source: 5ca712f
  affects: [absolute-form-request-target]

- time: 2026-12-18T21:38:06
  kind: decision
  summary: "absolute-form 规范化为 origin-form；4 形态线级测试 + 变异负控"
  source: 5ca712f
  affects: [absolute-form-request-target]

- time: 2026-12-21T04:10:50
  kind: reversal
  summary: "「OPTIONS * 仍 404」的遗留作废：OPTIONS * 在 on_message_complete 里由服务器直接回 200 + Allow: OPTIONS（test_http_response_semantics.OptionsAsteriskGets200Not404），非 OPTIONS 的 asterisk-form 现在回 400（7cd6055）"
  source: "2026-12-21 巡检"
  affects: [absolute-form-request-target]
