# Project Memory: AI Terminal Client (`ai`)

## Project Context
Building a dependency-free, high-performance C++17 CLI client for cloud LLMs (Google Gemini, OpenAI, Anthropic, Ollama, Groq, DeepSeek).

## Milestones & Accomplishments
- **2026-08-21**:
  - Implemented complete C++17 architecture with zero external third-party package dependencies (standard C++ STL + system `libcurl`).
  - Built custom RFC-8259 JSON parser and serializer in `include/ai/json.hpp`, `src/json_dump.cpp`, `src/json_parse.cpp`.
  - Implemented secure API key and configuration management with `0600` file permissions in `include/ai/config.hpp` and `src/config.cpp`.
  - Added self-contained hardware/user-bound key derivation and stream encryption (`enc:v1:...`) in `include/ai/crypto.hpp`, `src/crypto.cpp`, `src/crypto_cipher.cpp` to store all keys encrypted on disk with transparent in-memory decryption.
  - Added persistent system prompt and temperature configuration in `~/.config/ai/config.json`.
  - Added bare-flag inspection & direct setting for:
    - `-p` / `--provider`: bare flag lists providers; sets default provider with `--set provider <name>`.
    - `-m` / `--model`: bare flag lists models; sets default model with `--set model <name> [provider]`.
    - `-s` / `--system`: bare flag (`ai -s`) displays current system prompt; `ai -s "<prompt>"` without query saves default system prompt; `ai -s "<prompt>" "query"` applies one-off prompt.
    - `-t` / `--temperature`: bare flag (`ai -t`) displays current temperature; `ai -t <val>` without query saves default temperature; `ai -t <val> "query"` applies one-off temperature.
  - Updated default Gemini model fallback to `gemini-3.6-flash`.
  - Created automated test suite (`run_tests`) with 31/31 unit tests passing across crypto, JSON, config, sessions, providers, and CLI parsing.
  - Verified 100% compliance with modular architecture rules (all source files under 150 lines).
  - Created comprehensive `README.md` documenting installation, configuration, single queries, stdin piping, REPL interactive commands, bare flag discovery, system prompt / temperature persistence, and flag reference.
  - Added `.gitignore` to prevent tracking compiled binaries (`ai`, `run_tests`) and intermediate object files (`*.o`).
  - Created remote GitHub repository and pushed `master` branch via `gh repo create`.
- **2026-08-22**:
  - Implemented token usage and cache tracking (`-u`, `--usage`) across Google Gemini (`usageMetadata`), OpenAI (`usage`), and Anthropic Claude (`message_start` / `message_delta` usage tokens and cache reads).
  - Implemented REPL `/usage [on|off]` toggle and total session token counters.
  - Implemented account quota, remaining credits, and balance checking (`-q`, `--quota`, `--balance`, `/quota`):
    - DeepSeek live `/user/balance` API parsing `total_balance`, `granted_balance`, `topped_up_balance`, and `currency`.
    - OpenRouter live `/api/v1/credits` API calculating remaining credits from total credits and total usage.
    - Rate limit verification, API key authentication, and direct console URLs for Google AI Studio, Anthropic Claude, OpenAI, Groq, and Ollama local runner.
    - Multi-provider inspection (`ai -q all`).
  - Improved multi-OS build script (`build.sh`) and `Makefile` with unprivileged fallback installation to `~/.local/bin/ai` for Codespace/Termux environments.
   - Expanded unit test suite to 39/39 passing tests.
- **2026-11-27 (improvement pass)**:
   - Replaced `enc:v1` obfuscation with `enc:v2`: PBKDF2-HMAC-SHA256 (20k iterations, random salt/nonce), HMAC keystream, encrypt-then-MAC with constant-time verification; v1 records still decrypt and are upgraded on save.
   - Moved Gemini keys from URL query strings to `x-goog-api-key` headers; disabled redirects; added secret redaction; secure `0600` `O_NOFOLLOW` writes.
   - Made JSON parsing strict (full consumption, surrogate pairs, depth/duplicate-key/number validation), CLI strict (unknown flags, `--`, bounded temperature), and fixed 20+ correctness bugs (SSE final line, REPL `/models`, failed-turn history, `-q all` encrypted keys, usage state).
   - Added `--file`, `--session` persistence (`/save`, `/load`), `--timeout`, shell completions, custom endpoints for Gemini/Anthropic, non-zero exit codes.
   - Default Gemini model changed to `gemini-flash-lite-latest` after live testing showed older model IDs being throttled/retired.
   - Expanded test suite to 59/59 passing with known-answer crypto vectors and security regression tests; verified live streaming, usage, file input, quota and session resume.
- **2026-11-27 (second pass)**:
   - Added image attachments (`--image`, `/image`) with inline base64 payloads for Gemini, OpenAI and Anthropic; added `--json`, `--dry-run`, `--out`, `--max-tokens` and `--doctor`.
   - Efficiency: cached decrypted keys (one KDF per process), single-pass SSE line consumption, user/assistant-pair history trimming (`max_history`, default 50).
   - Usability: HTTP status hints, REPL `/sessions`, `/rename`, `/delete`, `/json`, `/max-history`, Ctrl-C handling, full header redaction (fixed a dry-run key leak found during live testing).
   - Expanded test suite to 67/67; live-verified all new flags and REPL commands.
- **2026-11-27 (duplicate-output fix & concise tuning)**:
   - Streaming responses were printed twice in single-query mode: tokens streamed live, then `emit_output` printed the collected text again. Now the collected text is only written to a file (or a bare newline is printed) when streaming to a terminal.
   - Added `--concise` one-off mode: short-answer system prompt + temperature 0.2 + 512-token cap; explicit `-s`, `-t` and `--max-tokens` still win.
   - Persisted concise defaults in `~/.config/ai/config.json` (system prompt, temp 0.2, max_tokens 512); live answers are now short and single-copy.
   - Added regression tests for single-copy streaming output and `--concise`; 69/69 passing.



