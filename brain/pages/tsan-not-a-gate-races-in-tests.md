---
id: tsan-not-a-gate-races-in-tests
title: "TSAN 从不进 CI：本地跑出的竞态都在测试脚手架"
category: project
status: active
tags: [test, tsan, threading, ci]
created: "2026-12-17T09:58:44"
updated: "2026-12-20T23:03:42"
---

<!-- compiled_truth -->
# TSAN 已进 nightly 门禁

## 现状（2026-12-19）

`ENABLE_TSAN=ON` 的全量 ctest：**153/153 通过，0 warnings**。
`.github/workflows/ci-nightly.yml` 新增 `test-tsan` job（ASan/UBSan 都
看不到数据竞争）。

## 怎么跑

新内核的高 ASLR 熵会让 TSAN 直接
`FATAL: ThreadSanitizer: unexpected memory mapping`，需要对子进程关掉 ASLR：

```bash
cmake -S . -B build_tsan -G Ninja -DCMAKE_BUILD_TYPE=Debug \
  -DENABLE_TSAN=ON -DBUILD_WITH_STATIC_FILES=ON -DBUILD_WITH_ROUTER_CACHE=ON \
  -DBUILD_BENCHMARKS=OFF
cmake --build build_tsan -j$(nproc)
cd build_tsan && setarch $(uname -m) -R ctest -j4
```

## 之前的竞态都在测试脚手架

首次完整跑（2026-12-17）150 项中 148 通过，2 项失败：
`test_server_request_filter`、`test_e2e_automated`。两处都是主线程在
loop 线程服务时访问 server/context/静态缓存字段（这些 API 不承诺线程
安全，真实用法应在 loop 线程调用）。

修复方式都是 `on_loop(fn)`：停 loop 线程 → 执行 → 重启。
`LiveServer` 于 e98f3d5，`E2ETestServer` 于 a500e51。

## 判据

TSAN 只有在噪声清零后才有价值；先修脚手架，再把门禁接进 CI。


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

- time: 2026-12-19T06:25:36
  kind: decision
  summary: "TSAN 已清零并进 nightly 门禁（a500e51）"
  source: a500e51
  affects: [tsan-not-a-gate-races-in-tests]

- time: 2026-12-19T06:25:36
  kind: reversal
  summary: "推翻「TSAN 不进 CI」：E2E fixture 清零（a500e51）后全套 153/153、0 warnings，nightly 增加 test-tsan"
  source: a500e51
  affects: [tsan-not-a-gate-races-in-tests]

- time: 2026-12-19T09:07:29
  kind: evidence
  summary: "2026-12-19 当前树复核：TSAN 全量 153/153、0 warnings（含新增 TLS/wss/Date/400 等用例），nightly test-tsan 门禁有依据"
  source: cfdc3e6
  affects: [tsan-not-a-gate-races-in-tests]

- time: 2026-12-19T10:12:26
  kind: evidence
  summary: "docs/dev/CI_CD.md 同步：PR matrix 10 个配置、release-gate 12 个、nightly 含 TSAN、ubuntu-build 含安装消费者冒烟与嵌入示例运行（709f247）"
  source: 709f247
  affects: [tsan-not-a-gate-races-in-tests]

- time: 2026-12-20T05:00:29
  kind: evidence
  summary: "TSAN 全量第二次运行 test_static_range 失败：TearDown 在 sendfile 线程池 worker 完成通知前 uvhttp_free(loop)（test_static_range.cpp:182），worker 锁 loop->wq_mutex 报 heap-use-after-free；同一用例 --gtest_repeat=100 不复现。既有脚手架竞态，与 WS Close 改动无关；建议 TearDown 循环 uv_run 直到 uv_loop_close 返回 0 再释放"
  source: 2026-12-20 /tmp/opencode/uvhttp-tsan
  affects: [tsan-not-a-gate-races-in-tests]

- time: 2026-12-20T05:36:25
  kind: decision
  summary: "TearDown 释放 loop 前必须确认 uv_loop_close 返回 0：EBUSY 时 uv_run(NOWAIT) 重试（test_loop_drain.h，1ms 间隔上限 1s），四个 sendfile/server 测试改用它；确定性用例（先投递 sleep 的 uv_queue_work，首次 close 必 EBUSY）+ 变异负控（重试改 0 则 ASSERT 红，且失败路径不释放 busy loop）（0f71825）"
  source: 0f71825
  affects: [tsan-not-a-gate-races-in-tests]

- time: 2026-12-20T23:03:42
  kind: evidence
  summary: "ASan 插桩程序同样受高熵 ASLR 影响：fuzz_static_path 在 -runs=0（不进目标代码）时 20 次里 2 次段错误、无 crash-* 产物，setarch -R 下 0/20；不是库缺陷。fuzz README 已写 workaround（4c4e7c9）"
  source: 4c4e7c9
  affects: [tsan-not-a-gate-races-in-tests]
