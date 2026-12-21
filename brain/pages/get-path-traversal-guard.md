---
id: get-path-traversal-guard
title: "get_path 无查询串分支缺安全校验（已修复）"
category: project
status: active
tags: [request, path, security, defect]
created: "2026-12-18T02:39:51"
updated: "2026-12-20T20:19:19"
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

## 混合编码补强（2c2d23c）

`uvhttp_validate_url_path` 此前只拦相邻的 `%2e%2e`，`..%2e`、`.%2e`、
`%2e.`、`..%2f`、`..%5c` 等混合拼写能过（上一版把这一点记为既有契约）。
现在流式解码 `%XX` 后按段判断：一段里 >=2 个点且无其它字符即拒绝，解码
出的 NUL 当数据而不是结尾。`file..txt` 这类文件名不受影响。

## 测试

- `test_request_boost_coverage.cpp` 的 `GetPath_NoQuery_TraversalReturnsRoot`：
  `/../etc/passwd`、`/static/%2E%2e/secret`、`/a/..%2e/b` 均须返回 `"/"`。
  修复前为红（返回原串），修复后为绿；变异（把条件改成 `if (0)`）后复现红。
- `test_url_path_encoding.cpp`：`MixedEncodedDotDotTraversalIsRejected`
  （6 种混合拼写 + 结尾 `..`）与 `DotRunsInsideNamesAreAccepted`。
  变异（关掉段判断）后两个用例都红。
- `test_request_comprehensive_coverage.cpp` 三处断言原钉死“返回原 url”，
  行为改变后更新为“返回 /”。

## 验证

- 默认构建：修复时 ctest 140/140；混合编码补强后 143/143。
- ASan（static + router cache ON）：两个测试文件全过，无 sanitizer 报告；
  补强后 154/154；UBSan 154/154。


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

- time: 2026-12-20T12:04:26
  kind: decision
  summary: "混合编码穿越也已拦截"
  source: 2c2d23c
  affects: [get-path-traversal-guard]

- time: 2026-12-20T12:05:30
  kind: reversal
  summary: "上一版「..%2e 等混合拼写作废：2c2d23c 让 uvhttp_validate_url_path 流式解码 %XX 后按段判断，混合拼写与 ..%2f/..%5c 都被拒绝；文件名点串不受影响。变异负控；默认 143/143、ASan/UBSan 154/154"
  source: 2c2d23c
  affects: [get-path-traversal-guard]

- time: 2026-12-20T17:39:26
  kind: decision
  summary: "校验器拒绝 %00：解码后是 C 字符串结尾，/safe%00.php 对调用方显示为 /safe；文件名不可能含 NUL。顺带修 isxdigit 负 char 的 UB。两个用例（validator + get_path）在变异后都红；默认 143/143、ASan/UBSan 154/154（360a1e5）"
  source: 360a1e5
  affects: [get-path-traversal-guard]

- time: 2026-12-20T20:19:19
  kind: decision
  summary: "static 文件名先解码再查文件系统：url_path_decode 解码 %XX、保留 %2F（段内数据）、拒 %00；resolve_safe_path 拆出 validated 变体，校验仍针对编码形式，拼接用解码形式，公开 API 不变。空格/UTF-8 文件名可服务，%2F 不成为分隔符；两个变异负控独立红；默认 143/143、ASan/UBSan 154/154（d0bf8f9）"
  source: d0bf8f9
  affects: [get-path-traversal-guard]
