---
id: get-path-traversal-guard
title: "get_path 无查询串分支缺安全校验（已修复）"
category: project
status: active
tags: [request, path, security, defect]
created: "2026-12-18T02:39:51"
updated: "2026-12-19T12:54:21"
---

<!-- compiled_truth -->
# get_path 无查询串分支缺安全校验

## 缺陷

`uvhttp_request_get_path`（src/uvhttp_request.c）有两个返回分支：

- 带 `?`：拷贝路径到 `path_buffer` 后调用 `uvhttp_validate_url_path`
- 无 `?`：直接 `return url`

url 由客户端控制（`GET /../etc/passwd HTTP/1.1`），所以无查询串时穿越、
危险字符、坏 `%XX` 都原样交给调用方。两个分支对同一个输入必须同规则。

## 修复（c62f40b）

无查询串分支同样校验：`url[0] && !uvhttp_validate_url_path(url)` 时返回
`"/"`。空 url 仍返回 `""`（既有调用方以此判断“无路径”，不是路径）。

## 测试

- `test_request_boost_coverage.cpp` 新增 `GetPath_NoQuery_TraversalReturnsRoot`：
  `/../etc/passwd` 与 `/static/%2E%2e/secret` 均须返回 `"/"`。修复前为红
  （返回原串），修复后为绿；变异（把条件改成 `if (0)`）后复现红。
  `..%2e` 这类混合拼写不被 `uvhttp_validate_url_path` 拦截，属该校验器的
  既有契约，未在本页范围。
- `test_request_comprehensive_coverage.cpp` 三处断言原钉死“返回原 url”，
  行为改变后更新为“返回 /”。

## 验证

- 默认构建：ctest 140/140。
- ASan（static + router cache ON）：两个测试文件全过，无 sanitizer 报告。


## Timeline

- time: 2026-12-18T02:39:51
  kind: decision
  summary: "Created this page: get_path 无查询串分支缺安全校验（已修复）"
  source: "2026-12-18 任务：无查询串路径穿越后修复"
  affects: [get-path-traversal-guard]

- time: 2026-12-18T02:40:05
  kind: decision
  summary: "无查询串分支现与带查询分支同规则校验，不安全路径返回 /"
  source: c62f40b
  affects: [get-path-traversal-guard]

- time: 2026-12-18T02:40:05
  kind: decision
  summary: "修复 c62f40b：无查询串路径校验；默认 ctest 140/140，ASan 两个测试文件全绿"
  source: "2026-12-18 任务"
  affects: [get-path-traversal-guard]

- time: 2026-12-19T12:31:17
  kind: evidence
  summary: "HTTP 线级穿越测试：8 种向量（含 --path-as-is 原始 /../）+ 正向对照，根目录外 sentinel 从不出现（8c72af4，仅 static ON 编译）"
  source: 8c72af4
  affects: [get-path-traversal-guard]

- time: 2026-12-19T12:54:21
  kind: evidence
  summary: "分层变异：单层关闭仍绿（两层互为备份）；同时关 URL 校验与 resolve_safe_path 两个包含检查后 /../、/./../、//../ 都能取到根外 sentinel（59bb356）"
  source: 59bb356
  affects: [get-path-traversal-guard]
