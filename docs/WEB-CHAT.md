# The web chat agents: claude.ai, chatgpt.com, venice.ai

The critical reader of a candidate can be a web chat: a browser the
worker drives types the prompt into the signed-in chat page and reads
the reply. Each service can also be reached through its API, and a relay
exists for doing it by hand. All three kinds are entries of the same
registry (config/models.json) and the registry decides which is used.
Out of the box all of them are off and the local `qwen3-27b` reads the
candidate; enable the ones you want on the Agents plate.

Before you enable a browser-driven entry, read the terms of the service
(see "Terms of use" below): driving a consumer chat page from a program
may not be allowed for your account, and the API entry is the sanctioned
route where there is one.

| kind | provider | needs | default |
|---|---|---|---|
| browser-driven web chat | `browser` with `site` claude, chatgpt or venice | a browser signed in to the site | off, verifier priority 20, 21, 22 |
| API | `anthropic` (Claude), `openai` (OpenAI, venice.ai, OpenRouter...) | an API key in the environment | off, priority 30 to 32 |
| by hand | `relay` | you, with a clipboard | off, priority 40 |

The order is per role priority: the web chats you enabled are asked
first, then the API entries you enabled, then the relay, then the local
`qwen3-27b` as the last verifier. `verify.required` passes are needed
(1); the worker stops asking once it has them. To make the API the
default instead, enable the API entries and give them lower priority
numbers than the web entries, or disable the web entries; everything is
editable from the agents plate.

## The browser (python/dragonslayer/browser.py, cdp.py)

The worker speaks the Chrome DevTools Protocol to a browser over a
local WebSocket, with a client written on the standard library (no
Playwright, no Puppeteer). `browser.backend` chooses the browser:

- **`chromium`** (default, recommended for claude.ai and chatgpt.com):
  Chromium is started with `--remote-debugging-port=9222` and a
  persistent profile under `<state_dir>/browser/chromium-profile`, on a
  Xephyr display `:2` (`browser.xephyr`, `browser.display`,
  `browser.xephyr_size`) so the agent's browsing stays in its own window
  and you can watch it. You sign in to each site once in that window;
  the profile keeps the session. With `"xephyr": false` it opens on your
  `DISPLAY` instead.
- **`lightpanda`**: `lightpanda serve --host 127.0.0.1 --port 9222`, a
  headless browser with no graphical renderer, started from
  `browser.lightpanda_binary`. Fast and light, but there is no window to
  sign in through, and chat sites behind bot checks may refuse it. It
  suits a chat page that needs no sign-in, or a self-hosted one; the
  driver was tested against it with a local chat page.
- **`attach`**: use a browser already listening at
  `browser.cdp_host:cdp_port` (one you started yourself, with
  `--remote-debugging-port`).

A request opens a new tab at the site's chat URL (a new conversation
each time, so nothing carries over), checks that the page is not a
sign-in page, selects the chat model when the entry names one (below),
finds the composer, inserts the prompt (`Input.insertText` on the
focused composer, with a value-setting fallback), presses the send button
(or Enter), and then waits for the reply.

When a reply is complete: the verifier prompts ask for one JSON object,
so the driver waits until the reply holds one, no "stop" button shows,
and the text has not changed for `done_stable_s` (3 s). Interface text
that appears before the model writes anything (the model's name, a
"thinking" line) never satisfies that, so a slow model is waited for, up
to `reply_timeout_s` (900). A reply that ends without a JSON object is
returned once it has been quiet for `idle_s` (180 s; venice 240 s), and
the verifier records it as unreadable. A chat whose page shows nothing
but its placeholder for `first_reply_s` (300 s) is reported as "did not
start replying". Each of these can be set per site in the adapter
(`stable_s`, `done_stable_s`, `idle_s`, `first_reply_s`, `poll_s`), and
globally in the `browser` settings.

The reply is read from the site's reply container (the newest one that
appeared after sending and is not the prompt itself); when that selector
matches nothing, the lines that appeared since the prompt was sent minus
the prompt are taken. A web chat shows the model's reasoning above its
answer, drafts included, so the verdict is the last JSON object in the
reply. The tab is closed afterwards (`close_pages`); the model, prompt
and reply are kept in `<state_dir>/browser/last-<site>.txt`, and a
failure saves the page text and a screenshot (Chromium) beside it.

### Which roles

The web chats are built for the verifier and finalizer roles: one
request per candidate, a short prompt, one JSON verdict. They can hold the
planner and executor roles too, and their answers are parsed by the same
shape checks, but every plan and every executor step (up to 14 a round)
is a new chat with the whole context, so a round takes 10 to 30 minutes
and the log says so. The local models are the intended planner and
executor.

### The chat model

A browser entry may name the model to use in the page:

```json
{"id": "web-venice", "provider": "browser", "site": "venice",
 "chat_model": "GLM 5", "roles": ["verifier", "finalizer"]}
```

Before each chat the driver looks at the site's model picker
(`model_picker` selectors in the adapter). If it already shows the label,
it goes on; otherwise it opens the picker and clicks the option whose
text is the label, or begins with it followed by a short description.
"Qwen 3.5" therefore matches "Qwen 3.5 - fast general model" but not
"Qwen 3.5 235B". If the label is not in the list, the call fails and
says so (and the next verifier is asked); nothing is sent with a
different model. An empty `chat_model` (the default) uses whatever the
site has selected.

To change it, use the canvas: agents, Web chats. Pick the agent, press
List models on its site (the driver opens the picker in the signed-in
page, reads the option labels, closes it, and sends nothing; the list is
kept in `browser/models-SITE.json` in the state directory), then click a
model or type a label and Set. The worker takes it from the next chat.
claude.ai, chatgpt.com and venice.ai all have `model_picker` selectors;
when a site redesigns its menu, List models reports that it found no
picker or no options, and the selectors in config/browser-sites.json
need a fix. Probe with the model reports the picker's state:

```sh
cd python && python3 -m dragonslayer browser probe venice --config ../config/dragonslayer.json
```

### One conversation for several prompts

A browser agent keeps its conversation open and the next prompt continues
it, up to `browser.session_prompts` prompts (12 by default; a model entry's
`session_prompts` overrides it; 1 is a new chat every time). A new chat
starts after that many, on a new step, when the agent's chat model
changes, and after any failure or Stop. Only the replies that appear after
a prompt are read as its answer, so an earlier answer still on the page is
never taken for the new one. In the canvas, agents, Web chats shows each
agent's open conversation ("chat 3/12 in L-demo-42") with New chat,
and the prompts per chat for the selected agent. The transcript in
`browser/last-SITE.txt` names the turn.

One conversation at a time: the driver serializes calls, and the three
web entries share the one browser.

### Site adapters (config/browser-sites.json)

Each site has a URL and CSS selector lists for the composer, the send
button, the busy indicator and the reply container, tried in order, plus
the sign-in URL prefixes. The built-in defaults for claude.ai,
chatgpt.com and venice.ai are best-effort readings of those pages as of
November 2026; chat pages change their markup without notice, so when a
site stops working:

1. `python3 -m dragonslayer browser probe claude` (or the Probe button
   on the agents plate) opens the page and reports which selectors match
   and whether the page is signed in, sending nothing.
2. Fix the selectors in `config/browser-sites.json` (the file overrides
   the defaults by site name). Empty lists mean "use the generic
   heuristics": the last visible textarea or contenteditable, any button
   that looks like Send, any button that looks like Stop, the text that
   appeared.
3. `python3 -m dragonslayer browser try claude "Reply with the JSON {\"ok\": true}"`
   drives the browser directly (the worker need not run) and prints the
   reply; `--model "GLM 5"` selects the model first.

A new site is one more entry (and a browser model with that `site`).

### Signing in

```sh
cd python && python3 -m dragonslayer browser open --config ../config/dragonslayer.json
```

(or Open browser on the agents plate) starts Xephyr and Chromium through
the worker; sign in to claude.ai, chatgpt.com and venice.ai in that
window, then probe each site. The profile keeps the sessions; the
browser is left running when the worker stops (`stop_browser_on_exit`
is false) so a sign-in survives a worker restart.

### Terms of use

Driving a chat product's web page with a program is your account's use
of that product, and some services' terms forbid automated access to
their consumer pages. Read each service's terms before you enable its
browser entry; you are responsible for how your account is used. The
worker keeps the pace low (it asks a web chat only to read a candidate
that Lean already accepted, a handful of times a day at most), but that
does not make it permitted where the terms say otherwise. Where a
service offers an API for automation, the API entry is the sanctioned
route.

## The API entries

`anthropic`: `base_url https://api.anthropic.com`, `ANTHROPIC_API_KEY`.
`openai`: any `/chat/completions` endpoint, with `OPENAI_API_KEY` for
OpenAI, `VENICE_API_KEY` for `https://api.venice.ai/api/v1` (confirm a
model id with Ask the API endpoints before you enable an entry: the
providers rename and retire models often). Keys come
from the environment variable named in `api_key_env`, never from a file.
**Ask the API endpoints** on the agents plate lists `GET /models` of
every OpenAI-compatible endpoint in the table with an Add button each
(venice.ai's list changes often). Remote calls are paced by
`sched.remote_calls_per_hour`.

## The relay (by hand)

The `web-chat` relay entry (off by default) makes the worker write its
prompt to `<state_dir>/relay/<id>.request.md` and wait: Copy prompt on
the relay plate, paste it into any chat, paste the answer back, Send
answer. `python3 -m dragonslayer relay answer <id> FILE` does the same
from a shell. It is the fallback when no browser can run, and the way
a different automation (a screenshot-reading agent) can answer.
