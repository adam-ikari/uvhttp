---
id: get-path-static-buffer-kept
title: "get_path 保留静态缓冲区：按请求分配被否"
category: decision
status: active
tags: [request, api, allocation]
created: "2026-12-19T12:08:09"
updated: "2026-12-19T12:08:09"
---

<!-- compiled_truth -->
# get_path 保留静态缓冲区：按请求分配被否

## 背景

`uvhttp_request_get_path` 在带 query 的 URL 上去掉 query，结果放在
每次调用复用的静态缓冲区里（6651575 已把生命周期写进 header 与
request-api.md：下次同名调用失效、非线程安全）。

## 尝试

把结果改存到 `request->path`（结构体里一直未使用的字段），第一次调用
`uvhttp_alloc(UVHTTP_MAX_PATH_SIZE)`，由 `uvhttp_request_cleanup` 释放。
这样可以消除「另一个请求的调用覆盖第一个指针」的问题，并有变异负控
可证明（恢复静态缓冲区后新用例红）。

## 否掉的理由

1. **热路径新增一次 1KB 分配**：与 [[alloc-hotpath-measured]] 的取向相反
   （那里连省一次分配都因收益过低而拒绝，这里是新增）。
2. **泄漏面扩大**：ASan 立即在若干「伪造 request 结构体」的单元测试里
   报 1024B 泄漏；它们不调用 cleanup，因为以前没有需要释放的东西。
   真实嵌入者忘记 cleanup 也会泄漏，而 cleanup 本来只释放 parser。
3. **问题本身很窄**：静态缓冲区只在同一线程同时持有两个请求的 path
   指针时才有影响，文档化后调用方可以复制。

## 结论

保留静态缓冲区。`docs/spec/request-api.md` 与头文件写明生命周期；
query 系列指向 `request->url`，生命周期跟随请求。

## 验证

默认 144/144（改动已回退，工作树干净）。


## Timeline

- time: 2026-12-19T12:08:09
  kind: decision
  summary: "Created this page: get_path 保留静态缓冲区：按请求分配被否"
  source: "2026-12-19 巡检：get_path 生命周期评估"
  affects: [get-path-static-buffer-kept]

- time: 2026-12-19T12:08:09
  kind: decision
  summary: "按请求堆分配不划算，保留静态缓冲区并文档化生命周期（6651575）"
  source: 6651575
  affects: [get-path-static-buffer-kept]

- time: 2026-12-19T12:08:09
  kind: decision
  summary: "按请求分配被否：热路径分配 + 泄漏面；保留静态缓冲区并文档化"
  source: 6651575
  affects: [get-path-static-buffer-kept]
