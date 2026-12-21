---
id: release-v400
title: "发布 v4.0.0：MAJOR（删除 uvhttp_server_new_with_loop）"
category: project
status: active
tags: [release, semver, api]
created: "2026-12-21T14:45:17"
updated: "2026-12-21T20:11:38"
---

<!-- compiled_truth -->
# 发布 v4.0.0：MAJOR

## 版本号依据

`0d6790e`（2026-12-18）删除了公开 API `uvhttp_server_new_with_loop`，
方向已定（事件循环归调用方，不恢复该入口）。按 SemVer，删除公开函数是
MAJOR，因此下一版是 **4.0.0**，不是 3.3.0/3.2.1。

## 内容

- 破坏性: 删除 `uvhttp_server_new_with_loop`；`uvhttp_server_new(loop, ...)`
  是唯一入口，库不再创建/关闭/释放事件循环。
- 其余: 协议加固（Host、CONNECT、asterisk-form、%00 与混合编码穿越、
  WS control 帧/Close 码/UTF-8、TLS 1.3 语义、CRL、主机名校验）、静态文件
  （尾斜杠重定向、URL 解码、清单溢出、If-Match/If-None-Match）、压缩
  （Accept-Encoding 协商 + Vary）、代理头（最右项且必须是 IP）、IPv6 监听。

## 验证

- `release_checklist.sh --pre`：8/8（v4.0.0）
- 默认 143/143；ASan 154/154；UBSan 154/154（构建 -j4）

## 后续

合并到 main 与打 tag 由维护者执行（分支可 fast-forward）。`--gates` /
`--post` 两段需要真实的 GitHub release。


## Timeline

- time: 2026-12-21T14:45:17
  kind: decision
  summary: "Created this page: 发布 v4.0.0：MAJOR（删除 uvhttp_server_new_with_loop）"
  source: 9e6b91a
  affects: [release-v400]

- time: 2026-12-21T14:45:17
  kind: decision
  summary: "v4.0.0 定为 MAJOR：公开 API new_with_loop 已删"
  source: 9e6b91a
  affects: [release-v400]

- time: 2026-12-21T15:19:55
  kind: evidence
  summary: "4.0.0 的 CHANGELOG 补齐定版后合入的修复（INM 412、重复 CL、无标注压缩体、压缩 AE/Vary、代理头 IP、CRL 顺序、证书信息截断、ticket key、WS 空载荷、HEAD 回退、v4-mapped）；EN/ZH 同步，release_checklist --pre 8/8（b0afd51）"
  source: b0afd51
  affects: [release-v400]

- time: 2026-12-21T15:46:11
  kind: evidence
  summary: "README/README_CN 同步到 4.0.0：徽章、详细发布记录、Version History 表、示例输出；Key Metrics 仍标 v3.2.0（那组数字是旧版测的）。check-docs 通过，默认 143/143（6da0259）"
  source: 6da0259
  affects: [release-v400]

- time: 2026-12-21T20:11:38
  kind: evidence
  summary: "v4.0.0 已落地：PR #546 以 merge commit 合入（21c9311），CI 故障说明 #547（b523ab1），tag v4.0.0=53b4541 已 push，GitHub Release 建为 pre-release（不转 latest）；随后 #548 roadmap、#549 版本引用、#550 门禁结果，main=1a8922b 默认 143/143。转 latest 待 Actions 恢复（清单在 cluster/design/uvhttp-v4.0.0-promote-checklist.md）"
  source: 1a8922b
  affects: [release-v400]
