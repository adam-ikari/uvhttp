---
id: install-consumer-smoke
title: "find_package 消费者的安装冒烟测试进 PR 门禁"
category: project
status: active
tags: [ci, install, packaging, find_package]
created: "2026-12-19T03:36:12"
updated: "2026-12-19T03:36:12"
---

<!-- compiled_truth -->
# find_package 消费者的安装冒烟测试进 PR 门禁

## 问题

安装面（install 规则、export set、config 模板、依赖 imported target）
此前只有人工验证。v2.8.0 修过 find_package 之后，没有任何门禁会在它
再次坏掉时变红，只能等到发布。

## 做法（31329a1）

`scripts/ci/check-install-consumer.sh [build-dir]`：

1. `cmake --install <build> --prefix <tmp>/prefix`
2. 生成最小消费者：`find_package(uvhttp REQUIRED)` +
   `target_link_libraries(app PRIVATE uvhttp::uvhttp)`，main 里真的创建
   并释放一个 server
3. 配置、构建、运行，断言输出 `uvhttp <ver> server_new=0`

接入 `.github/workflows/ci-pr.yml` 的 ubuntu-build job。

## 验证

- shellcheck 通过。
- 本地对现有 build 运行：`uvhttp 3.2.0 server_new=0`，OK。
- 变异：从临时 prefix 删掉 `libuv.a` 模拟打包回归 → 消费者链接失败，
  脚本非零退出。

## 注意

脚本默认构建目录相对仓库根解析；从别处运行时传绝对路径。


## Timeline

- time: 2026-12-19T03:36:12
  kind: decision
  summary: "Created this page: find_package 消费者的安装冒烟测试进 PR 门禁"
  source: "2026-12-19 巡检：安装面"
  affects: [install-consumer-smoke]

- time: 2026-12-19T03:36:12
  kind: decision
  summary: "临时 prefix 安装 + 最小消费者构建运行，PR 门禁执行"
  source: 31329a1
  affects: [install-consumer-smoke]

- time: 2026-12-19T03:36:12
  kind: decision
  summary: "安装冒烟脚本进 PR；shellcheck 通过；缺 libuv.a 的变异使脚本失败"
  source: 31329a1
  affects: [install-consumer-smoke]
