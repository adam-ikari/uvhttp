---
id: tls-cert-tests-silent-skip
title: "证书信息测试静默跳过：if(parse==0) 改为显式断言"
category: project
status: active
tags: [test, tls, ci, false-positive]
created: "2026-12-17T08:35:20"
updated: "2026-12-17T08:35:34"
---

<!-- compiled_truth -->
# 证书信息测试静默跳过：if(parse==0) 改为显式断言

## 现象

`test/unit/test_tls_api_coverage.cpp` 的 `GetCertSubjectValid` / `GetCertIssuerValid` /
`GetCertSerialValid` 用相对路径 `test/certs/server.crt` 解析证书，并用
`if (ret == 0) { 断言 }` 包住断言。ctest 的工作目录是 `build/`，相对路径不可达，
parse 必然失败，三个测试恒绿且零验证。

`scripts/ci/check_test_validity.py --strict` 因静默跳过从基线 15 涨到 18 而失败。

## 修复

- 新增 `test/unit/test_cert_path.h`：`uvhttp_test_cert_path(name)` 从 `__FILE__`
  截出项目根再拼 `test/certs/<name>`（CMake 构建下 `__FILE__` 是绝对路径）。
- 三个测试改为 `ASSERT_EQ(parse, 0) << path` + 真实断言，不再有 if 守卫。
- `test_tls_cert_info.cpp` 原有的同类路径逻辑改为复用该 helper。

## 验证

- 变异负控：临时移走 `test/certs/server.crt` → 三个测试显式变红（修复前全绿）。
- `check_test_validity.py --strict`：静默跳过 18 → 15，PASS。
- 默认构建 139/139，static 构建 150/150（test_e2e_automated 的
  HealthCheckEndpoint 为并发会话新增用例，与本改动无关）。

## 教训

相对路径 + if 守卫是双重的静默：路径本身就不对，守卫再把失败吞掉。
共享 helper 要按 `__FILE__` 定位，别信当前工作目录。


## Timeline

- time: 2026-12-17T08:35:20
  kind: decision
  summary: "Created this page: 证书信息测试静默跳过：if(parse==0) 改为显式断言"
  source: "2026-12-17 check_test_validity --strict 18>15"
  affects: [tls-cert-tests-silent-skip]

- time: 2026-12-17T08:35:34
  kind: decision
  summary: Rewrote compiled_truth to the new best understanding
  source: "2026-12-17 提交 tls cert 测试修复"
  affects: [tls-cert-tests-silent-skip]
