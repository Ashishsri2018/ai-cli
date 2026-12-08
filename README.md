# `ai` — Dependency-Free C++17 Cloud LLM Terminal Client

A lightweight, ultra-fast CLI for talking to cloud LLMs from the terminal. Single queries, shell pipelines, and multi-turn chat across providers, with token streaming, encrypted-on-disk keys, and no runtime dependencies beyond `libcurl`.

---

## Features

- **Zero third-party C++ libraries**: C++17 + system `libcurl`; built-in RFC-8259 JSON parser/serializer, SHA-256/HMAC/PBKDF2/HKDF and Base64.
- **Encrypted key storage**: keys are stored as `enc:v3:...` using HKDF-SHA256 with a random per-record salt, an authenticated encrypt-then-MAC stream cipher, and strict base64 validation. Legacy `enc:v2:` and `enc:v1:` records are read and upgraded automatically. File mode is `0600`. Environment variables are supported and take over when a stored key is unusable.
  - Note: without an OS keyring this is *at-rest obfuscation bound to the machine*, not protection against a local attacker with your user privileges. For high-value keys prefer environment variables injected by a secret manager.
- **Secrets never leak into URLs or logs**: Gemini keys go in the `x-goog-api-key` header; auth headers and key material are redacted from errors; redirects are disabled so credentials cannot be forwarded to another host.
- **Strict, safe parsing**: full-input JSON validation, surrogate-pair decoding, depth limits, strict CLI flag validation with `--` support, bounded stdin/file input.
- **Multi-provider**: Google Gemini, OpenAI, Anthropic Claude, Groq, DeepSeek, OpenRouter, Ollama, and any OpenAI-compatible endpoint. Custom providers can be declared in `config.json` with per-model request options.
- **Bare flag inspection**: `ai -p`, `ai -m`, `ai -s`, `ai -t`, `ai -q`.
- **Token usage** (`-u`): prompt/completion/cached/total counts in single queries and REPL (`/usage [on|off]`).
- **Quota & balance** (`-q`, `--balance`): live DeepSeek balance, OpenRouter credits, key verification for Gemini/OpenAI/Anthropic/Groq, `ai -q all`.
- **REPL extras**: `/new [name]` starts a fresh chat (saving the current named session first), `/models`, `/model`, `/provider`, `/system [prompt]` (`/system` shows it, `/system ""` clears it), `/file`, `/image`, `/json`, `/usage`, `/quota`, `/save`, `/load`, `/sessions`, `/rename`, `/delete`, `/max-history`, `/history`, `/clear`, `/help`. Prefix a message with `//` to send text beginning with `/`; arrow keys, Home/End, Delete and Ctrl/Alt word movement edit the current line, PageUp/PageDown no longer insert escape sequences, and bracketed paste is supported. Loaded sessions show a preview of their first and latest messages, and user input is framed by green horizontal rules.
- **Named sessions**: `ai --session work` resumes automatically; sessions are stored `0600` in `~/.config/ai/sessions/`. History is bounded (default 50 messages) to keep long chats fast.
- **File & image input**: `--file`/`/file` attaches a size-limited text file; `--image`/`/image` attaches PNG/JPEG/GIF/WebP images (repeatable) with inline base64 for Gemini, OpenAI and Anthropic.
- **Markdown-aware terminal output**: replies render headings, emphasis, lists, quotes, links and code blocks with ANSI styling when stdout is a TTY; single-query replies are framed by green horizontal rules. Raw Markdown is preserved for pipes, `--json`, `--out`, `--raw`, and session history.
- **JSON & scripting**: `--json` emits raw JSON (non-streaming) or a `{text, usage}` object (streaming); `--out file` writes responses to disk; `--dry-run` prints the fully redacted request without sending it.
- **Health check**: `ai --doctor` validates config, permissions, provider, key and model locally.
- **Efficiency**: decrypted API keys are cached per process (no repeated KDF), SSE buffers are consumed in a single pass, and curl handles are reused.
- **Shell completions**: `ai --completion bash|zsh|fish`.
- **Concise mode**: `--concise` applies a short-answer system prompt, temperature `0.2` and a 512-token cap for one query; the same values can be persisted with `--set system/temp/max-tokens`.
- **Script-friendly**: `--raw` disables Markdown and ANSI colors; `--no-color` keeps Markdown layout without colors; `--no-stream`, `--timeout`, `--max-tokens`, friendly HTTP hints, and correct non-zero exit codes on failures.

---

## Build & Install

### Prebuilt binaries

Every `v*` release includes small, dynamically linked Linux and Android/Termux binaries. Dependencies are not bundled; install `libcurl` first:

| Asset | Platform |
| --- | --- |
| `ai-linux-x86_64` | Linux x86-64 (`libcurl4` / `libcurl`) |
| `ai-linux-aarch64` | Linux ARM64 (`libcurl4` / `libcurl`) |
| `ai-android-aarch64` | Android/Termux ARM64 (`pkg install libcurl`) |

```bash
# Linux: pick the asset for your architecture
sudo apt install libcurl4        # Debian/Ubuntu; use dnf/pacman on other distros
curl -fL -o ai https://github.com/Ashishsri2018/ai-cli/releases/latest/download/ai-linux-x86_64
chmod +x ai
./ai --version
```

Termux on Android:

```bash
pkg install curl libcurl
curl -fL -o "$PREFIX/bin/ai" https://github.com/Ashishsri2018/ai-cli/releases/latest/download/ai-android-aarch64
chmod +x "$PREFIX/bin/ai"
ai --version
```

Checksums for all assets are in `SHA256SUMS` on the release page.

### Build from source

```bash
./build.sh                 # detect deps, build, run tests, install once to a writable bin dir
# or
make -j4 && make test && make install
```

Debian/Ubuntu: `sudo apt install g++ make libcurl4-openssl-dev`.
macOS: `xcode-select --install && brew install curl`.
Termux: `pkg install clang make libcurl`.

`build.sh` uses `pkg-config`/`curl-config` when available so custom libcurl prefixes work. Set `FORCE=1 ./build.sh` to overwrite an existing `ai` binary.

---

## Quick Reference

```bash
# Single query (default provider/model)
ai "What is the capital of France?"

# Choose provider/model, one-off system prompt and temperature
ai -p google -m gemini-flash-lite-latest -s "Be terse." -t 0.2 "Explain eBPF"

# Pipe a file or command output
cat main.cpp | ai "Review this code"
git diff | ai "Write a commit message"

# Attach a file explicitly (max 256 KiB, text only)
ai --file notes.txt "Summarize this"

# Short, focused answer (one-off concise mode)
ai --concise "Explain gravity"

# Usage stats, no streaming, fixed timeout and token cap
ai -u --no-stream --timeout 30 --max-tokens 500 "Explain gravity"

# Attach an image (vision models); repeat --image for multiple images
ai --image photo.png "Describe this photo"

# Script-friendly JSON, save to a file, or inspect the request first
ai --json --no-stream "Answer with JSON" 
ai --out answer.txt "Explain gravity"
ai --dry-run -m gpt-4o "test prompt"

# Check local configuration health
ai --doctor

# Interactive chat with a resumable session
ai --session work
ai --session work -p openai -m gpt-4o-mini
```

### Inspection flags

```bash
ai -p                      # list providers, highlight default
ai -m                      # list live models for default provider
ai -p openai -m            # list OpenAI models
ai -s                      # show default system prompt
ai -s "Omit filler."       # persist a new default system prompt
ai -t                      # show temperature
ai -t 0.3                  # persist a new temperature (0..2)
ai --ua                    # show HTTP User-Agent
ai --ua "MyAgent/2.0"      # persist a custom User-Agent (empty resets to default)
ai -q                      # quota/balance for default provider
ai -q all                  # check every provider with a configured key
```

### Configuration

```bash
ai --set api "AIza..." google
ai --set api "sk-proj-..." openai
ai --set model gemini-flash-lite-latest google
ai --set provider google
ai --set system "Be concise and clear."
ai --set temp 0.5
ai --set max-tokens 2048
ai --set max-history 40
ai --set endpoint "http://localhost:11434/v1" ollama
ai --ua "MyAgent/2.0"      # User-Agent stored as "user_agent" in config.json

# Persist concise defaults (short-answer system prompt, low temperature, small cap)
ai --set system "Answer concisely and directly. No greetings, filler, or restating the question."
ai --set temp 0.2
ai --set max-tokens 512

ai --list                  # keys are never printed
ai --del api openai
ai --del system
ai --del endpoint ollama
```

Environment fallbacks: `GEMINI_API_KEY`, `GOOGLE_API_KEY`, `OPENAI_API_KEY`, `ANTHROPIC_API_KEY`, `GROQ_API_KEY`, `DEEPSEEK_API_KEY`.

### Custom providers

Any OpenAI-compatible endpoint can be added directly to `~/.config/ai/config.json` under `provider`. The first model listed becomes the provider's default; model-level `options` are merged into the request body.

```json
{
  "provider": {
    "koda": {
      "npm": "@ai-sdk/openai-compatible",
      "options": {
        "baseURL": "https://api.kado.so/v1"
      },
      "models": {
        "koda_deepseek": {
          "limit": {
            "context": 131072,
            "input": 64000,
            "output": 32768
          },
          "options": {
            "safety_identifier": "..."
          }
        }
      }
    }
  }
}
```

Model `limit.context` and `limit.input` bound the prompt/history (estimated at roughly four bytes per token; older turns are dropped first), while `limit.output` becomes the default output-token cap. An explicit `--max-tokens` still takes precedence, and is clamped to the model's output limit.

Then select it like any built-in:

```bash
ai --set api <key> koda     # encrypt and store the key
ai -p koda -m koda_deepseek "hello"
ai --set provider koda
```

Keys are resolved from the encrypted store first, then `options.apiKey` (supports `{env:VAR}`), then `KODA_API_KEY` (the provider name uppercased with `_API_KEY`). Custom providers may also be keyless. `options.headers` adds extra request headers. `ai -p`, `ai -m`, `ai --list` and `ai --doctor` include custom providers.

### Shell completion

```bash
ai --completion bash > ~/.local/share/bash-completion/completions/ai
ai --completion zsh  > ~/.zfunc/_ai
ai --completion fish > ~/.config/fish/completions/ai.fish
```

---

## All Flags

| Flag | Short | Description |
| --- | --- | --- |
| `--provider [name]` | `-p` | Select provider or list providers |
| `--model [name]` | `-m` | Select model or list remote models |
| `--models [provider]` | | Fetch remote model list |
| `--system [prompt]` | `-s` | Show or persist system prompt |
| `--temperature [val]` | `-t` | Show or persist temperature (0..2) |
| `--ua [string]` | | Show or persist HTTP User-Agent |
| `--usage` | `-u` | Show token usage |
| `--quota [provider]` | `-q` | Quota / balance (`all` for every key) |
| `--balance [provider]` | | Alias for `--quota` |
| `--chat` | `-c` | Force interactive chat |
| `--no-stream` | | Disable streaming |
| `--file <path>` | | Attach a text file |
| `--image <path>` | | Attach an image (repeatable) |
| `--max-tokens <n>` | | Override output token cap |
| `--concise` | | One-off concise answers (low temperature, short output) |
| `--json` | | Emit JSON output |
| `--dry-run` | | Print request without sending it |
| `--out <file>` | | Write response to a file |
| `--doctor` | | Local configuration health check |
| `--session <name>` | | Resume/named chat session |
| `--timeout <sec>` | | Request timeout override |
| `--completion <shell>` | | Print completion script |
| `--list` | `-l` | Show configuration |
| `--set` / `--del` | | Change configuration |
| `--raw` | | Plain output: disable Markdown and ANSI colors |
| `--no-color` | | Keep Markdown layout, disable ANSI colors |
| `--` | | End of options |
| `--help` / `--version` | `-h` / `-v` | Help / version |

---

## Testing

```bash
make test        # 95 unit tests
```

Coverage includes SHA-256/HMAC/PBKDF2 known vectors, authenticated encryption and tamper detection, v1/v2 compatibility, strict JSON parsing (surrogates, duplicates, depth, numbers), CLI error handling and new flags, key caching, session persistence and trimming, image payload construction for all three provider families, provider usage/SSE decoding, key-in-header enforcement, secret redaction (including `--dry-run`), health checks, `-q all` decryption, and Markdown rendering, streaming, links, and ANSI sanitization.

---

## License

MIT
