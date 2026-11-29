"""Web chat agents driven through a browser: claude.ai, chatgpt.com,
venice.ai (and any chat page) through the Chrome DevTools Protocol.

Backends (settings `browser.backend`):

    chromium    the real browser on the user's X display or on a Xephyr
                display, started with --remote-debugging-port and a
                persistent profile under the state directory, so you sign
                in once by hand and the worker uses the session after that;
                the recommended backend for claude.ai and chatgpt.com
    lightpanda  `lightpanda serve`: headless, no graphics, fast; no window
                to sign in through, and sites behind bot checks may refuse
                it, so it suits chat pages that need no login or a login
                carried by cookies
    attach      an already running browser at browser.cdp_host:cdp_port

A site adapter (config/browser-sites.json) names the chat page's URL, the
composer, the send button, the busy indicator and the reply container as
CSS selector lists, tried in order; when none matches, generic heuristics
take over (the last editable element, the Enter key, the text that
appeared after the prompt). Replies are read as the page's text; the
worker's verifier prompts ask for one JSON object, which survives any
chrome around it.

One conversation at a time: the driver holds a lock. Each request starts
a new chat (the site's `url`) so nothing carries over. On a failure a
screenshot (chromium) or the page text goes to <state_dir>/browser/ for
the operator; `python3 -m dragonslayer browser probe SITE` reports what
the adapter finds on the page without sending anything.
"""

from __future__ import annotations

import json
import os
import shutil
import subprocess
import threading
import time
from pathlib import Path
from typing import Any, Callable, Dict, List, Optional

from dragonslayer.cdp import CDP, CDPError, Page
from dragonslayer.state import atomic_json, atomic_text, now_iso, read_json

DEFAULT_SITES: Dict[str, Any] = {
    "claude": {
        "label": "claude.ai",
        "url": "https://claude.ai/new",
        "composer": ["div.ProseMirror[contenteditable='true']", "div[contenteditable='true']", "textarea"],
        "send": ["button[aria-label='Send message']", "button[aria-label*='Send']", "button[type='submit']"],
        "busy": ["button[aria-label='Stop response']", "button[aria-label*='Stop']"],
        "reply": ["div.font-claude-message", "[data-testid='assistant-message']", "div[data-is-streaming]"],
        "login_url": ["https://claude.ai/login"],
        "model": "",
        "model_picker": ["button[data-testid='model-selector-dropdown']", "button[aria-label*='model' i]", "[data-testid*='model-selector' i]"],
    },
    "chatgpt": {
        "label": "chatgpt.com",
        "url": "https://chatgpt.com/",
        "composer": ["#prompt-textarea", "div[contenteditable='true']", "textarea"],
        "send": ["button[data-testid='send-button']", "button[aria-label*='Send']", "button[type='submit']"],
        "busy": ["button[data-testid='stop-button']", "button[aria-label*='Stop']"],
        "reply": ["[data-message-author-role='assistant']"],
        "login_url": ["https://chatgpt.com/auth", "https://auth.openai.com"],
        "model": "",
        "model_picker": ["button[data-testid='model-switcher-dropdown-button']", "button[aria-label*='model' i]", "[data-testid*='model-switcher' i]"],
    },
    "venice": {
        "label": "venice.ai",
        "url": "https://venice.ai/chat",
        "composer": ["textarea", "div[contenteditable='true']"],
        "send": ["button[aria-label*='Send']", "button[type='submit']"],
        "busy": ["button[aria-label*='Stop']", "button[aria-label*='stop']"],
        "reply": ["[data-role='assistant']", "[data-message-role='assistant']", "article"],
        "login_url": ["https://venice.ai/sign-in"],
        "model": "",
        "model_picker": ["button[aria-label*='model' i]", "[data-testid*='model' i]", "button[class*='model' i]"],
        "first_reply_s": 300,
        "idle_s": 240,
    },
}

# Page scripts. Each is marked with a leading comment so a test double can
# recognize it; the browser ignores the comment.
JS_FIND = """/*ds:find*/(function(selectors){
  function visible(e){ var r=e.getBoundingClientRect(); return r.width>0 && r.height>0; }
  for (var i=0;i<selectors.length;i++){ var list=document.querySelectorAll(selectors[i]);
    for (var j=list.length-1;j>=0;j--){ if (visible(list[j])) return {selector:selectors[i], index:j, count:list.length}; } }
  var ed=document.querySelectorAll("textarea, [contenteditable='true']");
  for (var k=ed.length-1;k>=0;k--){ if (visible(ed[k])) return {selector:"textarea, [contenteditable='true']", index:k, count:ed.length, generic:true}; }
  return null; })(%s)"""
JS_FOCUS = """/*ds:focus*/(function(sel,idx){ var e=document.querySelectorAll(sel)[idx]; if(!e) return false; e.focus();
  if (e.tagName==='TEXTAREA' || e.tagName==='INPUT'){ var s=Object.getOwnPropertyDescriptor(e.__proto__,'value'); if(s&&s.set){ s.set.call(e,''); } e.dispatchEvent(new Event('input',{bubbles:true})); }
  else { var r=document.createRange(); r.selectNodeContents(e); r.collapse(false); var sl=window.getSelection(); sl.removeAllRanges(); sl.addRange(r); }
  return true; })(%s,%s)"""
JS_SET_VALUE = """/*ds:setvalue*/(function(sel,idx,text){ var e=document.querySelectorAll(sel)[idx]; if(!e) return false;
  if (e.tagName==='TEXTAREA' || e.tagName==='INPUT'){ var s=Object.getOwnPropertyDescriptor(e.__proto__,'value'); if(s&&s.set){ s.set.call(e,text); } else { e.value=text; } e.dispatchEvent(new Event('input',{bubbles:true})); return true; }
  e.focus(); document.execCommand('selectAll',false,null); var ok=document.execCommand('insertText',false,text); if(!ok){ e.textContent=text; e.dispatchEvent(new Event('input',{bubbles:true})); } return true; })(%s,%s,%s)"""
JS_COMPOSER_TEXT = """/*ds:composertext*/(function(sel,idx){ var e=document.querySelectorAll(sel)[idx]; if(!e) return ''; return (e.value!==undefined && e.tagName==='TEXTAREA') ? e.value : (e.innerText||e.textContent||''); })(%s,%s)"""
JS_CLICK = """/*ds:click*/(function(selectors){ for (var i=0;i<selectors.length;i++){ var list=document.querySelectorAll(selectors[i]);
  for (var j=list.length-1;j>=0;j--){ var e=list[j]; var r=e.getBoundingClientRect(); if (r.width>0 && r.height>0 && !e.disabled){ e.click(); return selectors[i]; } } } return null; })(%s)"""
JS_PRESENT = """/*ds:present*/(function(selectors){ for (var i=0;i<selectors.length;i++){ var list=document.querySelectorAll(selectors[i]);
  for (var j=0;j<list.length;j++){ var r=list[j].getBoundingClientRect(); if (r.width>0 && r.height>0) return selectors[i]; } } return null; })(%s)"""
JS_REPLY = """/*ds:reply*/(function(selectors){ for (var i=0;i<selectors.length;i++){ var list=document.querySelectorAll(selectors[i]);
  if (list.length>0){ var texts=[]; for (var j=Math.max(0,list.length-4);j<list.length;j++){ texts.push(list[j].innerText||list[j].textContent||''); }
    return {selector:selectors[i], count:list.length, text:texts[texts.length-1], texts:texts}; } } return null; })(%s)"""
# Opens the model picker and clicks the option whose text is the label
# (exactly, or starting with it and a short description). Returns
# {state: already | chosen | clicked | no picker | not listed}.
# Opens the model picker, reads the options it shows, and closes it again.
# Returns {state: listed | no picker | empty, picker, models: [labels]}; a
# label is the first line of the option (the model's name, not its blurb).
JS_LIST_MODELS = """/*ds:listmodels*/(async function(pickers){
  function vis(e){ var r=e.getBoundingClientRect(); return r.width>0 && r.height>0; }
  function first(t){ return ((t||'').split('\\n')[0]||'').replace(/\\s+/g,' ').trim(); }
  var opened=null, current='';
  for (var i=0;i<pickers.length && !opened;i++){ var l=document.querySelectorAll(pickers[i]);
    for (var j=0;j<l.length;j++){ if (vis(l[j])){ current=first(l[j].innerText); l[j].click(); opened=pickers[i]; break; } } }
  if (!opened) return {state:'no picker', models:[]};
  var seen={}, out=[];
  for (var t=0;t<20;t++){ await new Promise(function(r){ setTimeout(r,150); });
    var all=document.querySelectorAll("[role='option'],[role='menuitem'],[role='menuitemradio'],[cmdk-item],[role='listbox'] li");
    for (var k=0;k<all.length;k++){ var e=all[k]; if (!vis(e)) continue; var tx=first(e.innerText);
      if (tx.length<2 || tx.length>80 || seen[tx]) continue; seen[tx]=1; out.push(tx); }
    if (out.length>0 && t>=4) break; }
  document.dispatchEvent(new KeyboardEvent('keydown',{key:'Escape',bubbles:true}));
  document.body.dispatchEvent(new KeyboardEvent('keydown',{key:'Escape',bubbles:true}));
  return {state: out.length ? 'listed' : 'empty', picker:opened, current:current, models:out.slice(0,60)}; })(%s)"""
JS_CHOOSE = """/*ds:choose*/(async function(pickers, label){
  function vis(e){ var r=e.getBoundingClientRect(); return r.width>0 && r.height>0; }
  function norm(t){ return (t||'').replace(/\\s+/g,' ').trim().toLowerCase(); }
  var want=norm(label);
  function shows(){ for (var i=0;i<pickers.length;i++){ var l=document.querySelectorAll(pickers[i]);
    for (var j=0;j<l.length;j++){ if (vis(l[j]) && norm(l[j].innerText).indexOf(want)>=0) return pickers[i]; } } return null; }
  var s=shows(); if (s) return {state:'already', picker:s};
  var opened=null;
  for (var i=0;i<pickers.length && !opened;i++){ var l=document.querySelectorAll(pickers[i]);
    for (var j=0;j<l.length;j++){ if (vis(l[j])){ l[j].click(); opened=pickers[i]; break; } } }
  if (!opened) return {state:'no picker'};
  var best=null;
  for (var t=0;t<40 && !best;t++){ await new Promise(function(r){ setTimeout(r,150); });
    var all=document.querySelectorAll("[role='option'],[role='menuitem'],[role='menuitemradio'],li,button,a,div,span,p");
    var exact=null, part=null;
    for (var k=0;k<all.length;k++){ var e=all[k]; if (!vis(e)) continue; var tx=norm(e.innerText); if (!tx) continue;
      if (tx===want){ if (!exact || exact.contains(e)) exact=e; }
      else if (tx.indexOf(want)===0 && tx.length<want.length+80){ if (!part || part.contains(e)) part=e; } }
    best=exact||part; }
  if (!best){ document.dispatchEvent(new KeyboardEvent('keydown',{key:'Escape',bubbles:true})); return {state:'not listed', picker:opened}; }
  var target=best.closest("[role='option'],[role='menuitem'],[role='menuitemradio'],button,li,a")||best;
  target.click();
  await new Promise(function(r){ setTimeout(r,800); });
  return {state: shows() ? 'chosen' : 'clicked', picker:opened, text:norm(target.innerText).slice(0,120)};
})(%s,%s)"""
JS_BODY = """/*ds:body*/(document.body ? (document.body.innerText || '') : '')"""
JS_URL = """/*ds:url*/document.location.href"""


GENERIC_SEND = ["button[aria-label*='Send']", "button[aria-label*='send']", "button[data-testid*='send']", "button[type='submit']", "form button"]
GENERIC_BUSY = ["button[aria-label*='Stop']", "button[data-testid*='stop']"]


class BrowserError(Exception):
    pass


def _js(template: str, *args: Any) -> str:
    return template % tuple(json.dumps(a) for a in args)


class BrowserChat:
    def __init__(self, settings: Dict[str, Any], state_dir: Path, log: Callable[..., Any], sites_file: str = "") -> None:
        self.s = settings
        self.dir = Path(state_dir) / "browser"
        self.dir.mkdir(parents=True, exist_ok=True)
        self.log = log
        self.lock = threading.Lock()
        self.sites: Dict[str, Any] = json.loads(json.dumps(DEFAULT_SITES))
        if sites_file and os.path.isfile(sites_file):
            data = read_json(Path(sites_file), {}) or {}
            for name, site in (data.get("sites") or {}).items():
                if isinstance(site, dict):
                    merged = dict(self.sites.get(name, {}))
                    merged.update(site)
                    self.sites[name] = merged
        self.procs: Dict[str, subprocess.Popen] = {}
        self.client: Optional[CDP] = None
        self.last_error = ""
        self.last_probe: Dict[str, Any] = {}
        self.site_models: Dict[str, Any] = {}  # site -> the last model list read from its picker
        # open conversations: key (site, agent, step, chat model) -> the page and its count
        self.sessions: Dict[str, Dict[str, Any]] = {}
        for path in sorted(self.dir.glob("models-*.json")):
            saved = read_json(path, None)
            if isinstance(saved, dict) and isinstance(saved.get("models"), list) and isinstance(saved.get("site"), str):
                self.site_models[saved["site"]] = saved
        self.calls = 0
        self._reach_time = -1e9
        self._reach_value = False

    # ------------------------------------------------------------ backend

    def host_port(self) -> tuple:
        return str(self.s.get("cdp_host", "127.0.0.1")), int(self.s.get("cdp_port", 9222))

    def reachable(self, cache_s: float = 0.0) -> bool:
        now = time.monotonic()
        if cache_s > 0 and now - self._reach_time < cache_s:
            return self._reach_value
        host, port = self.host_port()
        self._reach_time = now
        self._reach_value = self._reachable_now(host, port)
        return self._reach_value

    def _reachable_now(self, host: str, port: int) -> bool:
        try:
            from urllib import request

            with request.urlopen(f"http://{host}:{port}/json/version", timeout=3) as response:
                response.read(4096)
            return True
        except Exception:
            return False

    def ensure_backend(self) -> None:
        if self.reachable():
            return
        backend = self.s.get("backend", "chromium")
        host, port = self.host_port()
        if backend == "attach":
            raise BrowserError(f"no browser answers at {host}:{port} (browser.backend is attach)")
        if backend == "lightpanda":
            exe = self.s.get("lightpanda_binary") or shutil.which("lightpanda") or ""
            if not exe or not os.path.isfile(exe):
                raise BrowserError("lightpanda is not installed (browser.lightpanda_binary)")
            argv = [exe, "serve", "--host", host, "--port", str(port)]
            env = dict(os.environ)
            self._spawn("lightpanda", argv, env)
        elif backend == "chromium":
            exe = self.s.get("chromium_binary") or shutil.which("chromium") or shutil.which("chromium-browser") or shutil.which("google-chrome") or ""
            if not exe:
                raise BrowserError("chromium is not installed (browser.chromium_binary)")
            env = dict(os.environ)
            if self.s.get("xephyr", True):
                display = str(self.s.get("display", ":2"))
                self._ensure_xephyr(display)
                env["DISPLAY"] = display
            profile = Path(os.path.expanduser(self.s.get("user_data_dir") or str(self.dir / "chromium-profile")))
            profile.mkdir(parents=True, exist_ok=True)
            argv = [exe, f"--remote-debugging-port={port}", f"--remote-debugging-address={host}", f"--user-data-dir={profile}",
                    "--no-first-run", "--no-default-browser-check", "--disable-session-crashed-bubble",
                    f"--window-size={self.s.get('window_size', '1880,1020')}", "--window-position=0,0"]
            argv += [str(a) for a in self.s.get("chromium_args", [])]
            argv.append("about:blank")
            self._spawn("chromium", argv, env)
        else:
            raise BrowserError(f"unknown browser.backend {backend}")
        deadline = time.monotonic() + float(self.s.get("start_timeout_s", 40))
        while time.monotonic() < deadline:
            if self.reachable():
                self.log(f"browser: {backend} answers CDP at {host}:{port}", "info")
                return
            proc = self.procs.get(backend)
            if proc is not None and proc.poll() is not None:
                raise BrowserError(f"{backend} exited with status {proc.returncode}; see {self.dir / (backend + '.log')}")
            time.sleep(0.5)
        raise BrowserError(f"{backend} did not open CDP at {host}:{port} in time")

    def _ensure_xephyr(self, display: str) -> None:
        number = display.lstrip(":").split(".")[0]
        if Path(f"/tmp/.X11-unix/X{number}").exists():
            return
        exe = shutil.which("Xephyr")
        if exe is None:
            raise BrowserError("Xephyr is not installed (xserver-xephyr), or set browser.xephyr to false to use DISPLAY")
        argv = [exe, display, "-screen", str(self.s.get("xephyr_size", "1920x1080")), "-resizeable", "-title", "dense-dragonslayer browser"]
        self._spawn("xephyr", argv, dict(os.environ))
        for _ in range(40):
            if Path(f"/tmp/.X11-unix/X{number}").exists():
                time.sleep(0.5)
                return
            time.sleep(0.25)
        raise BrowserError(f"Xephyr did not open display {display}")

    def _spawn(self, name: str, argv: List[str], env: Dict[str, str]) -> None:
        log_path = self.dir / f"{name}.log"
        stream = open(log_path, "ab")
        proc = subprocess.Popen(argv, stdout=stream, stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL, env=env, start_new_session=True)
        self.procs[name] = proc
        self.log(f"browser: started {name} (pid {proc.pid}); output in {log_path}", "info")

    def connect(self) -> CDP:
        self.ensure_backend()
        if self.client is None:
            host, port = self.host_port()
            self.client = CDP(host, port, float(self.s.get("cdp_timeout_s", 30)))
        return self.client

    def _drop_client(self) -> None:
        self.sessions.clear()  # their pages belonged to this connection
        if self.client is not None:
            self.client.close()
            self.client = None

    def close(self) -> None:
        self._drop_client()
        for name, proc in self.procs.items():
            if proc.poll() is None and self.s.get("stop_browser_on_exit", False):
                proc.terminate()

    # ------------------------------------------------------------ pages

    def site(self, name: str) -> Dict[str, Any]:
        if name not in self.sites:
            raise BrowserError(f"unknown site {name}; known: {', '.join(sorted(self.sites))}")
        return self.sites[name]

    def _page(self, site: Dict[str, Any]) -> Page:
        client = self.connect()
        try:
            page = client.page("about:blank")
        except CDPError:
            self._drop_client()
            client = self.connect()
            page = client.page("about:blank")
        page.navigate(site["url"], settle_s=float(self.s.get("settle_s", 3)))
        return page

    def _opt(self, site: Dict[str, Any], key: str, default: float) -> float:
        """A timing value: the site's own, else the browser setting, else default."""
        if isinstance(site.get(key), (int, float)) and not isinstance(site.get(key), bool):
            return float(site[key])
        return float(self.s.get(key, default))

    def choose_model(self, page: Page, site: Dict[str, Any], label: str) -> Dict[str, Any]:
        """Selects the chat model in the page; raises when it cannot."""
        pickers = list(site.get("model_picker", []))
        if not pickers:
            raise BrowserError(f"{site.get('label')}: a chat model ({label}) is asked for but the adapter has no model_picker selectors")
        result = page.evaluate(_js(JS_CHOOSE, pickers, label), timeout_s=30, await_promise=True)
        if not isinstance(result, dict):
            raise BrowserError(f"{site.get('label')}: the model chooser gave no answer")
        state = result.get("state")
        if state in ("already", "chosen"):
            return result
        if state == "clicked":
            self.log(f"browser: clicked {label!r} in the {site.get('label')} model list, but the picker does not show it; check the transcript", "warn")
            return result
        raise BrowserError(f"{site.get('label')}: could not select the model {label!r} ({state}); fix model_picker in config/browser-sites.json")

    def _logged_in(self, page: Page, site: Dict[str, Any]) -> bool:
        url = str(page.evaluate(JS_URL) or "")
        for prefix in site.get("login_url", []):
            if url.startswith(prefix):
                return False
        return True

    def _save_failure(self, page: Optional[Page], name: str, reason: str) -> str:
        stamp = time.strftime("%Y%m%d-%H%M%S")
        base = self.dir / f"{name}-{stamp}"
        text = ""
        try:
            if page is not None:
                text = str(page.evaluate(JS_BODY) or "")
                atomic_text(base.with_suffix(".txt"), f"{reason}\n\n{text}")
                png = page.screenshot_png()
                if png:
                    base.with_suffix(".png").write_bytes(png)
        except CDPError:
            pass
        return str(base)

    def probe(self, name: str, chat_model: str = "") -> Dict[str, Any]:
        """Opens the site and reports what the adapter finds, selecting the
        chat model when one is named; sends no message."""
        site = self.site(name)
        # a probe runs on its own thread: when a web chat is answering (a
        # verifier), say so now rather than wait up to reply_timeout_s
        if not self.lock.acquire(timeout=2.0):
            raise BrowserError("the browser is busy with a web chat request; probe again when it is done")
        self.lock.release()
        with self.lock:
            page: Optional[Page] = None
            try:
                page = self._page(site)
                report = {
                    "site": name, "url": page.evaluate(JS_URL), "logged_in": self._logged_in(page, site),
                    "composer": page.evaluate(_js(JS_FIND, site.get("composer", []))),
                    "send": page.evaluate(_js(JS_PRESENT, site.get("send", []))),
                    "busy": page.evaluate(_js(JS_PRESENT, site.get("busy", []))),
                    "reply": page.evaluate(_js(JS_PRESENT, site.get("reply", []))),
                    "time": now_iso(),
                }
                label = chat_model or str(site.get("model") or "")
                if label and report["logged_in"]:
                    try:
                        report["model"] = self.choose_model(page, site, label)
                    except BrowserError as exc:
                        report["model"] = {"state": "failed", "error": str(exc)[:300]}
                    report["model"]["label"] = label
                report["ok"] = bool(report["logged_in"] and report["composer"]) and (
                    not label or report.get("model", {}).get("state") in ("already", "chosen", "clicked"))
                self.last_probe = report
                atomic_json(self.dir / f"probe-{name}.json", report)
                return report
            except (CDPError, BrowserError, OSError) as exc:
                self.last_error = str(exc)[:300]
                report = {"site": name, "ok": False, "error": str(exc)[:400], "time": now_iso()}
                self.last_probe = report
                return report
            finally:
                if page is not None:
                    page.close()

    def list_models(self, name: str) -> Dict[str, Any]:
        """Opens the site, opens its model picker and returns the labels it
        offers (what chat_model may be set to); sends no message."""
        site = self.site(name)
        pickers = list(site.get("model_picker", []))
        if not pickers:
            raise BrowserError(f"{site.get('label')}: the adapter has no model_picker selectors (config/browser-sites.json)")
        if not self.lock.acquire(timeout=2.0):
            raise BrowserError("the browser is busy with a web chat request; list the models again when it is done")
        self.lock.release()
        with self.lock:
            page: Optional[Page] = None
            try:
                page = self._page(site)
                if not self._logged_in(page, site):
                    raise BrowserError(f"{site.get('label')} is not signed in: sign in in the browser window (Open browser), then list again")
                result = page.evaluate(_js(JS_LIST_MODELS, pickers), timeout_s=30, await_promise=True)
                if not isinstance(result, dict):
                    raise BrowserError(f"{site.get('label')}: the model list gave no answer")
                models = [str(m)[:80] for m in result.get("models", []) if isinstance(m, str)]
                report = {"site": name, "state": str(result.get("state", "")), "current": str(result.get("current", ""))[:80],
                          "models": models, "time": now_iso()}
                self.site_models[name] = report
                atomic_json(self.dir / f"models-{name}.json", report)
                if not models:
                    raise BrowserError(f"{site.get('label')}: {report['state']}: the picker showed no options; fix model_picker in config/browser-sites.json")
                return report
            except CDPError as exc:
                self.last_error = str(exc)[:300]
                raise BrowserError(str(exc)) from None
            finally:
                if page is not None:
                    page.close()

    # ------------------------------------------------------------ ask

    def session_limit(self, session_prompts: int = 0) -> int:
        limit = int(session_prompts or self.s.get("session_prompts", 12) or 1)
        return max(1, limit)

    def end_sessions(self, agent: str = "", site: str = "") -> int:
        """Closes the open conversations of an agent (or a site, or all);
        the next prompt starts a new chat. Returns how many were open."""
        with self.lock:
            keys = [k for k, v in self.sessions.items() if (not agent or v["agent"] == agent) and (not site or v["site"] == site)]
            for key in keys:
                self._end_session(key)
            return len(keys)

    def _end_session(self, key: str) -> None:
        held = self.sessions.pop(key, None)
        if held is not None:
            try:
                held["page"].close()
            except Exception:  # the page or the browser may be gone already
                pass

    @staticmethod
    def _alive(page: Page) -> bool:
        try:
            return page.evaluate("1", timeout_s=8) == 1
        except Exception:
            return False

    def ask(self, name: str, prompt: str, timeout_s: float, stop: Callable[[], bool],
            done: Optional[Callable[[str], bool]] = None, chat_model: str = "",
            agent: str = "", session: str = "", session_prompts: int = 0) -> str:
        """Sends prompt and returns the reply. done says when a reply is
        complete (the verifier prompts: it holds a JSON object); chat_model
        is the label of the model to select in the page.

        With agent (and session, the step), the conversation stays open and
        the next prompt continues it, up to session_prompts prompts (the
        browser's session_prompts when 0); then, or on a new step, another
        chat model or any failure, a new chat starts."""
        site = self.site(name)
        with self.lock:
            self.calls += 1
            page: Optional[Page] = None
            label = chat_model or str(site.get("model") or "")
            limit = self.session_limit(session_prompts)
            key = f"{name}|{agent}|{session}|{label}" if agent and limit > 1 else ""
            keep = False
            held = self.sessions.get(key) if key else None
            if key:
                # another step or chat model for this agent: its old chat ends
                for other in [k for k, v in self.sessions.items() if v["agent"] == agent and v["site"] == name and k != key]:
                    self._end_session(other)
            if held is not None and (held["count"] >= limit or not self._alive(held["page"])):
                self._end_session(key)
                held = None
            try:
                if held is not None:
                    page = held["page"]
                else:
                    page = self._page(site)
                    if not self._logged_in(page, site):
                        where = self._save_failure(page, name, "not signed in")
                        raise BrowserError(f"{site.get('label', name)}: not signed in; sign in once in the browser window (saved {where})")
                    if label:
                        try:
                            self.choose_model(page, site, label)
                        except BrowserError as exc:
                            where = self._save_failure(page, name, str(exc))
                            raise BrowserError(f"{exc} (saved {where})") from None
                found = page.evaluate(_js(JS_FIND, site.get("composer", [])))
                if not found:
                    where = self._save_failure(page, name, "no composer found")
                    raise BrowserError(f"{site.get('label', name)}: no composer found on the page (adapter selectors; saved {where})")
                before = str(page.evaluate(JS_BODY) or "")
                reply_before = page.evaluate(_js(JS_REPLY, site.get("reply", [])))
                page.evaluate(_js(JS_FOCUS, found["selector"], found["index"]))
                try:
                    page.insert_text(prompt)
                except CDPError:
                    page.evaluate(_js(JS_SET_VALUE, found["selector"], found["index"], prompt))
                typed = str(page.evaluate(_js(JS_COMPOSER_TEXT, found["selector"], found["index"])) or "")
                if len(typed) < min(len(prompt), 200) // 2:
                    page.evaluate(_js(JS_SET_VALUE, found["selector"], found["index"], prompt))
                time.sleep(0.5)
                clicked = page.evaluate(_js(JS_CLICK, list(site.get("send", [])) + GENERIC_SEND))
                if not clicked:
                    page.call("Input.dispatchKeyEvent", type="keyDown", key="Enter", code="Enter", windowsVirtualKeyCode=13, nativeVirtualKeyCode=13)
                    page.call("Input.dispatchKeyEvent", type="keyUp", key="Enter", code="Enter", windowsVirtualKeyCode=13, nativeVirtualKeyCode=13)
                try:
                    text = self._wait_reply(page, site, prompt, before, reply_before, timeout_s, stop, done)
                except BrowserError as exc:
                    where = self._save_failure(page, name, str(exc))
                    raise BrowserError(f"{site.get('label', name)}: {exc} (saved {where})") from None
                turn = 1
                if key:
                    if held is None:
                        held = {"page": page, "agent": agent, "site": name, "session": session, "label": label, "count": 0,
                                "limit": limit, "started": now_iso()}
                        self.sessions[key] = held
                    held["count"] += 1
                    held["limit"] = limit
                    held["last"] = now_iso()
                    try:
                        held["url"] = str(page.evaluate("location.href", timeout_s=5) or "")[:300]
                    except Exception:
                        held["url"] = ""
                    turn = held["count"]
                    keep = held["count"] < limit
                    if not keep:
                        self.sessions.pop(key, None)  # the page closes below; the next prompt starts a new chat
                if self.s.get("keep_transcripts", True):
                    atomic_text(self.dir / f"last-{name}.txt", f"MODEL {label or '(the page default)'}\nTURN {turn} of {limit if key else 1}\n\n"
                                f"PROMPT\n{prompt}\n\nREPLY\n{text}\n")
                return text
            except CDPError as exc:
                self.last_error = str(exc)[:300]
                where = self._save_failure(page, name, str(exc))
                if key:
                    self.sessions.pop(key, None)
                self._drop_client()
                raise BrowserError(f"{site.get('label', name)}: {exc} (saved {where})") from None
            except BaseException:
                if key:
                    self.sessions.pop(key, None)  # a failed or stopped chat is not continued
                raise
            finally:
                if page is not None and not keep and self.s.get("close_pages", True):
                    try:
                        page.close()
                    except Exception:
                        pass

    def _wait_reply(self, page: Page, site: Dict[str, Any], prompt: str, before: str, reply_before: Any, timeout_s: float,
                    stop: Callable[[], bool], done: Optional[Callable[[str], bool]]) -> str:
        """Polls until the reply is complete.

        With done (the verifier prompts): complete when done(text) holds, no
        stop button shows and the text has not changed for done_stable_s.
        Interface text that appears before the model answers (a model name,
        a thinking indicator) never satisfies done, so a slow model is
        waited for. A reply that ends without satisfying done is returned
        once it has been unchanged for idle_s, so the caller sees it.
        Without done: complete when the text differs from the first text
        seen after sending (or first_reply_s passed), no stop button shows,
        and it has not changed for stable_s.
        """
        stable_s = self._opt(site, "stable_s", 6)
        done_stable_s = self._opt(site, "done_stable_s", 3)
        idle_s = self._opt(site, "idle_s", 180)
        first_reply_s = self._opt(site, "first_reply_s", 300)
        poll_s = self._opt(site, "poll_s", 2)
        min_wait_s = self._opt(site, "min_wait_s", 4)
        deadline = time.monotonic() + timeout_s
        started = time.monotonic()
        first_text: Optional[str] = None
        last_text = ""
        last_change = started
        moved = False
        while True:
            if stop():
                raise BrowserError("stopped while waiting for the web chat")
            now = time.monotonic()
            if now > deadline:
                if not moved:
                    raise BrowserError(f"the chat did not start replying within {timeout_s:.0f} s")
                raise BrowserError(f"no complete reply within {timeout_s:.0f} s (the last text is in the saved page)")
            time.sleep(poll_s)
            busy = page.evaluate(_js(JS_PRESENT, list(site.get("busy", [])) + GENERIC_BUSY))
            text = self._extract(page, site, prompt, before, reply_before)
            now = time.monotonic()
            if first_text is None:
                first_text = text
            elif text != first_text:
                moved = True
            if text != last_text:
                last_text = text
                last_change = now
            quiet = now - last_change
            elapsed = now - started
            if busy or not text or elapsed < min_wait_s:
                continue
            if done is not None:
                if done(text) and quiet >= done_stable_s:
                    return text
                if moved and quiet >= idle_s:
                    self.log(f"browser: the {site.get('label')} reply ended without the expected JSON; returning it as it is", "warn")
                    return text
                if not moved and elapsed >= first_reply_s and quiet >= idle_s:
                    raise BrowserError(f"the chat did not start replying within {first_reply_s:.0f} s (the page shows only: {text[:120]!r})")
                continue
            if (moved or elapsed >= first_reply_s) and quiet >= stable_s:
                return text

    @staticmethod
    def _drop_echo(text: str, prompt: str) -> str:
        """Removes lines that are copies of the prompt (a chat page shows the
        sent message, and it may land in what is read as the reply)."""
        kept = []
        for line in text.splitlines():
            bare = line.strip()
            if len(bare) >= 40 and bare in prompt:
                continue
            kept.append(line)
        return "\n".join(kept).strip()

    def _extract(self, page: Page, site: Dict[str, Any], prompt: str, before: str, reply_before: Any = None) -> str:
        return self._drop_echo(self._extract_raw(page, site, prompt, before, reply_before), prompt)

    def _extract_raw(self, page: Page, site: Dict[str, Any], prompt: str, before: str, reply_before: Any = None) -> str:
        head = prompt.strip()[:80]
        reply = page.evaluate(_js(JS_REPLY, site.get("reply", [])))
        if isinstance(reply, dict):
            count_before = reply_before.get("count", 0) if isinstance(reply_before, dict) else 0
            count = int(reply.get("count", 0) or 0)
            texts = reply.get("texts") if isinstance(reply.get("texts"), list) else [reply.get("text", "")]
            if count > count_before or not isinstance(reply_before, dict):
                # only the replies added since the prompt: in a continued
                # conversation the earlier answers are still on the page, and
                # a new reply that is still empty must not let one of them be
                # read as the answer
                if isinstance(reply_before, dict):
                    texts = texts[max(0, len(texts) - (count - count_before)):]
                for candidate in reversed(texts):
                    if isinstance(candidate, str) and candidate.strip() and head not in candidate[:400]:
                        return candidate.strip()
        # generic: the lines that are new since the prompt was sent, minus the prompt's own lines
        body = str(page.evaluate(JS_BODY) or "")
        before_lines = {line.strip() for line in before.splitlines() if line.strip()}
        prompt_lines = {line.strip() for line in prompt.splitlines() if line.strip()}
        fresh = [line for line in body.splitlines() if line.strip() and line.strip() not in before_lines and line.strip() not in prompt_lines]
        return "\n".join(fresh).strip()

    # ------------------------------------------------------------ status

    def status(self) -> Dict[str, Any]:
        """No network: reachability is the last reading (the worker's host
        thread renews it), so a slow CDP endpoint never holds the snapshot."""
        host, port = self.host_port()
        procs = {name: (proc.poll() is None) for name, proc in self.procs.items()}
        return {"backend": self.s.get("backend", "chromium"), "cdp": f"{host}:{port}", "reachable": self._reach_value, "processes": procs,
                "display": str(self.s.get("display", ":2")) if self.s.get("xephyr", True) else os.environ.get("DISPLAY", ""),
                "sites": sorted(self.sites), "last_error": self.last_error, "last_probe": self.last_probe, "calls": self.calls,
                "models": {k: {"models": v.get("models", []), "current": v.get("current", ""), "time": v.get("time", "")}
                           for k, v in self.site_models.items()},
                "session_prompts": self.session_limit(),
                "sessions": [{"agent": v["agent"], "site": v["site"], "step": v.get("session", ""), "label": v.get("label", ""),
                              "count": v["count"], "limit": v.get("limit", 0), "url": v.get("url", ""), "started": v.get("started", ""),
                              "last": v.get("last", "")} for v in list(self.sessions.values())],
                "directory": str(self.dir)}
