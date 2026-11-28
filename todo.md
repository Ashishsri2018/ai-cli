# Todo: `ai` CLI

## Completed
- [x] Project structure, docs, Makefile/build script
- [x] JSON parser/serializer, utilities, config & key management
- [x] HTTP client with SSE streaming, provider abstraction and 7 providers
- [x] CLI parsing, REPL, query runner, main dispatch, 39 initial unit tests
- [x] Dynamic model discovery, bare flags, system prompt/temperature persistence
- [x] Token usage & cache metrics, quota/balance checks, `-q all`
- [x] Build/install support for unprivileged environments
- [x] **Security hardening**: `enc:v2` authenticated key storage (PBKDF2 + HMAC + random salt/nonce), v1 migration, strict base64, header-based API keys, redirect disabling, secret redaction, 0600 `O_NOFOLLOW` writes
- [x] **Correctness**: strict JSON grammar (surrogates, depth limit, trailing input), strict CLI validation with `--`, temperature bounds, failed-turn history rollback, `/models` command fix, decrypted `-q all`, exit codes on failure, SSE final-line flush, usage state reset, model defaults that work with the live API
- [x] **Features**: `--file` attachment, named resumable sessions (`--session`, `/save`, `/load`), `--timeout`, shell completions, `--set/--del endpoint`, custom endpoints for Gemini/Anthropic
- [x] **Efficiency**: curl handle reuse, bounded SSE/stdin/file buffers, header dependency tracking in Makefile, single-directory install in `build.sh`
- [x] Regression test suite expanded to 59 tests (known crypto vectors, tamper detection, header enforcement, redaction, session persistence, CLI errors)
- [x] Live verification with Gemini API (streaming, no-stream + usage, file input, quota, REPL sessions)

## Second improvement pass (2026-11-27)
- [x] Efficiency: decrypted-key cache, single-pass SSE consumption, bounded/trimmable chat history, curl handle reuse
- [x] Features: `--image` (vision attachments for Gemini/OpenAI/Anthropic), `--json`, `--dry-run`, `--out`, `--max-tokens`, `--doctor`, session commands (`/sessions`, `/rename`, `/delete`, `/json`, `/max-history`)
- [x] Usability: friendly HTTP error hints, redacted dry-run output, Ctrl-C handling in REPL, expanded completions/help
- [x] Tests expanded to 67/67 passing; live-verified dry-run redaction, JSON, file output, image input, doctor and REPL commands
- [x] Fixed duplicated streaming output (live tokens were printed again by `emit_output`); added `--concise` one-off mode and persisted concise defaults (temp 0.2, 512 tokens, short system prompt); 69/69 tests passing

## Future ideas
- [ ] Optional OS keyring backend (libsecret/Keychain/DPAPI) behind a build flag
- [ ] Configurable temperature ceilings per provider
- [ ] Prompt templates and variable substitution
