---
id: clang-format-ratchet
title: "clang-format 改为棘轮门禁"
category: decision
status: active
tags: [ci, format, test]
created: "2026-12-19T15:46:06"
updated: "2026-12-19T15:55:49"
---

<!-- compiled_truth -->
# clang-format 改为棘轮门禁

## 问题

全树不是 clang-format 干净的：未改动的 src/uvhttp_router.c 在
clang-format 14、18、NDK 18.0.3 下都有违规，main→HEAD 的逐文件对比显示
总违规数还在增长（多数来自本次会话之前的提交）。`--dry-run --Werror`
门禁因此永远是红的，等于没有门禁。

## 做法（5d4c135）

`scripts/ci/check-format-ratchet.py`：

- 对 `git ls-files src include test/unit` 的每个 .c/.h/.cpp 统计
  clang-format 违规数
- 与 `scripts/ci/clang-format-baseline.json` 的逐文件基线比较，只拦「变多」
- 基线记录 clang-format 主版本；版本不一致直接报错（不同版本的计数不可比）
- `--update` 重建基线

接入 `release_checklist --pre` 的静态检查段。

## 基线

clang-format 18：218 个文件 / 4502 条。

## 验证

`release_checklist --pre`：8 通过 / 0 未过。
给 src/uvhttp_utils.c 加一个多余空格 → 输出
`src/uvhttp_utils.c: clang-format violations 0 -> 1` 并退出 1；恢复后通过。

## 取舍

把既有 4502 条违规当作已接受基线。要真正清零需要一次全树格式化，
并且先确定唯一的 clang-format 版本；那是单独的决定。


## Timeline

- time: 2026-12-19T15:46:06
  kind: decision
  summary: "Created this page: clang-format 改为棘轮门禁"
  source: "2026-12-19 巡检：release checklist 恒红项"
  affects: [clang-format-ratchet]

- time: 2026-12-19T15:46:06
  kind: decision
  summary: "逐文件基线只拦新增；版本不符显式报错；--pre 8/8"
  source: 5d4c135
  affects: [clang-format-ratchet]

- time: 2026-12-19T15:46:06
  kind: decision
  summary: "棘轮落地：基线 218 文件/4502 条；版本不符报错；--pre 8/8"
  source: 5d4c135
  affects: [clang-format-ratchet]

- time: 2026-12-19T15:55:49
  kind: decision
  summary: "update 只降不升: 提高基线需 force; 验证 0 到 1 被拒, force 接受, 恢复后回到 4502 (dbfe254)"
  source: dbfe254
  affects: [clang-format-ratchet]
