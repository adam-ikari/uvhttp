---
id: quality-audit-security-hardening
title: "质量审计：header 溢出、目录列表 XSS、流水线与最小配置门禁"
category: decision
status: active
tags: [security, http, static, ci, coverage]
created: "2026-11-10T05:19:04"
updated: "2026-12-21T13:03:17"
---

<!-- compiled_truth -->
2026-11-10 对全库做产品级质量审计（两个只读审计 agent + 本地门禁），落地以下结论：

**安全/正确性**
- `uvhttp_response_set_header` 曾用 `UVHTTP_MAX_HEADER_VALUE_SIZE`(4096) 作为拷贝上限，而 `uvhttp_header_t::value` 只有 2048 字节：2048–4095 字节的值可越过最后一个 inline header。现按 `sizeof` 拷贝并在超长时返回 `INVALID_PARAM`；不再静默截断。
- 目录列表的 `href` 曾直接插入文件名（文本已转义），可被 `x"><svg onload=...>` 或 `javascript:` 文件名利用。现 href 百分号编码（仅保留 RFC 3986 unreserved），文本 HTML 转义。
- HTTP 流水线：同一读窗口的第二个请求会让 `on_message_complete` 在首个响应完成前重入，覆盖/释放仍在 `uv_write` 中的 body。现在 `on_message_begin` 检测到 `parsing_complete` 已置位时返回 `HPE_PAUSED`，置 `response->keepalive=0`，首个响应写完即关闭；剩余字节丢弃。
- `uvhttp_router_cache` 哈希表上限 4096 满后 `find_slot` 返回 `UINT32_MAX` 并越界写；现在返回 `OUT_OF_MEMORY`。
- `uvhttp_server_free` 曾不释放 `ws_connection_manager` 及其两个 timer；现在先调用 `uvhttp_server_ws_disable_connection_management`。
- 连接构造失败路径统一在 `connection_new_close_cb` 释放 `tls_cipher_buf`；HTTPS WebSocket 读路径补上满窗 scratch 字节处理。
- 请求 header 值超过 `UVHTTP_HEADER_VALUE_BUFFER_SIZE` 时拒绝；`.gz` 变体切换后复检 `max_file_size`。

**门禁**
- CMake 只把实际创建的目标注册进 CTest；此前特性裁剪配置会注册未构建的可执行文件，ctest 报 "Not Run" 并按失败计。
- release gate 的 minimal 配置从"只编译"改为真正跑测试（本地 91/91）。
- 覆盖率文档改为实测值（2026-11-10：70.9% 行 / 86.3% 函数），并明确覆盖率只报告、不设门禁。
- 示例程序消除全部 32 条编译告警；fuzz README 的链接命令补齐 libminiz/libxxhash。

验证：Release 120/120、minimal 91/91、ASan+UBSan 119/119、4 个 libFuzzer 各 30s 无崩溃。


## Timeline

- time: 2026-11-10T05:19:04
  kind: decision
  summary: "Created this page: 质量审计：header 溢出、目录列表 XSS、流水线与最小配置门禁"
  source: created via brain create-page
  affects: [quality-audit-security-hardening]

- time: 2026-11-10T05:19:17
  kind: decision
  summary: Rewrote compiled_truth to the new best understanding
  source: brain update-truth
  affects: [quality-audit-security-hardening]

- time: 2026-11-10T07:35:21
  kind: decision
  summary: "PR #501 已合并到 main（5e96c38），main 上 Release 120/120 通过"
  source: merge verification
  affects: [quality-audit-security-hardening]

- time: 2026-11-10T09:30:45
  kind: decision
  summary: "静态/缓存审计补充：sendfile 改为单次 open(O_NOFOLLOW)+fstat 消除 stat→open 竞态；根路径不再预先替换成 index_file（否则 index 缺失时目录列表不可达且返回 403，改 404）；static_file_handler_wrapper 现在会使用 fallback_context；LRU put 拒绝超过整体内存预算的条目，不再清空缓存后仍超预算"
  source: fix pass
  affects: [quality-audit-security-hardening]

- time: 2026-11-10T10:42:38
  kind: decision
  summary: "代码评审补充修复：静态处理函数负责发送响应，目录列表分支此前只设置 body 不 send，启用 listing 时请求挂起；read_file_content（≤64KB 及 index 文件）同样改为 open(O_NOFOLLOW)+fstat 消除同一 TOCTOU；LRU 拒绝阈值改为与淘汰目标一致的 90% 预算，避免 90%–100% 区间条目清空缓存后仍失败"
  source: "PR #503 review"
  affects: [quality-audit-security-hardening]

- time: 2026-12-16T10:28:49
  kind: note
  summary: "目录列表的可达性：路由只对精确路径匹配（根路由只接 \"/\"），且 static 不 percent-decode，所以请求路径里的 \"/<script>/\" 到不了列表生成，实际的反射面只有根路径本身；但 generate_directory_listing 仍把 request_path 原样插入 title/h1，作为公共 API 输入必须转义。另：列表超过 UVHTTP_MAX_BODY_SIZE 时 set_body 失败被忽略，曾发出 200 + 空 body，现已改为 500。"
  source: "src/uvhttp_static.c generate_directory_listing + uvhttp_static_handle_request"
  affects: [quality-audit-security-hardening]

- time: 2026-12-21T06:34:54
  kind: decision
  summary: "目录清单 HTML 容量下溢：snprintf 截断返回「本应长度」，offset 超过 buffer_size 后下一次写入 size 回绕成巨大值（堆溢出）。头部两次写转义路径，长 '&' 目录路径即可触发；remaining_capacity 越界返回 0。真实目录 + 开启清单的用例；恢复旧写法则 ASan 报 heap-buffer-overflow；默认 143/143、ASan/UBSan 154/154（b80a6b4）"
  source: b80a6b4
  affects: [quality-audit-security-hardening]

- time: 2026-12-21T07:35:30
  kind: decision
  summary: "static 补 If-Match / If-Unmodified-Since（RFC 9110 §13.2.2 前两步）：If-Match 强比较（* 任意、弱标签不匹配），无 If-Match 时查 If-Unmodified-Since；缓存/sendfile/缓冲三条路径在 INM/IMS 之前回 412。过期 If-Match 此前被正常服务。变异负控；默认 143/143、ASan/UBSan 154/154（12583a8）"
  source: 12583a8
  affects: [quality-audit-security-hardening]

- time: 2026-12-21T13:03:17
  kind: decision
  summary: "static 的 If-None-Match 命中按方法区分：GET/HEAD 304，其它方法 412（RFC 9110 §13.1.2），三条发送路径共用 conditional_status；POST 此前得到 304。变异负控；默认 143/143、ASan/UBSan 154/154（ac08b51）"
  source: ac08b51
  affects: [quality-audit-security-hardening]
