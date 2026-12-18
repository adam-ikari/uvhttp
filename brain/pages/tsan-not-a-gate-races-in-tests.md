---
id: tsan-not-a-gate-races-in-tests
title: "TSAN 从不进 CI：本地跑出的竞态都在测试脚手架"
category: project
status: active
tags: [test, tsan, threading, ci]
created: "2026-12-17T09:58:44"
updated: "2026-12-19T05:59:25"
---

<!-- compiled_truth -->
# TSAN 从不进 CI：本地跑出的竞态都在测试脚手架

## 现状

`ENABLE_TSAN` 是 CMake 选项，但没有任何 CI job 使用它（grep .github/workflows 无结果）。
2026-12-17 首次在本地完整跑了一遍。

## 怎么跑

新内核的高 ASLR 熵会让 TSAN 直接 `FATAL: ThreadSanitizer: unexpected memory mapping`，
需要对子进程关掉 ASLR：

```bash
cmake -S . -B /tmp/opencode/uvhttp-tsan -DCMAKE_BUILD_TYPE=Debug \
  -DENABLE_TSAN=ON -DBUILD_WITH_STATIC_FILES=ON -DBUILD_WITH_ROUTER_CACHE=ON \
  -DBUILD_BENCHMARKS=OFF
cmake --build /tmp/opencode/uvhttp-tsan -j$(nproc)
setarch $(uname -m) -R ctest --test-dir /tmp/opencode/uvhttp-tsan -j1
```

## 结果

150 项中 148 通过，2 项失败：`test_server_request_filter`、`test_e2e_automated`。

- `test_server_request_filter`：`LiveServer` 在 `std::thread` 里跑 uv loop，
  主线程同时调 `uvhttp_server_take_context`、读 context 计数器；
  线程探测与主线程读写 server->context / config 无同步（靠 usleep 碰运气）。
- `test_e2e_automated`：约 100 条报告，多数是主线程 `uvhttp_static_clear_cache`
  与服务器线程的 LRU cache 操作（`uvhttp_lru_cache_clear`、`free_cache_entry`）
  交错；另有 uvhttp_free 分配器计数器竞态。

## 分类

这些是**测试脚手架违反 loop-thread 契约**，不是已证明的产品缺陷：
server 的 setter/clear 类 API 没有文档承诺线程安全，真实使用应在 loop 线程调用。
要启用 TSAN 门禁，先得把 LiveServer/e2e fixture 改成“所有 server 操作都在 loop 线程、
或先停 loop 再读状态”，属于中等工程，不是一行修复。

## 教训

TSAN 只有在噪声清零后才有价值；当前先记录基线，不要贸然加进 CI。


## Timeline

- time: 2026-12-17T09:58:44
  kind: decision
  summary: "Created this page: TSAN 从不进 CI：本地跑出的竞态都在测试脚手架"
  source: "2026-12-17 ENABLE_TSAN 本地构建"
  affects: [tsan-not-a-gate-races-in-tests]

- time: 2026-12-17T09:59:00
  kind: decision
  summary: Rewrote compiled_truth to the new best understanding
  source: 2026-12-17 /tmp/opencode/uvhttp-tsan
  affects: [tsan-not-a-gate-races-in-tests]

- time: 2026-12-19T05:59:25
  kind: evidence
  summary: "2026-12-19: test_server_request_filter 已 TSAN 清零（LiveServer::on_loop 停线程再改 server/context；18/18，0 warnings，e98f3d5）；test_e2e_automated 的 fixture 竞态仍未处理"
  source: e98f3d5
  affects: [tsan-not-a-gate-races-in-tests]
