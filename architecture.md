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
        │                │                    │                  crypto (v3 AE-ish)
        └────────────────┼────────────────────┘                        │
                         ▼                                             ▼
                  CurlHttpClient ──► HTTP(S), SSE ──► JSON parse ──► terminal output
```

## Modules

| Module | Responsibility |
| --- | --- |
| `cli.*` | Strict flag parsing, `--` separator, validation, error messages, mode resolution |
| `config.*` | `~/.config/ai/config.json`, 0600 writes, key encryption upgrade, env fallbacks, in-process decrypted-key cache, limits (`max_tokens`, `max_history`) |
| `crypto.*` | SHA-256, HMAC-SHA256, PBKDF2/HKDF, Base64, `enc:v3` authenticated encryption, v1/v2 compatibility |
| `json.*` | Strict RFC-8259 parser (surrogates, depth limit, full consumption) and serializer |
| `utils.*` | Paths, redaction (headers + URL params), single-pass SSE line consumption, image loading/base64, HTTP hints, bounded secure file IO |
| `http_client.*` | Curl handle reuse, TLS verification, no redirects, low-speed detection, SSE callback |
| `provider*.hpp/cpp` | Provider payloads, response/SSE decoding, usage, model listing, quota |
| `session.*` | Multi-turn message history with attachments, bounded trimming, JSON persistence (`/save`, `/load`, `--session`) |
| `repl.*` | Commands (sessions, images, JSON, limits), multiline input, per-turn/session usage, history rollback on errors, Ctrl-C handling |
| `query_runner.*` | Single query, file/image/stdin attachment, JSON/dry-run/out modes, exit status, config/quota/model/doctor commands |
| `terminal.*` | Colors, help, usage/quota formatting, shell completion scripts |

## Security decisions

1. API keys are sent in headers (`x-goog-api-key`, `Authorization: Bearer`, `x-api-key`), never in URLs.
2. Redirects are disabled for all requests; error text is redacted before display.
3. Stored keys use HKDF-SHA256 (random 16-byte salt) + HMAC keystream + encrypt-then-MAC tag with constant-time verification. Legacy v2 records still use PBKDF2-HMAC-SHA256 (20k iterations) and are upgraded on save. Records are self-contained and replay-safe across machines without the derived key.
4. Config and session files are written `0600` via `O_NOFOLLOW` to avoid symlink attacks; stdin/file attachments are size-capped.
5. JSON and CLI input are strictly validated; unbounded nesting and unknown options are rejected.
6. `--dry-run` output redacts every supported auth header scheme (`x-goog-api-key`, `x-api-key`, `Authorization: Bearer`, `api_key=`, `token=`), so request inspection cannot leak keys.
7. Conversation history is trimmed in user/assistant pairs after each turn; attachments are serialized with sessions but size-capped.

## Known limitation
Machine-bound storage protects against casual offline reading but not against a same-user local attacker; use a secret manager via environment variables for stronger isolation.
