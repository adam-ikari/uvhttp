---
id: router-array-trie-parity
title: "array/trie 两种 router 存储的差分测试与 12-child 上限"
category: project
status: active
tags: [router, test, parity, trie]
created: "2026-12-19T10:51:39"
updated: "2026-12-21T08:37:18"
---

<!-- compiled_truth -->
# array/trie 两种 router 存储的差分测试与 12-child 上限

## 问题

`uvhttp_router` 有两套存储：低于 `HYBRID_THRESHOLD`(100) 用 array 表，
达到阈值或出现参数路由后迁到 trie。现有测试都在单一模式里断言，
没有直接对照「同一张表两种模式结果相同」。

## 测试（750fce8，test/unit/test_router_mode_parity.cpp）

- 同一张静态路由表分别放进 array router 与 trie router
  （trie 侧先加 120 条嵌套 filler 跨过阈值）。
- 对同一批查询比较 `find_handler`、`match` 的 handler 与参数签名，
  同时断言期望值（两边同错也逃不掉）。
- 参数路由只能进 trie，单独断言 `/items/42/detail` 的 name/value。

## 实测发现的上限

trie 节点最多 12 个 child（`child_indices[12]`）。若路由表需要第 13 个
child，迁移**原子失败**：触发迁移的那条注册返回
`UVHTTP_ERROR_OUT_OF_MEMORY`，router 保持 array 表，后续注册在 array
模式继续工作。扁平 `/filler/<i>` 这类表就会撞上；嵌套 filler 不会。

此前 docs/spec/router-api.md 只写「Migration is transparent: all routes
remain functional」，已改为说明原子失败。`include/uvhttp_router.h`
的 `MAX_ROUTES` 旁也补了注释。MAX_ROUTES=128 与每节点 12 child 是两个
不同的上限。

## 验证

默认 144/144、ASan 154/154、minimal 107/107。

## 遗留

差分测试本身没有做变异负控（本轮未找到既真实又能红的单点变异）；
参数提取上限只在 trie 模式断言。


## Timeline

- time: 2026-12-19T10:51:39
  kind: decision
  summary: "Created this page: array/trie 两种 router 存储的差分测试与 12-child 上限"
  source: "2026-12-19 巡检：router 双实现"
  affects: [router-array-trie-parity]

- time: 2026-12-19T10:51:39
  kind: decision
  summary: "同一路由表在 array/trie 下结果一致；trie 每节点最多 12 child 已文档化"
  source: 750fce8
  affects: [router-array-trie-parity]

- time: 2026-12-19T10:51:39
  kind: decision
  summary: "array/trie 差分测试落地；发现并记录 12-child 原子迁移失败（750fce8）"
  source: 750fce8
  affects: [router-array-trie-parity]

- time: 2026-12-19T11:09:10
  kind: evidence
  summary: "补上变异负控：同路径 GET/POST 双路由；去掉「不同 method 建兄弟节点」逻辑后用例红（7775ed9）"
  source: 7775ed9
  affects: [router-array-trie-parity]

- time: 2026-12-20T15:30:09
  kind: reversal
  summary: "「差分测试无变异负控」作废：补 /a/ 与 /a//b 查询后，把 trie 的 path_has_empty_segment 改成 if(0)，FindHandlerAgrees 报 modes disagree（fa35f45）。参数提取仍只在 trie 模式有直接断言"
  source: fa35f45
  affects: [router-array-trie-parity]

- time: 2026-12-21T08:37:18
  kind: reversal
  summary: "遗留的「参数提取上限只在 trie 模式断言」已有边界测试：test_router_boost_coverage 覆盖恰好 MAX_PARAMS 可完整提取、MAX_PARAMS+1 被拒"
  source: "2026-12-21 巡检"
  affects: [router-array-trie-parity]
