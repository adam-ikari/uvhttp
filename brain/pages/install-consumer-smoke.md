---
id: install-consumer-smoke
title: "find_package 消费者的安装冒烟测试进 PR 门禁"
category: project
status: active
tags: [ci, install, packaging, find_package]
created: "2026-12-19T03:36:12"
updated: "2026-12-19T03:57:16"
---

<!-- compiled_truth -->
# find_package / pkg-config 消费者的安装冒烟测试进 PR 门禁

## 问题

安装面（install 规则、export set、config 模板、依赖 imported target、
.pc 文件）此前只有人工验证。v2.8.0 修过 find_package 之后，没有任何
门禁会在它再次坏掉时变红，只能等到发布。

## 做法

`scripts/ci/check-install-consumer.sh [build-dir]`：

1. `cmake --install <build> --prefix <tmp>/prefix`
2. 生成最小消费者 `main.c`（真的创建并释放一个 server）：
   - CMake：`find_package(uvhttp REQUIRED)` +
     `target_link_libraries(app PRIVATE uvhttp::uvhttp)`
   - pkg-config：`pkg-config --cflags uvhttp` +
     `pkg-config --static --libs uvhttp`
3. 两种方式都配置/编译/运行，断言输出 `uvhttp <ver> server_new=0`

接入 `.github/workflows/ci-pr.yml` 的 ubuntu-build job。

.pc 的 prefix 在 configure 时固定，`cmake --install --prefix` 不重写它
（已记录的取舍），所以 pkg-config 分支用 `--define-variable=prefix`；
按 CMAKE_INSTALL_PREFIX 安装的消费者不需要。缺少 pkg-config 时脚本
直接失败，不静默跳过。

## 验证

- shellcheck 通过。
- 本地对现有 build 运行：两种消费者都输出 `uvhttp 3.2.0 server_new=0`。
- 变异：从 prefix 删掉 `libuv.a` → CMake 消费者链接失败；把
  pkg-config 的 cflags 置空 → 编译失败。脚本都以非零退出。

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

- time: 2026-12-19T03:46:00
  kind: decision
  summary: "find_package 与 pkg-config 两种消费者都在 PR 门禁里构建运行"
  source: cabfaac
  affects: [install-consumer-smoke]

- time: 2026-12-19T03:46:00
  kind: decision
  summary: "pkg-config 消费者也纳入；cflags 置空的变异使脚本失败（cabfaac）"
  source: cabfaac
  affects: [install-consumer-smoke]

- time: 2026-12-19T03:57:16
  kind: evidence
  summary: "pkg-config 分支去掉 --define-variable：.pc 可重定位后直接使用；模板回退的变异使脚本失败（465e991）"
  source: 465e991
  affects: [install-consumer-smoke]
