# Architecture: `ai` (C++17 terminal LLM client)

## Overview
`ai` is a single-binary CLI that speaks to multiple cloud LLM REST APIs using only C++17 and `libcurl`. It supports one-shot queries, piped stdin, file attachments, and interactive multi-turn sessions with encrypted-on-disk configuration.

## Data flow

```
argv ──► CliParser ──► CliArgs ──► main dispatch
                                      │
      ┌───────────────────────────────┼────────────────────────────────┐
      ▼                               ▼                                ▼
QueryRunner               ReplSession (+ ChatSession)        Config commands / Model listing / Quota
      │                               │                                │
      └──────────► ProviderFactory ◄───┘                                │
                         │                                             │
        ┌────────────────┼────────────────────┐                        │
        ▼                ▼                    ▼                        │
GoogleGemini       OpenAI-compatible     Anthropic            ConfigManager
(x-goog-api-key)   (Bearer / custom)     (x-api-key)               │
        │                │                    │                  crypto (v2 AE-ish)
        └────────────────┼────────────────────┘                        │
                         ▼                                             ▼
                  CurlHttpClient ──► HTTP(S), SSE ──► JSON parse ──► terminal output
```

## Modules

| Module | Responsibility |
| --- | --- |
| `cli.*` | Strict flag parsing, `--` separator, validation, error messages, mode resolution |
| `config.*` | `~/.config/ai/config.json`, 0600 writes, key encryption upgrade, env fallbacks |
| `crypto.*` | SHA-256, HMAC-SHA256, PBKDF2, Base64, `enc:v2` authenticated encryption, v1 compatibility |
| `json.*` | Strict RFC-8259 parser (surrogates, depth limit, full consumption) and serializer |
| `utils.*` | Paths, redaction, SSE line splitting, bounded/atomic-ish secure file IO |
| `http_client.*` | Curl handle reuse, TLS verification, no redirects, low-speed detection, SSE callback |
| `provider*.hpp/cpp` | Provider payloads, response/SSE decoding, usage, model listing, quota |
| `session.*` | Multi-turn message history with JSON persistence (`/save`, `/load`, `--session`) |
| `repl.*` | Commands, multiline input, per-turn/session usage, file attachment, history rollback on errors |
| `query_runner.*` | Single query, file/stdin attachment, exit status, config commands, quota/model commands |
| `terminal.*` | Colors, help, usage/quota formatting, shell completion scripts |

## Security decisions

1. API keys are sent in headers (`x-goog-api-key`, `Authorization: Bearer`, `x-api-key`), never in URLs.
2. Redirects are disabled for all requests; error text is redacted before display.
3. Stored keys use PBKDF2-HMAC-SHA256 (20k iterations, random 16-byte salt) + HMAC keystream + encrypt-then-MAC tag with constant-time verification. Records are self-contained and replay-safe across machines without the derived key.
4. Config and session files are written `0600` via `O_NOFOLLOW` to avoid symlink attacks; stdin/file attachments are size-capped.
5. JSON and CLI input are strictly validated; unbounded nesting and unknown options are rejected.

## Known limitation
Machine-bound storage protects against casual offline reading but not against a same-user local attacker; use a secret manager via environment variables for stronger isolation.
