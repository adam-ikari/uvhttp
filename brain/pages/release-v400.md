---
id: release-v400
title: "发布 v4.0.0：MAJOR（删除 uvhttp_server_new_with_loop）"
category: project
status: active
tags: [release, semver, api]
created: "2026-12-21T14:45:17"
updated: "2026-12-21T14:45:17"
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
