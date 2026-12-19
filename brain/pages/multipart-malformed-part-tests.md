---
id: multipart-malformed-part-tests
title: "multipart 畸形 part 头的错误路径测试"
category: project
status: active
tags: [multipart, test, security, upload]
created: "2026-12-18T23:40:36"
updated: "2026-12-20T05:41:21"
---

<!-- compiled_truth -->
# multipart 畸形 part 头的错误路径测试

## 问题

`uvhttp_multipart.c` 的 `begin_part` 与 header 累积错误分支此前零覆盖：
缺 Content-Disposition、缺 name 参数、part 头超过
`UVHTTP_MULTIPART_HEADER_MAX`（4096）。上传解析是安全相关路径，
畸形输入必须明确失败，不能静默跳过 part。

## 测试（656c4db，test/unit/test_multipart.cpp）

- `PartWithoutContentDispositionFails`：g_error == "part without
  Content-Disposition"，state == ERROR。
- `PartWithoutFormFieldNameFails`：Content-Disposition 无 name，
  g_error == "part without a form field name"。
- `PartHeadersOverLimitFails`：X-Pad 填满上限再加 7 字节，g_error ==
  "part headers too large"。

## 变异负控（已执行）

- `if (!disp)` 改成 `if (0)` → 第一条红（错误变成缺 name）。
- 缺 name 时不报错而是置空继续 → 第二条红。

第三条不删除守卫做变异：header 缓冲区是 `MAX + 1`，去掉守卫会写越界，
变异本身就成了崩溃而不是可观察的红。

## 验证

默认 142/142、Release 152/152、minimal 105/105、ASan 152/152。


## Timeline

- time: 2026-12-18T23:40:36
  kind: decision
  summary: "Created this page: multipart 畸形 part 头的错误路径测试"
  source: "2026-12-18 巡检：multipart 覆盖率"
  affects: [multipart-malformed-part-tests]

- time: 2026-12-18T23:40:36
  kind: decision
  summary: "缺 Content-Disposition / 缺 name / 头超限三条路径已钉住"
  source: 656c4db
  affects: [multipart-malformed-part-tests]

- time: 2026-12-18T23:40:36
  kind: decision
  summary: "三条畸形 part 头错误路径；两条变异负控；第三条因越界风险不做删除守卫变异"
  source: 656c4db
  affects: [multipart-malformed-part-tests]

- time: 2026-12-20T05:41:21
  kind: decision
  summary: "boundary 行允许 RFC 2046 transport-padding（LWSP）：BOUNDARY_SUFFIX 在 suffix_pos==0 跳过空格/制表符，不再整包拒绝；0/1/5/64 分块测试，去掉分支则红（dcc8d87）"
  source: dcc8d87
  affects: [multipart-malformed-part-tests]
