---
id: status-reason-phrases
title: "标准状态码的 reason phrase 表"
category: decision
status: active
tags: [response, http, status]
created: "2026-12-18T22:15:01"
updated: "2026-12-18T22:15:01"
---

<!-- compiled_truth -->
# 标准状态码的 reason phrase 表

## 问题

`get_status_text`（src/uvhttp_response.c）只覆盖库内部与示例用到的一小部分
状态码，其余都落到 `default: "Unknown"`，线上是
`HTTP/1.1 301 Unknown`。reason phrase 按 RFC 9110 不参与协议语义
（客户端必须忽略它），但它出现在日志、`curl -v`、抓包与人工排障里。

## 判据

- 已分配的标准码给 IANA 注册表里的名字（含 WebDAV：207/208/423/424/507/508，
  以及 226/425/451/511）。
- 未分配或保留的码（306、418）不编造名字，保持 Unknown。
- 库内部有常量的码继续用常量分支，避免硬编码值。

## 修复（bba58ee）

补齐约 35 个 case。413 保留既有的 "Payload Too Large"（RFC 9110 现名
"Content Too Large"，改名会破坏现有调用方与测试，不在本次范围）。

## 测试

`test/unit/test_response_full_coverage_enhanced.cpp` 的
`StatusReasonPhrases` 表扩展到全部已映射状态码，逐条断言状态行。
变异负控：删掉 301 分支 → 用例红。

## 验证

默认 140/140、Release 150/150、minimal 103/103、ASan 150/150。


## Timeline

- time: 2026-12-18T22:15:01
  kind: decision
  summary: "Created this page: 标准状态码的 reason phrase 表"
  source: "2026-12-18 巡检：响应状态行"
  affects: [status-reason-phrases]

- time: 2026-12-18T22:15:01
  kind: decision
  summary: "按 IANA 注册表补齐常见标准码，不编造未分配码"
  source: bba58ee
  affects: [status-reason-phrases]

- time: 2026-12-18T22:15:01
  kind: decision
  summary: "补齐标准 reason phrase；表驱动测试 + 变异负控"
  source: bba58ee
  affects: [status-reason-phrases]
