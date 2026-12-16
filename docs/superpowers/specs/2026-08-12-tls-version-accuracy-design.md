# TLS version statement correction (minimal fix, scope phrasing) design

## Background

Verification result (2026-08-12, reproducible): with the default server configuration, both TLS 1.3 and TLS 1.2 handshakes succeed (measured with openssl s_client + curl), and TLS 1.1 is correctly rejected (no protocols available). In mbedtls 3.6.5 the default minimum is TLS 1.2 (`MBEDTLS_SSL_MINOR_VERSION_3`) and the maximum is TLS 1.3 (`MBEDTLS_SSL_MINOR_VERSION_4`); mbedtls 3.x removed TLS 1.0/1.1 support entirely, and there is no `MBEDTLS_SSL_MINOR_VERSION_1` constant.

The runtime already supports TLS 1.2/1.3, but these statements are inaccurate and must be corrected:

- `src/uvhttp_version.c:183` hard-codes `info->tls_version = "TLS 1.3"`, which does not reflect the 1.2-1.3 range
- README, index, introduction, SECURITY and ROADMAP present "TLS 1.3" as the only selling point in several places

## Scope

No API changes, no new public interface, no change to the mbedtls configuration logic. Only 1 code string and 6 EN/ZH doc pairs.

## Change list

### Code (1 line)

`src/uvhttp_version.c:183`:

```c
info->tls_version = "TLS 1.2 - 1.3";
```

Field semantics: static configuration info returned by `uvhttp_get_config_info()`, describing the protocol range the library supports (not the version of the current connection). The tests (`test/unit/test_version_full_coverage.cpp:447-448,596-597`) only assert non-emptiness, so changing the string breaks nothing.

Format convention: API strings use `TLS 1.2 - 1.3` (spaced dash, readability first), docs use `TLS 1.2/1.3` (slash, compact). Keeping both formats is intentional; they are not unified into one literal.

### Docs (5 EN pages + their ZH website counterparts)

| File | Current | Change to |
|---|---|---|
| `README.md:69` / `README_CN.md:67` | TLS 1.3 Support | TLS 1.2/1.3 Support |
| `docs/index.md:31` / `docs/zh/index.md:31` | TLS 1.3 | TLS 1.2/1.3 |
| `docs/guide/introduction.md:143` / `docs/zh/guide/introduction.md:137` | TLS 1.3 Support: via mbedtls | TLS 1.2/1.3 Support: via mbedtls |
| `docs/guide/SECURITY.md:263` / `docs/zh/guide/SECURITY.md:263` | EN: TLS 1.3 enabled by default / ZH: (website page) | EN: TLS 1.2/1.3 both enabled by default, TLS 1.3 as maximum / ZH: (website page) |
| `docs/guide/ROADMAP.md:14` / `docs/zh/guide/ROADMAP.md:14` | TLS 1.3 via mbedtls | TLS 1.2/1.3 via mbedtls |

### Not changed (historical or already accurate)

- `docs/releases/2.3.0.md`, `docs/guide/CHANGELOG.md` (historical records)
- `docs/guide/FAQ.md` Q18, the sample code at `docs/guide/SECURITY.md:168` (`enable_tls13` API usage, accurate)
- `docs/spec/tls-api.md` (already describes the enable/disable semantics accurately, and spec/ is excluded by check-doc-sync)
- `docs/dev/CI_CD_DESIGN.md` (benchmark scenario description)
- `docs/zh/dev/ROADMAP.md`, `docs/zh/dev/SECURITY.md` (dev/ is excluded, already accurate)
- `docs/guide/SECURITY.md:3` / `zh:3` frontmatter description (a feature summary, not a wrong statement)

## Verification

1. `make test` -- 101/101 still pass
2. `make check-syntax` -- passes
3. `bash scripts/check-doc-sync.sh --check` -- no outdated pairs
4. After rebuilding, run `examples/07_performance/test_version_api` (which calls `uvhttp_print_build_info()`) and confirm the output `Version: TLS 1.2 - 1.3`
5. `make verify-memory-safety` -- ASan/UBSan clean

## Delivery

Branch `fix/tls-version-accuracy`, PR against `main`, delete the branch after merge. Do not commit the dirty `deps/llhttp` submodule state.

Key constraint: `check-doc-sync.sh` gates on commit timestamps (ZH must not be older than EN). **Each EN/ZH pair must land in the same commit** (all 10 doc files in one commit), or ZH is judged outdated and `--check` fails.
