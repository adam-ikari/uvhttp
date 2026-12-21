---
id: production-readiness-push
title: "生产级可用推进：四方向并行，分slice验证"
category: decision
status: active
tags: [production, roadmap, audit, api, ops]
created: "2026-11-24T14:05:24"
updated: "2026-12-20T01:25:31"
---

<!-- compiled_truth -->
# 生产级可用推进（2026-11-26）— 内部审计全部清空

## 最后一项已修：非 WS 协议升级残留字节丢失

自定义协议的升级请求与首帧在同一 TCP 写中到达时，字节已被读入 `conn->read_buffer`，但 `on_read` 无条件清零，新 owner 只拿到 fd，首帧丢失。

修复：扩展 `uvhttp_connection_ownership_callback_t` 签名，新增 `const char* buffered, size_t buffered_len`。`transfer_ownership` 在 read_buffer 中定位 `\r\n\r\n`，把其后的字节作为借用缓冲传给回调（文档注明回调返回后需自行拷贝）。只保留一个 ownership 入口，符合奥卡姆——未新增第二个 API。

同步更新：2 个示例回调、2 个测试 mock/签名，新增 `test_upgrade_buffered.cpp` 两例（有残留/无残留），变异「传 NULL/0」→ 红。中英文 CHANGELOG 的 3.1.0 `Removed (breaking)` 段新增签名变更条目。

## 内部审计四项全部清空

栈 BIO、Upgrade token、TLS WANT_WRITE、非 WS 升级残留字节——均已修复并有变异验证。

## 验证

五配置：Release 134/134、Static 135/135、ASan 134/134、UBSan 134/134、32-bit 134/134；`make check-docs`、`check_test_validity --strict`、cppcheck 通过。

## 剩余

无代码级已知缺陷。外部事项：benchmark 同机配对门禁需 GitHub Actions；下游 embedder 跨实例验证需真实宿主。


## Timeline

- time: 2026-11-24T14:05:24
  kind: decision
  summary: "Created this page: 生产级可用推进：四方向并行，分slice验证"
  source: "2026-11-24 用户拍板：四方向全部做"
  affects: [production-readiness-push]

- time: 2026-11-24T14:19:13
  kind: decision
  summary: Rewrote compiled_truth to the new best understanding
  source: "2026-11-24 slice 1-3 完成，审计结果并入范围"
  affects: [production-readiness-push]

- time: 2026-11-24T14:45:56
  kind: decision
  summary: Rewrote compiled_truth to the new best understanding
  source: "2026-11-24 全四方向交付完成：全门禁 123/123"
  affects: [production-readiness-push]

- time: 2026-11-24T15:15:31
  kind: decision
  summary: Rewrote compiled_truth to the new best understanding
  source: "2026-11-24 续：sendfile keep-alive 交错与静态 HEAD 修复，四配置 124/124"
  affects: [production-readiness-push]

- time: 2026-11-24T15:28:55
  kind: decision
  summary: Rewrote compiled_truth to the new best understanding
  source: "2026-11-24 续2：WS 握手合并帧修复，四配置 125/125"
  affects: [production-readiness-push]

- time: 2026-11-24T15:39:47
  kind: decision
  summary: Rewrote compiled_truth to the new best understanding
  source: "2026-11-24 终：全部四方向交付，四配置 126/126"
  affects: [production-readiness-push]

- time: 2026-11-24T16:04:49
  kind: decision
  summary: Rewrote compiled_truth to the new best understanding
  source: "2026-11-24 终2：P2 WS 两项 + 错误观测器，四配置 128/128"
  affects: [production-readiness-push]

- time: 2026-11-24T16:31:49
  kind: decision
  summary: Rewrote compiled_truth to the new best understanding
  source: "2026-11-24 终3：跨线程 async stop，四配置 128/128，含一次 ASan 泄漏发现与修正"
  affects: [production-readiness-push]

- time: 2026-11-24T17:12:46
  kind: decision
  summary: Rewrote compiled_truth to the new best understanding
  source: "2026-11-24 专项：API 原子化 N3 完成，四配置 128/128"
  affects: [production-readiness-push]

- time: 2026-11-25T09:54:57
  kind: decision
  summary: Rewrote compiled_truth to the new best understanding
  source: "2026-11-25 全部续：日志 sink、排水标志、O5、原子多 header，四配置 130/130"
  affects: [production-readiness-push]

- time: 2026-11-25T11:34:38
  kind: decision
  summary: Rewrote compiled_truth to the new best understanding
  source: "2026-11-25 代码评审修复：按 PHILOSOPHY 逐条收敛，四配置 128/128"
  affects: [production-readiness-push]

- time: 2026-11-25T13:27:17
  kind: decision
  summary: Rewrote compiled_truth to the new best understanding
  source: "2026-11-25 真实 embedder 验证：production_app 示例跑通并 ASan 干净"
  affects: [production-readiness-push]

- time: 2026-11-25T14:28:04
  kind: decision
  summary: Rewrote compiled_truth to the new best understanding
  source: "2026-11-25 续：停止时关闭已接收连接 + 请求体超限回 413，四配置全绿"
  affects: [production-readiness-push]

- time: 2026-11-25T18:07:40
  kind: decision
  summary: Rewrote compiled_truth to the new best understanding
  source: "2026-11-25 全三项完成：背压 + O2 命名统一 + 策略 B，四配置全绿"
  affects: [production-readiness-push]

- time: 2026-11-25T20:57:56
  kind: decision
  summary: Rewrote compiled_truth to the new best understanding
  source: "2026-11-25 发布门槛复核：CI 等价门禁全过，32-bit 仅 vendored miniz 阻断"
  affects: [production-readiness-push]

- time: 2026-11-25T22:02:05
  kind: decision
  summary: Rewrote compiled_truth to the new best understanding
  source: "2026-11-25 32-bit 完整支持：构建矩阵与测试套件端到端通过"
  affects: [production-readiness-push]

- time: 2026-11-26T08:23:06
  kind: decision
  summary: Rewrote compiled_truth to the new best understanding
  source: "2026-11-26 32-bit 升级为 CI 阻塞门禁"
  affects: [production-readiness-push]

- time: 2026-11-26T08:32:32
  kind: decision
  summary: Rewrote compiled_truth to the new best understanding
  source: "2026-11-26 32-bit 门禁覆盖 PR + Pre-Release 双工作流"
  affects: [production-readiness-push]

- time: 2026-11-26T10:31:13
  kind: decision
  summary: Rewrote compiled_truth to the new best understanding
  source: "2026-11-26 两轮审计修复：内存安全、连接生命周期、idle timeout"
  affects: [production-readiness-push]

- time: 2026-11-26T11:10:51
  kind: decision
  summary: Rewrote compiled_truth to the new best understanding
  source: "2026-11-26 CVE 自查 + 三项内部审计修复，全门禁 132/132"
  affects: [production-readiness-push]

- time: 2026-11-26T12:16:42
  kind: decision
  summary: Rewrote compiled_truth to the new best understanding
  source: "2026-11-26 奥卡姆剃刀：删重复机制，压掉 brain 重复正文"
  affects: [production-readiness-push]

- time: 2026-11-26T12:30:04
  kind: decision
  summary: "奥卡姆收敛：删静态 token helper / 超时三副本 / config 双读 / 摘链两副本，修正 backpressure 注释；保留用户明确要求的日志接口与双层守卫"
  source: "只读审视代理 + 五配置 ctest 全绿 + brain lint-links"
  affects: [production-readiness-push]

- time: 2026-11-26T13:04:47
  kind: decision
  summary: Rewrote compiled_truth to the new best understanding
  source: "2026-11-26 奥卡姆收敛第二轮：合并 sendfile 两分支，删两个重复测试，保留公共 ABI 字段"
  affects: [production-readiness-push]

- time: 2026-11-26T13:04:47
  kind: decision
  summary: "奥卡姆第二轮：合并 sendfile medium/large 分支删 ~6.7K 重复，删两个被既有用例覆盖的测试；keepalive 影子字段因公共 ABI 保留待 MAJOR"
  source: "只读比对 + 四配置 ctest 全绿"
  affects: [production-readiness-push]

- time: 2026-11-26T13:33:55
  kind: decision
  summary: Rewrote compiled_truth to the new best understanding
  source: "2026-11-26 用户授权删除 conn->keepalive 死字段，五配置全绿"
  affects: [production-readiness-push]

- time: 2026-11-26T13:33:55
  kind: decision
  summary: "用户授权删除 conn->keepalive 死字段：补 padding 保持尺寸，删 6 处写入与 23 处测试读写，五配置全绿"
  source: "git diff + sizeof 探针 + 五配置 ctest"
  affects: [production-readiness-push]

- time: 2026-11-26T15:44:58
  kind: decision
  summary: Rewrote compiled_truth to the new best understanding
  source: "2026-11-26 TLS WANT_WRITE 挂起修复，五配置全绿"
  affects: [production-readiness-push]

- time: 2026-11-26T16:26:52
  kind: decision
  summary: Rewrote compiled_truth to the new best understanding
  source: "2026-11-26 非 WS 升级残留字节修复，内部审计四项全部清空，五配置全绿"
  affects: [production-readiness-push]

- time: 2026-11-26T17:40:01
  kind: evidence
  summary: "用户澄清 3.x.x 尚未完工，保持 VERSION 3.1.1 不合并；补多 server 实例隔离测试（PHILOSOPHY §10），五配置 135/135 全绿"
  source: "test_multi_instance.cpp + 五配置 ctest"
  affects: [production-readiness-push]

- time: 2026-11-26T20:16:14
  kind: decision
  summary: "用户选择 Web 管理台形态（fetch 真实后端）；新增 examples/10_embedding/www/dashboard.html，同源静态提供。实测发现并修复示例 4 处strlen长度错误（/json 尾随 NUL 导致 JSON.parse 失败）"
  source: "dashboard.html + production_app.c + curl/xxd/JSON.parse 实测"
  affects: [production-readiness-push]

- time: 2026-11-27T08:53:36
  kind: decision
  summary: "用户要求端口由命令行参数指定：main 去掉硬编码默认端口，缺参或非法端口直接 exit 2；实测无参/99999 被拒，18081 端口全端点正常，SIGTERM 排水退出"
  source: "production_app.c main + 实测 curl 与退出码"
  affects: [production-readiness-push]

- time: 2026-11-27T10:19:35
  kind: evidence
  summary: "精确扫描所有 examples 的 uvhttp_respond* body 字面量长度，发现并修 5 处真错（中文 UTF-8 字节数、英文手数错误），全部改 strlen；扫描归零，四个示例单独编译通过"
  source: "Python 括号平衡扫描 + cc 单独编译 + ctest"
  affects: [production-readiness-push]

- time: 2026-11-27T10:33:46
  kind: decision
  summary: "用户授权决定：把响应体长度扫描固化为 CI 门禁（scripts/ci/check_response_lengths.py），接入 PR 与 pre-release 双 job；变异验证「15→5」确认 exit 1；CONTRIBUTING 写入字节数判据"
  source: "check_response_lengths.py + ci-pr.yml + ci-release-gate.yml + CONTRIBUTING.md"
  affects: [production-readiness-push]

- time: 2026-11-27T13:16:44
  kind: decision
  summary: "用户授权仅本地提交+本地tag：commit b0424ea（217文件，Conventional Commits refactor(api)!），annotated tag v3.1.1 已创建，未 push。本地领先 origin/main 2 提交（含会话前已有的 a18b76e）"
  source: git commit / git tag / git status
  affects: [production-readiness-push]

- time: 2026-11-27T13:57:21
  kind: evidence
  summary: "用户授权 push 完成：分支 fix/nightly-lcov-unused 推到 6b1637d，tag v3.1.1 推到远端指向 b0424ea；ls-remote 验证两端一致，工作区干净"
  source: "git push + git ls-remote 验证"
  affects: [production-readiness-push]

- time: 2026-11-27T16:40:23
  kind: decision
  summary: "用户授权发布 3.1.2：版本 bump（VERSION/CHANGELOG EN+ZH 38 h2 对齐/README+CN/VitePress 元数据）提交 ce81937；tag v3.1.2 已 push；经 question 确认后 gh release create --prerelease 成功，触发 ci-release-gate(45967170068) 与 ci-benchmark(45967170039)。本地全门禁绿：52/52 示例、doc-sync 31 对、check-docs、长度门禁、test-validity、VitePress build、四配置 ctest 135/136/135/135"
  source: "VERSION + CHANGELOG + README + VitePress config + gh release create + gh run list"
  affects: [production-readiness-push]

- time: 2026-11-29T22:11:57
  kind: decision
  summary: "v3.1.2 pre-release 首次门禁：benchmark success、release gate failure（4 类既有问题：compression_server UAF、TempDir 硬编码 /tmp/opencode、umbrella 未暴露 connection API、minimal 无 mbedtls target）。修复提交 503bc4e 本地复现 CI 失败配置全绿（minimal 103/all-on 136/static-files 136 + 四配置 + 52 示例）。用户说 fix：force-push v3.1.2 tag 到 503bc4e、删除并重建 pre-release 触发门禁重跑（release gate 46271452579、benchmark 46271452614）"
  source: "gh release / git tag -f / 本地 CI 配置复现 + ctest"
  affects: [production-readiness-push]

- time: 2026-11-29T22:41:28
  kind: evidence
  summary: "v3.1.2 重跑门禁双绿：release gate 46271452579 success、benchmark 46271452614 success；pre-release 已发布（2026-11-29T14:11:27Z），tag 两端一致指向 503bc4e。按项目策略 pre-release 是转正式发布的必经阶段，正式 release（latest）需用户另行授权"
  source: "gh api actions/runs + gh release view + tag ref 验证"
  affects: [production-readiness-push]

- time: 2026-11-30T13:00:54
  kind: decision
  summary: "用户问'覆盖率够了吗'：实测 lines 80.4% (4323/5374) / functions 94.8% (289/305) / branches 无数据（本地 lcov 1.14 采集不出）；nightly 只上传报告无阈值门禁。判断两处都不够：验证配置覆盖度（v3.1.2 首轮门禁失败实证）、代码分支覆盖不可见。修：scripts/ci/verify-release-gate.sh 精确镜像 release gate 六配置（每配置清理避免撑爆 /tmp）、Makefile 入口、ci-nightly lcov 四处加 branch flag。6/6 绿 + 变异验证（去 connection include 复现 CI 失败）。未做覆盖率阈值门禁（需定阈值，风险高）"
  source: "lcov --summary 实测 + verify-release-gate.sh + 变异验证 + gh workflow"
  affects: [production-readiness-push]

- time: 2026-12-08T12:07:29
  kind: reversal
  summary: "nightly 自 12 月 3 日连续红：lcov 2.4 + gcov 15.2.0 在 capture 阶段 die(unknown index 0)（FNA 引用未声明 FN 索引，lcovutil.pm:8900）。--ignore-errors 无效。推翻上一轮把 lcov 分支 flag 当解法：改用 gcovr（原生合并多 target、分支默认导出、上游声明支持 gcc-15），删除 fix_lcov_aggregation.py。本地 GCC 11.4 + gcovr 8.6 实测 lines 80.4%/functions 94.8%/branches 72.5%，make coverage 端到端通过。CI 的 gcov 15 环境无法本地验证"
  source: "gh run 47755568733 日志 + lcovutil 2.4 源码 + 本地 gcovr 实测"
  affects: [production-readiness-push]

- time: 2026-12-08T12:57:16
  kind: decision
  summary: "按项目流程（issue #496 原文：修复后合并，nightly 自动验证）开 PR #510：fix/nightly-lcov-unused → main（13 提交，含 3.1.2 发布、release gate 修复、verify-release-gate 脚本、nightly gcovr 修复，Closes #496）。不自行合并，合并权留用户。PR CI 在真实 GCC 15 环境验证本地无法确认的部分"
  source: "gh pr create #510 + git rev-list（origin/main 仅多 #509 合并提交）"
  affects: [production-readiness-push]

- time: 2026-12-08T13:15:17
  kind: evidence
  summary: "PR #510 评审完成：首轮 CI 11 项全绿；实质审查 224 文件后修复 3 处（API_REFERENCE 版本头 v3.1.1→v3.1.2、verify-release-gate.sh 默认 BUILD_ROOT 去机器路径、189 处改动行行尾空白 + EOF 空行，difflib 只清本 PR 变更行），提交 138f75c；重跑 PR CI 亦全绿（47991712720）。PR 已可合并，合并权留用户"
  source: "gh pr checks 510 两次 + git diff 审查 + 138f75c"
  affects: [production-readiness-push]

- time: 2026-12-08T13:58:35
  kind: decision
  summary: "用户授权合并：PR #510 以 merge commit 合入 main（17e4820），本地 main 已同步 0/0。main 无分支保护。已手动 dispatch nightly（47998208297）在 main 上立即验证 gcovr 修复，不等下一晚计划任务；监控 test-coverage job"
  source: "gh pr merge 510 --merge + gh workflow run ci-nightly.yml --ref main"
  affects: [production-readiness-push]

- time: 2026-12-08T16:33:56
  kind: evidence
  summary: "nightly 修复完成并验证：手动 dispatch 48018218081 整轮 success（test-coverage/stress/ubsan/security 全过），main 9036d57。五轮收敛：lcov 2.4+GCC15 崩溃→换 gcovr；gcovr 处理 deps 坏 .gcda→读源码确认 --gcov-exclude 只过滤输出文件，改为采集前删 deps .gcda；最后 --title→--html-title。issue #496 已关闭。教训：门禁修复必须每层在真实环境复验，不能凭单点证据宣布完成"
  source: "gh run 48018218081 + gcovr 源码 formats/gcov/read.py + 五次 dispatch 日志"
  affects: [production-readiness-push]

- time: 2026-12-11T13:45:35
  kind: decision
  summary: "用户选'开始'后做覆盖率地板门禁：阈值 lines 79 / functions 93 / branches 71（基线 80.4/94.8/72.5，留余量防噪声），接入 nightly gcovr 与 make coverage，TESTING_GUIDE 中英说明。变异验证：99 阈值 rc=2 且 lcov 报告仍写出，79/93/71 rc=0。此前评估的覆盖率问题（无门禁）由此关闭"
  source: "gcovr 实测 + Makefile/ci-nightly.yml + TESTING_GUIDE"
  affects: [production-readiness-push]

- time: 2026-12-14T10:18:40
  kind: evidence
  summary: "nightly 复验通过：49195842175 的 test-ubsan 与 test-coverage 均 success（main 7b37792）。根因是两处被配置差异掩盖的测试失败（A4 语义变更后旧测试未更新、B2 测试读未清零缓冲），PR #531 修复。教训：门禁一律以 ctest 退出码判定，不再 grep 计数行"
  source: "gh run 49195842175 + PR #531 + 四配置退出码验证"
  affects: [production-readiness-push]

- time: 2026-12-15T14:28:11
  kind: decision
  summary: "生产级可用性下一项（内存/请求）：body 缓冲改为惰性分配。无 body 请求不再预分配 8KiB；on_body 首字节时从 INITIAL_BUFFER_SIZE 起步。get_body 对无 body 返回 NULL（既有契约）。四配置全绿 147/148/147/147，52/52 示例，CHANGELOG Unreleased 中英 40/40"
  source: "src/uvhttp_request.c + test_request_*_coverage.cpp + CHANGELOG"
  affects: [production-readiness-push]

- time: 2026-12-15T15:33:00
  kind: decision
  summary: "server_free 生命周期根因修复：引用计数延迟释放（复用 _padding5 三槽）。每个存活连接/listen/async handle 持一引用，最后一个（含哨兵）才执行 server_destroy（原 free 尾部提取）。close_listen_handle 恰好一次并报告回调在途；connection_new 登记进 server->connections（此前只有 accept 登记）；on_connection 在 free 中拒绝新连接。新增 test_server_free_lifetime 2 项断言 uv_loop_close==0；四配置退出码 0（148/149/148/148），ASan 清零"
  source: "src/uvhttp_server.c + src/uvhttp_connection.c + test_server_free_lifetime.cpp"
  affects: [production-readiness-push]

- time: 2026-12-18T19:19:18
  kind: evidence
  summary: "uvhttp_context_init 曾忽略 TLS/WS/config 三个子初始化器的失败并返回 OK、置 initialized=1。现按序传播（NOT_SUPPORTED 除外），失败回滚本轮 TLS/WS，全部成功才置 initialized。反例：TYPE=2 全库构建注入分配失败，修复前 OK/1，修复后错误/0；TYPE=2 全量 140/140。"
  source: "2026-12-18 context init 错误传播"
  affects: [production-readiness-push]

- time: 2026-12-18T19:19:18
  kind: evidence
  summary: "keep-alive 竞态：上一响应未完成时下一请求已到，on_message_begin 暂停解析但旧代码置 keepalive=0 并丢弃字节，快速客户端随机断连。现 on_read 保存 error_pos 之后字节并停止读，写完成后 idle 重启解析；只恢复一个待处理请求，遇第三个请求则以 keepalive=0 关闭。KeepAlive 默认/TYPE=2 各 100/100，Pipelined 100/100，默认 140/140、TYPE=2 140/140、ASan 150/150。"
  source: "2026-12-18 keep-alive 下一请求"
  affects: [production-readiness-push]

- time: 2026-12-18T20:11:00
  kind: reversal
  summary: "上一 keep-alive 记录的「只恢复一个待处理请求」作废：uv_read_stop 之后完整串行处理是稳定的（默认与 TYPE=2 各 200/200，20 个流水线请求全部应答）。此前的偶发失败来自 stress 客户端把 EINTR 当致命错误，测试已改为重试；不是服务器丢字节。"
  source: "2026-12-18 流水线复测"
  affects: [production-readiness-push]

- time: 2026-12-18T20:28:22
  kind: evidence
  summary: "状态行 reason phrase 不全：206/416/302/409/413/414/415/429/504/202 等都输出 Unknown（范围响应是 HTTP/1.1 206 Unknown）。已补全库与示例实际使用的码，未知码仍 Unknown；新增 25 码测试，静态范围实测 206 Partial Content / 416 Range Not Satisfiable，默认 140/140、ASan 150/150。"
  source: "2026-12-18 状态行 reason phrase"
  affects: [production-readiness-push]

- time: 2026-12-20T01:25:31
  kind: reversal
  summary: "TLS WANT_WRITE 只修了错误码区分：writable poll 实际在 uv_tcp 的 fd 上 init 失败（UV_EEXIST）并关闭连接。现改用 dup fd，见 [[tls-want-write-poll]]（36a210e）"
  source: 36a210e
  affects: [production-readiness-push]
