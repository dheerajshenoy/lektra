# AI assistant

LEKTRA has an optional chat panel for a language model. It is built only with
`-DWITH_LUA=ON -DWITH_LLM_SUPPORT=ON` (the second option is off by default).
Toggle the panel with `:llm_view`, or open it at startup with
`llm_view.show_at_startup = true`.

## Connecting to a model

The panel talks to any server with an OpenAI-compatible chat endpoint: a local
one (Ollama, llama.cpp, LM Studio) or a hosted service. The indicator above the
chat shows whether the endpoint is reachable; hover it for the model, provider
and connection details.

``` toml
[llm_view]
api_url = "http://localhost:11434/v1/chat/completions"   # the default: Ollama
model   = "qwen3:8b"
api_key = ""                       # empty for local models
extra_body = { stream = true }     # extra fields sent with every request
```

Everything you type, and any image you attach, is sent to the configured
endpoint; the API key is read from `config.toml` (or `init.lua`), so keep that
file private.

## What it can do
- **Answer questions** about LEKTRA, in Markdown, with Lua code highlighted and
  every code block collapsible. LaTeX maths is drawn: `$...$` inside a line and
  `$$...$$` on its own line.
- **Control LEKTRA.** The assistant acts through tools: `run_command` for a
  single command, `run_lua` for a Lua script (read state, change options,
  several steps), and `lookup_api` to read the Lua API when it needs it, which
  keeps each request small. Every action asks for confirmation with *Run* or
  *Skip*, unless you set `llm_view.auto_run = true`. Scripts run in a restricted
  environment (no `io`, `os.execute`, `require`, `load` or `ffi`) with a time
  limit, and their result goes back to the model.
- **See images.** Attach one with the `+` button, by pasting, or by dropping a
  file: the current page, a region of the page you select, or an image file.
  Vision-capable models can describe or analyse it.

Models that do not support tool calling (many local ones) work with
`llm_view.tools = false`: the whole Lua API is then sent with every request and
the assistant replies with a Lua code block that you run with a button.

## Using the chat
- `Shift+Enter` sends the message (plain `Enter` makes a new line). While a
  reply is coming in, the send button becomes a **Stop** button (so does `Esc`);
  what had arrived stays in the chat.
- Hover a message and click the clipboard icon beside it to **copy** it as
  written, with its LaTeX and code blocks as source.
- Chats are saved and can be reopened from the *History* menu; *New chat* starts
  a fresh one. Turn saving off with `llm_view.save_history = false`.
- `llm_view.font_size` sets the size of the message text.
