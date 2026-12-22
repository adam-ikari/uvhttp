---
id: v300-mechanism-audit
title: "v3.0.0 后机制有效性审计：开关双向生效、入口唯一、文档可执行"
category: decision
status: active
tags: [audit, cmake, packaging, api, docs]
created: "2026-10-28T14:54:26"
updated: "2026-12-23T04:35:28"
---

<!-- compiled_truth -->
# v3.0.0 后机制有效性审计

## 判据（用户要求「每一个机制都是有效而且极简的」）

- **有效**：开关必须**双向**生效（ON 有增量，OFF 真能关）；公共入口必须有真实
  执行路径；文档给出的接入方式必须能原样跑通。
- **极简**：一个能力只有一个入口；不被任何构建路径 include 的文件、没有调用方
  的脚本、与实现不符的文档示例，都算机制债务，删掉或修正，而不是留着「备用」。

审计范围：CMake option / 常量、公共头文件与导出符号、安装与 find_package /
pkg-config、Makefile 目标、scripts、构建产物、活跃文档示例。

## 已修的机制缺陷（2026-10-28）

### CMake 开关
- `ENABLE_HARDENING` / `ENABLE_STACK_PROTECTION` / `ENABLE_FORTIFY_SOURCE`
  此前只有一半有效：`-fstack-protector-strong` 与 `-Wl,-z,relro,-z,now` 被
  **无条件**写进 CMAKE_C_FLAGS/链接标志，选项块里又重复加一遍。结果 ON 无增量、
  OFF 关不掉。现在基础 flags 只保留编译警告，硬化标志全部由开关 gate；
  已用 ON/OFF 两次 configure 对比 flags.make 与 link.txt 验证。
- `CMAKE_BUILD_TYPE=Debug` 此前走 else 分支得到 `-O2 -DNDEBUG -g`（`make build`
  默认就是 Debug，等于假 Debug，assert 全失效）。现在 Debug 分支输出
  `-O0 -g` 且不定义 NDEBUG；Release 仍为 `-O2 -DNDEBUG`。
- 删除未声明且指向不存在目录的 `BUILD_INTEGRATION_TESTS` /
  `BUILD_PERFORMANCE_TESTS` 条件块（`test/integration`、`test/performance`
  已不存在）。
- `BUILD_TESTS` 描述去掉「integration」。

### 安装包与消费者路径
- **find_package 消费者必须链接 `uvhttp::uvhttp`**。裸 `uvhttp` 会被 CMake 当成
  `-luvhttp`，既不传播 INTERFACE include dirs，也不传播特性宏；导入目标本身
  一直是对的，错的是 `UVHTTP_LIBRARIES` 变量与 INSTALL_CMAKE 文档教了裸名。
  `cmake/uvhttp-config.in.cmake` 的 `UVHTTP_LIBRARIES` 已改为
  `uvhttp::uvhttp`，文档同步。已用临时前缀安装 + 最小消费者
  `find_package(uvhttp REQUIRED)` 编译运行验证（输出 `version=3.0.0 static=0
  ws=1 tls=1 lru=0`，与库编译配置一致）。
- pkg-config 的 `Libs.private` 已包含静态依赖链（libuv/xxhash/llhttp/
  mbedtls/miniz/pthread/m/dl），Cflags 带全部 ABI 宏。

### 删除的未接线/僵尸机制
- `cmake/UserOptions.cmake`：README 教用户复制成 `UserOptions.local.cmake` 并用
  `-DCMAKE_USER_CONFIG=ON`，但顶层 CMakeLists 从未 include 它；模板里还有
  不存在的 `BUILD_WITH_TLS`、只打印不应用的开关。文件与 README 段落一起删除。
- `test/CMakeLists.txt`：顶层从不 `add_subdirectory(test)`，单元测试由顶层
  GLOB 直接建目标，该文件是死文件（原内容还指向不存在的集成/性能目录）。
- `test/unit/test_static_api_new.c`：gtest 代码写成 `.c`，顶层 GLOB 只收
  `.cpp`，从未编译，且引用已删除的 `enable_etag`/`enable_last_modified`。
  其覆盖已被 `test_static_api_coverage.cpp` 重叠。
- `scripts/check_links.sh`：外部 URL 检查脚本，只打印 ✗ 不设失败退出码，无任何
  调用方；与有效的 `scripts/check-links.sh`（内部链接、失败退出 1）重名近似。
  删除旧脚本并修正 `scripts/README.md`。
- Makefile：`docs-preview` 调不存在的 `npm run dev` → `npm run docs:dev`；
  `bench` 提示不存在的 `test_performance_e2e` → `benchmark_unified`；
  `check-syntax` 用 c99 且缺 xxhash include 路径，修好后才能通过；
  `cmake-options` 补全现存开关。
- 公共代码里已在本轮更早删除：TLS stats API/struct、静态 `enable_etag` /
  `enable_last_modified` / `enable_sendfile` 与 cache 开关、WebSocket
  `send_buffer` 字段、`uvhttp_context_t.config_callback`。对应测试同步删除。

### 文档可执行性
- `ENGINEERING_STANDARDS.md`（EN/ZH）：`server->stats.*` 不存在 → 改为
  context 的 `active_connections` / `total_requests` / `total_connections`；
  `config->keep_alive_timeout` 不存在 → 删除并说明 Keep-Alive 自动管理；
  `xxhash64()` → `uvhttp_hash()`。
- `INSTALL_CMAKE.md`（EN/ZH）：find_package 后改用 `uvhttp::uvhttp`；删掉
  冗余的 include/宏手动设置；删除已不存在的「Feature Flags」手动
  `add_definitions` 示例（target 已 PUBLIC 传播）。
- `REQUEST_FILTER_API.md`（EN/ZH）：迁移表中的 `uvhttp_has_feature` 改为真实
  存在的 `uvhttp_is_feature_enabled`；CHANGELOG 与 v3.0.0 release notes 同步修正。
- `EMBEDDING_GUIDE.md`（EN/ZH）：FetchContent 示例 tag 从 v2.8.1 更新到 v3.0.0。
- 静态 `max_file_size=0` 现在表示「使用内置 1GB 默认值」，缓存与请求路径共用
  同一上限（`uvhttp_lru_cache_set_max_file_size`），并有测试锁定。

## 保留的取舍（有意不修）

- **静态 Cache-Control 的 max-age 用 `UVHTTP_CACHE_DEFAULT_TTL`**：它是可配置
  的编译期常量，且与 LRU 条目 TTL 共用一个值；没有独立的 HTTP 缓存头配置项，
  加一个只会扩大表面。语义耦合已在文档说明。
- **middleware STOP 不短路 handler 体**：见
  [[middleware-stop-does-not-short-circuit-handler]]，仍是已知行为。
- **pkg-config 的 prefix 在 configure 时固定**：`cmake --install --prefix`
  不会重写 .pc 中的 prefix。自定义前缀应在 configure 时传
  `CMAKE_INSTALL_PREFIX`。
- **约 87 个公共函数未被库内部调用**：这是对外 API 面（router、请求/响应、
  WebSocket 发送等），有测试覆盖，不是死代码；`uvhttp_custom_alloc*` 是
  allocator type 2 的扩展点，保留。
- `justfile` 仍存在但不再作为推荐入口（[[build-system-make-cmake]]）；内容未
  引用已删除选项。

## 验证证据

- Debug（static files ON）与 Release（默认配置）各 119/119 ctest 通过。
- ASan 构建 119/119 通过。
- VitePress `DEPLOY=pages npm run docs:build` 成功；`scripts/check-links.sh`
  报告所有内部链接有效。
- find_package 最小消费者编译并运行，特性查询与库配置一致。
- CMake 开关 ON/OFF 的 flags.make / link.txt 对比验证。
- doc-sync 门禁仅剩 `guide/introduction.md` 的时间戳差异，需随提交更新
  ZH 文件后由 CI 判定。


## Timeline

- time: 2026-10-28T14:54:26
  kind: decision
  summary: "Created this page: v3.0.0 后机制有效性审计：开关双向生效、入口唯一、文档可执行"
  source: "2026-10-28 用户要求：确保 uvhttp 的每一个机制都是有效而且极简的"
  affects: [v300-mechanism-audit]

- time: 2026-10-28T14:54:38
  kind: decision
  summary: "写入审计判据、已修机制缺陷清单、保留取舍与验证证据"
  source: "2026-10-28 机制审计（代码、CMake、打包、文档）"
  affects: [v300-mechanism-audit]

- time: 2026-12-19T03:57:16
  kind: reversal
  summary: "推翻「pkg-config prefix 固定」的保留决定：prefix 改为相对 pcfiledir（465e991），--install --prefix/DESTDIR/多架构 libdir 都可重定位；安装冒烟脚本的 pkg-config 分支直接使用 .pc 验证"
  source: 465e991
  affects: [v300-mechanism-audit, install-consumer-smoke]

- time: 2026-12-19T07:36:46
  kind: evidence
  summary: "BUILD_TESTS=OFF（嵌入者形态）进 PR build-matrix；本地库+86 个示例目标构建通过（87d6cb4）"
  source: 87d6cb4
  affects: [v300-mechanism-audit]

- time: 2026-12-19T09:07:29
  kind: evidence
  summary: "删除无调用方的 uvhttp_ws_trigger_* 三个静态包装（cfdc3e6）；TSAN 全量 153/153"
  source: cfdc3e6
  affects: [v300-mechanism-audit]

- time: 2026-12-19T13:15:28
  kind: evidence
  summary: "本地 release-gate 镜像脚本与 matrix 对齐（+async-stop/lto/dev-mode/mimalloc）；新增 CONFIG_FILTER；dev-mode 单跑 141/141 fast tests（98279ba）"
  source: 98279ba
  affects: [v300-mechanism-audit]

- time: 2026-12-19T13:32:09
  kind: decision
  summary: "verify-release-gate 改为从 workflow YAML 解析 matrix，消除第二份事实来源（62e0d1a）"
  source: 62e0d1a
  affects: [v300-mechanism-audit]

- time: 2026-12-19T13:46:04
  kind: evidence
  summary: "verify-release-gate 加严格性：解析数必须等于 matrix 条目数+1，CONFIG_FILTER 空匹配报错；坏副本 exit 2（3f176ef）"
  source: 3f176ef
  affects: [v300-mechanism-audit]

- time: 2026-12-19T14:38:10
  kind: decision
  summary: "新增文档测试数核对脚本并接入 release checklist；数字漂移不再靠人记（7c65e65）"
  source: 7c65e65
  affects: [v300-mechanism-audit]

- time: 2026-12-19T19:14:57
  kind: evidence
  summary: "ENABLE_FASTER_MATH 进 PR matrix；本地 Release 全量 144/144（8fcb21d）"
  source: 8fcb21d
  affects: [v300-mechanism-audit]

- time: 2026-12-19T19:44:22
  kind: evidence
  summary: "check-option-table.py 接入 PR：Option Coverage 表必须覆盖全部 21 个 option()；首次运行补了 5 个默认 ON 的选项（ed54bf9）"
  source: ed54bf9
  affects: [v300-mechanism-audit]

- time: 2026-12-19T23:17:29
  kind: decision
  summary: "选项表核对覆盖 workflow 的 -D 开关：非 option() 的变量必须进表或标准变量白名单（scripts/ci/check-option-table.py）；变异验证缺项与拼错均退出 1"
  source: "2026-12-19 巡检：选项表自动核对的后续"
  affects: [v300-mechanism-audit]

- time: 2026-12-20T00:26:37
  kind: decision
  summary: "WS 协议错误接线：process_data 失败的两个读路径都先调用用户 on_error（带 uvhttp_error_string），再发 1002 Close；e2e 用例在去掉调用后红，默认 143/143、ASan 154/154"
  source: 2f1c958
  affects: [v300-mechanism-audit]

- time: 2026-12-20T00:50:11
  kind: decision
  summary: "on_error 契约定案：error_code 传 RFC 6455 关闭码（协议错误 1002、内部错误 1011），error_msg 传 uvhttp_error_string；EN 指南的回调签名与 uvhttp_ws_handler_t 对齐（on_connect/on_message/on_close/on_error），ZH 同步补语义"
  source: 31edc53
  affects: [v300-mechanism-audit]

- time: 2026-12-20T01:05:28
  kind: decision
  summary: "二进制路由补真实请求测试：uvhttp_router_add_binary_route 此前只测返回值，binary_route_handler（router_cache 副本）覆盖 0；e2e 请求 /bin 断言 200、MIME 与含 NUL 的原始 body，lcov 显示 cache 版 handler FNDA 0→1"
  source: d02d8d1
  affects: [v300-mechanism-audit]

- time: 2026-12-20T01:32:28
  kind: decision
  summary: "uvhttp_tls_setup_ssl 补真实握手测试：复用 SNI 的 socketpair 夹具改走该 API，lcov 中 setup_ssl FNDA 0→1、mbedtls_net_send 0→6、mbedtls_net_recv 0→8"
  source: 1519d37
  affects: [v300-mechanism-audit]

- time: 2026-12-20T04:52:39
  kind: decision
  summary: "WS Close 帧校验：1 字节体与非法关闭码（1004/1005/1006/1015、未注册段）按协议错误处理，回 1002；此前被当正常关闭且会回显 1005/1006/1015（784e460）"
  source: 784e460
  affects: [v300-mechanism-audit]

- time: 2026-12-20T07:26:49
  kind: decision
  summary: "WS UTF-8 校验：TEXT 完整消息、分片重组完成时、Close reason 都必须合法 UTF-8（拒绝截断/overlong/surrogate/>U+10FFFF），否则返回新增的 UVHTTP_ERROR_INVALID_DATA；connection.c 映射为 1002/1007/1011 的 Close。三个变异负控分别只让对应用例变红；默认 143/143、ASan/UBSan 154/154、minimal 103/103（32bed4f）"
  source: 32bed4f
  affects: [v300-mechanism-audit]

- time: 2026-12-20T07:43:18
  kind: decision
  summary: "static 预压缩 .gz 变体的 Accept-Encoding 解析改为 RFC 9110 §12.5.3：token 大小写不敏感、q 值取最具体匹配（gzip > *）、q=0 拒绝；字段缺失仍按 identity（.gz 响应无 Content-Encoding）。真实 server 测试覆盖 gzip/GZIP/*/q=0/混合/br/无字段，换回 strstr 旧判断则用例红；默认 143/143、ASan/UBSan 154/154（c6e9604）"
  source: c6e9604
  affects: [v300-mechanism-audit]

- time: 2026-12-20T08:00:12
  kind: decision
  summary: "uvhttp_tls_verify_hostname 按 RFC 6125 重写：只认 dNSName SAN（长度定界、大小写不敏感），有 dNSName SAN 时不回退 CN，无 SAN 才用 CN；左端 *. 只匹配一个 label。四个合成证书用例各有独立变异负控；默认 143/143、ASan/UBSan 154/154（5521c0a）"
  source: 5521c0a
  affects: [v300-mechanism-audit]

- time: 2026-12-20T08:38:48
  kind: decision
  summary: "static 预压缩 .gz：sendfile 路径的 MIME 改按原始文件查并补 Content-Encoding: gzip；.gz 兄弟文件存在时两种变体都设 Vary: Accept-Encoding。100KB .gz 用例覆盖 sendfile，三个变异负控（去 Vary、去 CE、call site 传 NULL）；默认 143/143、ASan/UBSan 154/154（5713e27）"
  source: 5713e27
  affects: [v300-mechanism-audit]

- time: 2026-12-20T09:01:20
  kind: decision
  summary: "HTTP/1.1 必须恰好一个 Host（RFC 9112 §3.2）：on_message_complete 在用户代码前计数，缺失/重复回 400 并关连接；重复 Host 此前被正常派发 200。变异负控；默认 143/143、ASan/UBSan 154/154（4d603a8）"
  source: 4d603a8
  affects: [v300-mechanism-audit]

- time: 2026-12-20T09:15:41
  kind: decision
  summary: "CONNECT 在用户代码前直接回 501（keepalive=0）：它此前映射 UVHTTP_ANY 并命中 ANY 路由返回 200，而 2xx 对 CONNECT 表示隧道已建立（RFC 9110 §9.3.6），本库无隧道支持。变异负控；默认 143/143、ASan/UBSan 154/154（62a39dd）"
  source: 62a39dd
  affects: [v300-mechanism-audit]

- time: 2026-12-20T10:10:36
  kind: decision
  summary: "enable_crl_checking(0) 不再把 authmode 设为 VERIFY_NONE（那会静默关闭 mTLS）：改为只把 CRL 从 CA 链摘掉。真实 TLS server + curl 测试修复前红；默认 143/143、ASan/UBSan 154/154（485f70f）"
  source: 485f70f
  affects: [v300-mechanism-audit]

- time: 2026-12-20T10:10:36
  kind: evidence
  summary: "uvhttp_tls_context_set_ticket_key / rotate_ticket_key 是返回 UVHTTP_OK 的空实现（注释称 mbedTLS 内部管理）。按机制审计判据属「公共入口无真实执行路径」，待决定实现或删除；本轮未改"
  source: "2026-12-20 巡检"
  affects: [v300-mechanism-audit]

- time: 2026-12-20T10:31:46
  kind: decision
  summary: "压缩响应 e2e 有牙齿：原始字节断言 gzip magic、自行核对 trailer 的 CRC32/ISIZE（miniz mz_crc32）、curl --compressed 解码回原文。变异：改坏 CRC → trailer 断言红（curl 不报错，只靠 round-trip 抓不到）；破坏 deflate → round-trip 红。默认 143/143、ASan 154/154（9e53980）"
  source: 9e53980
  affects: [v300-mechanism-audit]

- time: 2026-12-20T10:49:33
  kind: decision
  summary: "ticket key 空实现的处置：set_ticket_key / rotate_ticket_key 改为返回 UVHTTP_ERROR_NOT_SUPPORTED（mbedTLS 自管 key，无法应用），与 enable_early_data 同一判据；set_ticket_lifetime 真实生效保持 OK。变异负控；默认 143/143、ASan/UBSan 154/154（3dcda82）"
  source: 3dcda82
  affects: [v300-mechanism-audit]

- time: 2026-12-20T11:24:35
  kind: decision
  summary: "enable_tls13 由设 MIN version 改为设 MAX version：enable=1 同时提供 1.2/1.3（旧实现会静默拒绝 1.2-only 客户端），enable=0 只提供 1.2（旧实现下 1.3 仍可用，开关单向）。真实 TLS server + curl 双向用例，恢复旧实现则两个都红；默认 143/143、ASan/UBSan 154/154（8f2254b）"
  source: 8f2254b
  affects: [v300-mechanism-audit]

- time: 2026-12-20T13:21:11
  kind: evidence
  summary: "get_client_ip 的 IPv4/IPv6 分支用真实 socket 钉住（/ip 路由回显；127.0.0.1→\"127.0.0.1\"、::1→\"::1\"）。AF_INET6 分支变异后只有 IPv6 用例红；默认 143/143、ASan/UBSan 154/154（e1bb9bf）"
  source: e1bb9bf
  affects: [v300-mechanism-audit]

- time: 2026-12-20T13:51:01
  kind: decision
  summary: "get_client_ip 在信任代理时改取 X-Forwarded-For 最右非空项：最左项是客户端可伪造的（代理逐个追加），会绕过基于 IP 的 allow/deny 与限流。三处旧断言改为最右项并新增伪造前缀用例；变异负控（首个非空项 break）；默认 143/143、ASan/UBSan 154/154（f7d0a04）"
  source: f7d0a04
  affects: [v300-mechanism-audit]

- time: 2026-12-20T14:16:48
  kind: decision
  summary: "Host 字段值也校验（RFC 9112 §3.2 要求缺失/重复/非法值都 400）：reg-name 字符集、可选数字端口、方括号 IPv6 字面量；evil.com/path、空值、example.com: 此前都被派发 200。变异负控；默认 143/143、ASan/UBSan 154/154（f4526cf）"
  source: f4526cf
  affects: [v300-mechanism-audit]

- time: 2026-12-20T14:38:21
  kind: decision
  summary: "asterisk-form 只对 OPTIONS 合法：GET * 此前 404，现在用户代码前回 400；OPTIONS * 的 200 不变。与 OptionsAsteriskGets200Not404 成对测试，变异负控；默认 143/143、ASan/UBSan 154/154（7cd6055）"
  source: 7cd6055
  affects: [v300-mechanism-audit]

- time: 2026-12-20T15:00:08
  kind: decision
  summary: "CRL 吊销正向行为有线级测试：测试 CA 签发吊销 client.crt 的 CRL（test/certs/ca.crl，generate_certs.sh 可重生），mTLS server 载入并开启校验后吊销证书握手失败；不载 CRL 时同一证书通过。变异（CRL 不挂 verify config）后红；默认 143/143、ASan/UBSan 154/154（c509c12）"
  source: c509c12
  affects: [v300-mechanism-audit]

- time: 2026-12-20T16:10:07
  kind: decision
  summary: "响应压缩尊重 Accept-Encoding：客户端 q=0 明确拒绝 gzip 时，即使 set_compress 也不压缩（字段缺失保持原行为）；uvhttp_accepts_content_coding 改为 validation.h 的共享 inline，response 的 padding 字段改名 accept_gzip（布局不变）。变异负控；默认 143/143、ASan/UBSan 154/154（9412922）"
  source: 9412922
  affects: [v300-mechanism-audit]

- time: 2026-12-20T16:58:37
  kind: decision
  summary: "压缩响应补 Vary: Accept-Encoding：压缩与 q=0 拒绝让表示随该头变化，缺 Vary 会让共享缓存把 gzip 发给不支持者；4 字节名字分派同时识别 Date/Vary。变异负控；默认 143/143、ASan/UBSan 154/154（66b0c82）"
  source: 66b0c82
  affects: [v300-mechanism-audit]

- time: 2026-12-20T19:03:03
  kind: decision
  summary: "Vary 合并：应用已设 Vary: Origin 时不能抑制自动的 Vary: Accept-Encoding；改为检查 Vary 值是否真的含该 token，没有则追加第二条 Vary。变异负控；默认 143/143、ASan/UBSan 154/154（b5eae7a）"
  source: b5eae7a
  affects: [v300-mechanism-audit]

- time: 2026-12-20T21:28:49
  kind: decision
  summary: "static 缓存命中也要声明 Vary: Accept-Encoding：命中分支提前返回，上一修复只覆盖未命中；命中路径若是 .gz 或存在 .gz 兄弟文件则补 Vary。用例断言第二次命中仍有 Vary，变异负控；默认 143/143、ASan/UBSan 154/154（2cb3790）"
  source: 2cb3790
  affects: [v300-mechanism-audit]

- time: 2026-12-20T21:56:20
  kind: decision
  summary: "enable_crl_checking(1) 不再 mbedtls_x509_crl_init：先 load_crl_file 再 enable 会把已解析 CRL 清零（泄漏 + 吊销检查静默失效而 authmode REQUIRED）。crl 在 calloc 时已归零。两种顺序各一用例，恢复 init 则先 load 的用例红而先 enable 的仍绿；默认 143/143、ASan/UBSan 154/154（d29dac2）"
  source: d29dac2
  affects: [v300-mechanism-audit]

- time: 2026-12-20T23:26:42
  kind: decision
  summary: "Host 值校验对任意 HTTP 版本生效（RFC 9112 §3.2 只把「缺失 Host」限定到 1.1）：HTTP/1.0 + Host: evil/path 此前被派发。1.0 非法值 400、1.0 无 Host 200 的用例，修复前红；默认 143/143、ASan/UBSan 154/154（b78bf3c）"
  source: b78bf3c
  affects: [v300-mechanism-audit]

- time: 2026-12-21T00:56:52
  kind: decision
  summary: "两处 WS 缺陷：①PONG 现在清除 heartbeat 的 ping_pending（此前只有数据消息更新 activity，空闲但健康的客户端会在 ping_timeout 后被关）；②process_data 扩容从零长缓冲起步（new_size*=2 永远 0 → 零初始化公开结构体死循环）。两个用例各有变异负控（后者变异后挂起，exit 124）；默认 143/143、ASan/UBSan 154/154（69dc5f9）"
  source: 69dc5f9
  affects: [v300-mechanism-audit]

- time: 2026-12-21T02:33:31
  kind: decision
  summary: "WS control 帧上限：build_frame 拒绝 payload>125 或 FIN=0，close reason 上限 125→123（2 字节码 + reason <=125）；否则长度字节变 126/127，对端会当扩展长度头解析。两个用例各有变异负控；默认 143/143、ASan/UBSan 154/154（2fcd300）"
  source: 2fcd300
  affects: [v300-mechanism-audit]

- time: 2026-12-21T03:29:50
  kind: decision
  summary: "发出的 Close 码也校验：1005/1006/1015 与未注册段不下线（收到时早就有校验），不合法则发空 Close；合法应用码（4000）原样。用例含 1006+reason 与 4000 对照，变异负控；默认 143/143、ASan/UBSan 154/154（9e8da38）"
  source: 9e8da38
  affects: [v300-mechanism-audit]

- time: 2026-12-21T05:20:03
  kind: decision
  summary: "HEAD 回退到 GET 路由（RFC 9110 §9.1）：公共入口先精确匹配，HEAD 未命中再用 GET 重试；array/trie/router-cache 三处实现同一行为，显式 HEAD 路由优先。变异负控分别关掉两个实现的回退都红；默认 143/143、ASan/UBSan 154/154（ed78a7b）"
  source: ed78a7b
  affects: [v300-mechanism-audit]

- time: 2026-12-21T08:19:12
  kind: decision
  summary: "WS build_frame 拒绝 payload=NULL 且 len>0：帧头声明长度却不拷载荷，对端会一直等（send_frame 会发出截断帧）；空 control 帧仍合法。变异负控；默认 143/143、ASan/UBSan 154/154（867f029）"
  source: 867f029
  affects: [v300-mechanism-audit]

- time: 2026-12-21T09:44:01
  kind: decision
  summary: "双栈监听（\"::\"）下的 IPv4 对端按 IPv4 报告：IN6_IS_ADDR_V4MAPPED 时用 inet_ntop 输出 127.0.0.1 而不是 ::ffff:127.0.0.1，避免同一客户端在按 IP 的策略里出现两个地址。变异负控；默认 143/143、ASan/UBSan 154/154（a54a551）"
  source: a54a551
  affects: [v300-mechanism-audit]

- time: 2026-12-21T10:42:17
  kind: decision
  summary: "代理头条目必须是 IP 字面量：XFF 最右项或 X-Real-IP 非 IPv4/IPv6 时忽略代理头、退回对端地址（此前垃圾串会成为 client IP）。旧的超长截断用例改为「非地址被忽略 + 最长 IPv6 原样」。变异负控；默认 143/143、ASan/UBSan 154/154（9ddafe3）"
  source: 9ddafe3
  affects: [v300-mechanism-audit]

- time: 2026-12-21T16:19:07
  kind: decision
  summary: "actionlint 1.7.12 验证全部 10 个 workflow（HEAD 与 origin/main）: 自身检查全 PASS；唯一错误是未被引用的 reusable/test.yml 的 （GitHub 表达式没有算术运算符），已改为显式 job_timeout_minutes 输入。语法排除，startup_failure 指向账号级 billing/标记（3bd32db）"
  source: 3bd32db
  affects: [v300-mechanism-audit]

- time: 2026-12-21T16:19:45
  kind: evidence
  summary: "更正上一条：被 shell 吞掉的表达式是 `inputs.timeout / 60`（timeout-minutes 的计算）；现已改为显式 job_timeout_minutes 输入（3bd32db）"
  source: 3bd32db
  affects: [v300-mechanism-audit]

- time: 2026-12-23T03:51:46
  kind: decision
  summary: "WS 握手在 switch_to_websocket 失败后不再继续：内部 impl 返回 0/-1（公开 void 签名不变），失败立即返回 IO_ERROR；此前会读 conn->server、把正在关闭的连接注册进 manager 并返回 OK（clang 分析标 UAF）。mock 强制 read_start 失败的用例 + 变异负控；默认 143/143、ASan 154/154（2ed0526，PR #561 merge 7333045）"
  source: 2ed0526
  affects: [v300-mechanism-audit]

- time: 2026-12-23T04:35:28
  kind: evidence
  summary: "静态分析收官：GCC -fanalyzer 对 src/ 22 文件只有 5 条误报（2 leak 指针已存入容器、3 null-deref 受长度守卫）；clang --analyze 找到 1 个真缺陷（WS 切换失败后继续使用 conn，已修 2ed0526）与 1 条不可复现的 router 零容量告警（公开 API 下容量恒为 100，实测无溢出）。默认 143/143、ASan 154/154（27c1978）"
  source: 27c1978
  affects: [v300-mechanism-audit]
