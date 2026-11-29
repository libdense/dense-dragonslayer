"""The browser driver against a fake CDP server: a WebSocket server in a
thread that answers the DevTools methods the driver uses and plays a chat
page (compose, send, busy, reply). The same driver was run against
Lightpanda and a real HTML chat page while this was written; a live
claude.ai / chatgpt.com / venice.ai session is outside this test.

    python3 -I tests/test_browser.py
"""

from __future__ import annotations

import base64
import hashlib
import json
import socket
import struct
import sys
import tempfile
import threading
import unittest
from http.server import BaseHTTPRequestHandler, HTTPServer
from pathlib import Path
from typing import Any, Dict, List

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "python"))

from dragonslayer.agents import Registry, Relay, extract_json, role_answer  # noqa: E402
from dragonslayer.browser import BrowserChat, BrowserError  # noqa: E402
from dragonslayer.cdp import CDP  # noqa: E402

GUID = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"


class FakePage:
    """What the fake browser's page does: a composer, a send button, two
    polls of 'busy', then a reply."""

    def __init__(self, url: str, reply: str, login_redirect: bool = False, slow_polls: int = 0, no_busy: bool = False,
                 models: List[str] = None, current_model: str = "GLM 5", echo_mangled: bool = False) -> None:
        self.url = url if not login_redirect else "https://example.test/login"
        self.reply = reply
        self.composer = ""
        self.busy_polls = 0
        self.sent = ""
        self.answered = False
        self.slow_polls = slow_polls     # polls of placeholder text before the model answers
        self.no_busy = no_busy           # the page shows no stop button (venice)
        self.waiting = 0
        self.models = models or []
        self.current_model = current_model
        self.sent_with_model = ""
        self.echo_mangled = echo_mangled  # the page shows the sent message re-rendered (underscores eaten), no reply container

    def evaluate(self, expression: str) -> Any:
        if expression.strip() == "1":
            return 1  # the liveness check of a kept conversation
        if expression.strip() == "location.href":
            return self.url
        if "/*ds:url*/" in expression:
            return self.url
        if "document.readyState" in expression:
            return "complete"
        if "/*ds:find*/" in expression:
            return {"selector": "#composer", "index": 0, "count": 1}
        if "/*ds:focus*/" in expression:
            self.composer = ""
            return True
        if "/*ds:setvalue*/" in expression:
            self.composer = json.loads(expression[expression.rfind("(") + 1:-1].split(",", 2)[2])
            return True
        if "/*ds:composertext*/" in expression:
            return self.composer
        if "/*ds:listmodels*/" in expression:
            if not self.models:
                return {"state": "no picker", "models": []}
            return {"state": "listed", "picker": "button[aria-label*='model' i]", "current": self.current_model, "models": list(self.models)}
        if "/*ds:choose*/" in expression:
            label = json.loads(expression[expression.rfind(",") + 1:-1])
            if self.current_model == label:
                return {"state": "already", "picker": "button[aria-label*='model' i]"}
            if label in self.models:
                self.current_model = label
                return {"state": "chosen", "picker": "button[aria-label*='model' i]", "text": label.lower()}
            return {"state": "not listed", "picker": "button[aria-label*='model' i]"}
        if "/*ds:click*/" in expression:
            self.sent = self.composer
            self.sent_with_model = self.current_model
            self.composer = ""
            self.busy_polls = 2
            self.waiting = self.slow_polls
            return "#send"
        if "/*ds:present*/" in expression:
            selectors = json.loads(expression[expression.rfind("(") + 1:-1])
            if any("Stop" in s for s in selectors):
                if self.waiting > 0:
                    self.waiting -= 1
                    return None if self.no_busy else selectors[0]
                if self.busy_polls > 0:
                    self.busy_polls -= 1
                    if self.busy_polls == 0:
                        self.answered = True
                    return None if self.no_busy else selectors[0]
                return None
            return "[data-role='assistant']" if self.answered else None
        if "/*ds:reply*/" in expression and self.echo_mangled:
            return None
        if "/*ds:reply*/" in expression:
            return {"selector": "[data-role='assistant']", "count": 1, "text": self.reply, "texts": [self.reply]} if self.answered else None
        if "/*ds:body*/" in expression:
            placeholder = "DeepSeek V4.1 Flash Uncensored\nThinking\n" if self.sent and not self.answered else ""
            shown = self.sent.replace("_", "") if self.echo_mangled else self.sent
            return "Fake chat\n" + (shown + "\n" if self.sent else "") + placeholder + (self.reply + "\n" if self.answered else "") + "Send\n"
        return None


class ConversationPage(FakePage):
    """A chat that keeps its conversation: every reply stays on the page, and
    the new reply's element is there, empty, while the model writes it."""

    def __init__(self, url: str) -> None:
        super().__init__(url, "", no_busy=True)  # no stop button, as on venice.ai
        self.replies: List[str] = []
        self.turn = 0

    def evaluate(self, expression: str) -> Any:
        if "/*ds:click*/" in expression:
            out = super().evaluate(expression)
            self.turn += 1
            self.replies.append("")  # the reply container appears before its text
            self.answered = False
            return out
        if "/*ds:present*/" in expression:
            out = super().evaluate(expression)
            if self.answered and self.replies and self.replies[-1] == "":
                self.replies[-1] = json.dumps({"verdict": "pass", "notes": f"turn {self.turn}"})
            return out
        if "/*ds:reply*/" in expression:
            if not self.replies:
                return None
            texts = self.replies[-4:]
            return {"selector": "[data-role='assistant']", "count": len(self.replies), "text": texts[-1], "texts": texts}
        if "/*ds:body*/" in expression:
            return "Fake chat\n" + "\n".join(self.replies) + "\nSend\n"
        return super().evaluate(expression)


class FakeCDPServer:
    def __init__(self, page: FakePage) -> None:
        self.page = page
        self.sock = socket.socket()
        self.sock.bind(("127.0.0.1", 0))
        self.sock.listen(4)
        self.port = self.sock.getsockname()[1]
        self.inserted: List[str] = []
        self.methods: List[str] = []
        self.thread = threading.Thread(target=self.serve, daemon=True)
        self.thread.start()
        self.http = HTTPServer(("127.0.0.1", 0), self.handler())
        self.http_port = self.http.server_address[1]
        threading.Thread(target=self.http.serve_forever, daemon=True).start()

    def handler(self) -> type:
        ws_port = self.port

        class Handler(BaseHTTPRequestHandler):
            def do_GET(self) -> None:  # noqa: N802
                body = json.dumps({"webSocketDebuggerUrl": f"ws://127.0.0.1:{ws_port}/devtools/browser/x"}).encode()
                self.send_response(200)
                self.send_header("Content-Type", "application/json")
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)

            def log_message(self, *_: Any) -> None:
                pass

        return Handler

    def serve(self) -> None:
        while True:
            try:
                conn, _ = self.sock.accept()
            except OSError:
                return
            threading.Thread(target=self.session, args=(conn,), daemon=True).start()

    def session(self, conn: socket.socket) -> None:
        data = b""
        while b"\r\n\r\n" not in data:
            chunk = conn.recv(4096)
            if not chunk:
                return
            data += chunk
        head, data = data.split(b"\r\n\r\n", 1)
        key = ""
        for line in head.decode().split("\r\n"):
            if line.lower().startswith("sec-websocket-key:"):
                key = line.split(":", 1)[1].strip()
        accept = base64.b64encode(hashlib.sha1((key + GUID).encode()).digest()).decode()
        conn.sendall(f"HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: {accept}\r\n\r\n".encode())
        buffer = data
        while True:
            try:
                while len(buffer) < 2:
                    chunk = conn.recv(65536)
                    if not chunk:
                        return
                    buffer += chunk
                b0, b1 = buffer[0], buffer[1]
                n = b1 & 0x7F
                offset = 2
                if n == 126:
                    while len(buffer) < 4:
                        buffer += conn.recv(65536)
                    n = struct.unpack(">H", buffer[2:4])[0]
                    offset = 4
                elif n == 127:
                    while len(buffer) < 10:
                        buffer += conn.recv(65536)
                    n = struct.unpack(">Q", buffer[2:10])[0]
                    offset = 10
                need = offset + 4 + n
                while len(buffer) < need:
                    chunk = conn.recv(65536)
                    if not chunk:
                        return
                    buffer += chunk
                mask = buffer[offset:offset + 4]
                payload = bytes(b ^ mask[i % 4] for i, b in enumerate(buffer[offset + 4:need]))
                buffer = buffer[need:]
                if (b0 & 0x0F) == 0x8:
                    return
                message = json.loads(payload.decode())
                self.methods.append(message["method"])
                result = self.handle(message)
                answer = json.dumps({"id": message["id"], "result": result}).encode()
                frame = bytearray([0x81])
                if len(answer) < 126:
                    frame.append(len(answer))
                elif len(answer) < 65536:
                    frame.append(126)
                    frame += struct.pack(">H", len(answer))
                else:
                    frame.append(127)
                    frame += struct.pack(">Q", len(answer))
                conn.sendall(bytes(frame) + answer)
            except (OSError, ValueError):
                return

    def handle(self, message: Dict[str, Any]) -> Dict[str, Any]:
        method = message["method"]
        params = message.get("params", {})
        if method == "Target.createTarget":
            return {"targetId": "t1"}
        if method == "Target.attachToTarget":
            return {"sessionId": "s1"}
        if method == "Runtime.evaluate":
            return {"result": {"type": "object", "value": self.page.evaluate(params["expression"])}}
        if method == "Input.insertText":
            self.inserted.append(params["text"])
            self.page.composer += params["text"]
            return {}
        return {}

    def close(self) -> None:
        self.sock.close()
        self.http.shutdown()


REPLY = 'Here you go: {"verdict": "pass", "notes": "exact statement, plain file"}'


class BrowserDriverTest(unittest.TestCase):
    def setUp(self) -> None:
        self.tmp = Path(tempfile.mkdtemp(prefix="dragonslayer-browser-"))
        self.logs: List[str] = []

    def make(self, page: FakePage) -> tuple:
        server = FakeCDPServer(page)
        settings = {"backend": "attach", "cdp_host": "127.0.0.1", "cdp_port": server.http_port, "settle_s": 0, "stable_s": 0.2,
                    "poll_s": 0.05, "min_wait_s": 0.1, "cdp_timeout_s": 10}
        chat = BrowserChat(settings, self.tmp, lambda text, level="info": self.logs.append(text))
        chat.sites["fake"] = {"label": "fake", "url": "https://example.test/chat", "composer": ["#composer"], "send": ["#send"],
                              "busy": ["button[aria-label='Stop response']"], "reply": ["[data-role='assistant']"],
                              "login_url": ["https://example.test/login"]}
        return server, chat

    def test_ask_through_the_adapter(self) -> None:
        server, chat = self.make(FakePage("https://example.test/chat", REPLY))
        try:
            text = chat.ask("fake", "Please review this file.\nline two", 10, lambda: False)
            self.assertEqual(text, REPLY)
            self.assertEqual(extract_json(text), {"verdict": "pass", "notes": "exact statement, plain file"})
            self.assertEqual(server.inserted, ["Please review this file.\nline two"])
            self.assertIn("Target.createTarget", server.methods)
            self.assertIn("Target.closeTarget", server.methods)
            self.assertTrue((self.tmp / "browser" / "last-fake.txt").exists())
            status = chat.status()
            self.assertEqual(status["calls"], 1)
        finally:
            chat.close()
            server.close()

    def test_probe_and_not_signed_in(self) -> None:
        server, chat = self.make(FakePage("https://example.test/chat", REPLY, login_redirect=True))
        try:
            report = chat.probe("fake")
            self.assertFalse(report["ok"])
            self.assertFalse(report["logged_in"])
            with self.assertRaises(BrowserError) as caught:
                chat.ask("fake", "hello", 10, lambda: False)
            self.assertIn("not signed in", str(caught.exception))
            saved = list((self.tmp / "browser").glob("fake-*.txt"))
            self.assertTrue(saved)
        finally:
            chat.close()
            server.close()

    def test_registry_browser_provider(self) -> None:
        server, chat = self.make(FakePage("https://example.test/chat", REPLY))
        try:
            models_file = self.tmp / "models.json"
            models = [{"id": "web-fake", "provider": "browser", "model": "fake chat", "site": "fake", "roles": ["verifier"], "enabled": True,
                       "priority": 1, "timeout_s": 10, "base_url": "", "api_key_env": "", "options": {}, "think": False, "cost": {},
                       "note": "", "role_priority": {}}]
            registry = Registry(models, str(models_file), Relay(self.tmp / "relay"), "http://ollama.test", browser=chat)
            registry.refresh_availability()
            self.assertTrue(registry.available["web-fake"])
            reply = registry.chat(models[0], "You are a reviewer.", "THE FILE", 100, role="verifier")
            self.assertEqual(extract_json(reply.text)["verdict"], "pass")
            self.assertIn("MATERIAL", server.inserted[0])
            self.assertEqual(registry.snapshot()[0]["calls"], 1)
        finally:
            chat.close()
            server.close()

    def test_slow_model_with_placeholder_is_waited_for(self) -> None:
        # venice: no stop button, interface text right after sending, the answer much later
        server, chat = self.make(FakePage("https://example.test/chat", REPLY, slow_polls=12, no_busy=True,
                                          models=["DeepSeek V4.1 Flash Uncensored"]))
        try:
            text = chat.ask("fake", "Please review this file.", 10, lambda: False,
                            done=lambda t: isinstance(extract_json(t, last=True), dict))
            self.assertEqual(extract_json(text, last=True)["verdict"], "pass")
            # a reader without a completion test would take the placeholder; the moved-text rule waits too
            server.page.answered = False
            server.page.sent = ""
            text = chat.ask("fake", "Second file.", 10, lambda: False)
            self.assertIn("verdict", text)
        finally:
            chat.close()
            server.close()

    def test_chat_model_is_selected_or_refused(self) -> None:
        server, chat = self.make(FakePage("https://example.test/chat", REPLY, models=["DeepSeek V4.1 Flash Uncensored", "GLM 5"]))
        chat.sites["fake"]["model_picker"] = ["button[aria-label*='model' i]"]
        try:
            chat.ask("fake", "Review.", 10, lambda: False, chat_model="DeepSeek V4.1 Flash Uncensored")
            self.assertEqual(server.page.sent_with_model, "DeepSeek V4.1 Flash Uncensored")
            self.assertIn("MODEL DeepSeek V4.1 Flash Uncensored", (self.tmp / "browser" / "last-fake.txt").read_text())
            report = chat.probe("fake", "DeepSeek V4.1 Flash Uncensored")
            self.assertEqual(report["model"]["state"], "already")
            self.assertTrue(report["ok"])
            with self.assertRaises(BrowserError) as caught:
                chat.ask("fake", "Review.", 10, lambda: False, chat_model="No Such Model")
            self.assertIn("could not select the model", str(caught.exception))
        finally:
            chat.close()
            server.close()

    def test_list_the_chat_models_of_a_site(self) -> None:
        models = ["GLM 5", "DeepSeek V4.1 Flash Uncensored", "Venice Uncensored"]
        server, chat = self.make(FakePage("https://example.test/chat", REPLY, models=models))
        try:
            chat.sites["fake"]["model_picker"] = ["button[aria-label*='model' i]"]
            report = chat.list_models("fake")
            self.assertEqual(report["models"], models)
            self.assertEqual(report["current"], "GLM 5")
            self.assertEqual(server.inserted, [], "listing sends nothing")
            self.assertEqual(chat.status()["models"]["fake"]["models"], models)
            # the list survives a restart of the worker
            again = BrowserChat({"backend": "attach"}, self.tmp, lambda text, level="info": None)
            self.assertEqual(again.status()["models"]["fake"]["models"], models)
            again.close()
            del chat.sites["fake"]["model_picker"]
            with self.assertRaises(BrowserError):
                chat.list_models("fake")
        finally:
            chat.close()
            server.close()
        server, chat = self.make(FakePage("https://example.test/chat", REPLY, models=models, login_redirect=True))
        try:
            chat.sites["fake"]["model_picker"] = ["button[aria-label*='model' i]"]
            with self.assertRaises(BrowserError) as caught:
                chat.list_models("fake")
            self.assertIn("not signed in", str(caught.exception))
        finally:
            chat.close()
            server.close()

    def test_a_web_chat_continues_for_its_prompts(self) -> None:
        page = ConversationPage("https://example.test/chat")
        server, chat = self.make(page)
        chat.s["done_stable_s"] = 1.0
        try:
            def ask(session: str = "L-1", limit: int = 3) -> str:
                return chat.ask("fake", "Review this.", 10, lambda: False, done=lambda t: '"verdict"' in t,
                                agent="web-fake", session=session, session_prompts=limit)

            def pages() -> int:
                return server.methods.count("Target.createTarget")

            first = ask()
            # the second answer takes longer than done_stable_s, with no stop
            # button: the first answer, still on the page, must not be taken
            page.slow_polls = 40  # 2 s, twice done_stable_s
            second = ask()
            page.slow_polls = 0
            replies = [first, second, ask()]
            self.assertEqual([json.loads(r)["notes"] for r in replies], ["turn 1", "turn 2", "turn 3"],
                             "each answer is the new one, not an earlier reply still on the page")
            self.assertEqual(pages(), 1, "three prompts, one chat")
            self.assertEqual(chat.status()["sessions"], [], "the third prompt used up the chat; it was closed")
            ask()
            self.assertEqual(pages(), 2, "a new chat after the limit")
            self.assertEqual(chat.status()["sessions"][0]["count"], 1)
            ask(session="L-2")
            self.assertEqual(pages(), 3, "a new step starts a new chat")
            self.assertEqual([s["step"] for s in chat.status()["sessions"]], ["L-2"], "the old step's chat is closed")
            self.assertEqual(chat.end_sessions(agent="web-fake"), 1)
            ask(session="L-2")
            self.assertEqual(pages(), 4, "New chat")
            ask(session="L-2", limit=1)
            ask(session="L-2", limit=1)
            self.assertEqual(pages(), 6, "session_prompts 1: a new chat every prompt")
        finally:
            chat.close()
            server.close()

    def test_a_failed_prompt_ends_the_chat(self) -> None:
        page = ConversationPage("https://example.test/chat")
        server, chat = self.make(page)
        try:
            chat.ask("fake", "Review this.", 10, lambda: False, done=lambda t: '"verdict"' in t, agent="web-fake", session="L-1")
            self.assertEqual(len(chat.status()["sessions"]), 1)
            with self.assertRaises(BrowserError):
                chat.ask("fake", "Review this.", 10, lambda: True, agent="web-fake", session="L-1")  # stopped
            self.assertEqual(chat.status()["sessions"], [], "a stopped or failed chat is not continued")
        finally:
            chat.close()
            server.close()

    def test_every_site_has_a_model_picker(self) -> None:
        chat = BrowserChat({"backend": "attach"}, self.tmp, lambda text, level="info": None, str(ROOT / "config" / "browser-sites.json"))
        for name in ("claude", "chatgpt", "venice"):
            self.assertTrue(chat.site(name).get("model_picker"), name)

    def test_echoed_material_is_not_taken_for_the_answer(self) -> None:
        plan = {"mode": "lean", "objective": "formalize the bound", "check": "research_result compiles"}
        page = FakePage("https://example.test/chat", "Here is the plan:\n```json\n" + json.dumps(plan) + "\n```", slow_polls=100,
                        no_busy=True, echo_mangled=True)
        server, chat = self.make(page)
        try:
            models = [{"id": "web-fake", "provider": "browser", "model": "fake chat", "site": "fake", "roles": ["planner"], "enabled": True,
                       "priority": 1, "timeout_s": 20, "base_url": "", "api_key_env": "", "options": {}, "think": False, "cost": {},
                       "note": "", "role_priority": {}, "chat_model": ""}]
            registry = Registry(models, str(self.tmp / "models.json"), Relay(self.tmp / "relay"), "http://ollama.test", browser=chat)
            material = json.dumps({"assignment": {"id": "L-x-1", "statement": "True"},
                                   "previous_rounds": [{"number": 1, "mode": "python", "objective": "count", "status": "test failed"}],
                                   "last_candidate_feedback": "none"})
            reply = registry.chat(models[0], "You direct an unattended Lean 4 research worker.", material, 100, role="planner")
            self.assertEqual(role_answer(reply.text, "planner"), plan)
        finally:
            chat.close()
            server.close()

    def test_role_shapes(self) -> None:
        echo = json.dumps({"previous_rounds": [{"mode": "python", "objective": "x", "status": "s"}], "assignment": {"id": "L-1"}})
        self.assertIsNone(role_answer(echo, "planner"))
        self.assertIsNone(role_answer(echo, "executor"))
        self.assertIsNone(role_answer(echo, "verifier"))
        text = echo + '\nreasoning {"write": "bad"}\n```json\n{"write": {"path": "Trial000001.py", "content": "print(1)"}}\n```'
        self.assertEqual(role_answer(text, "executor")["write"]["path"], "Trial000001.py")
        self.assertEqual(role_answer('{"verdict": "concern"} final {"verdict": "pass", "notes": ""}', "verifier")["verdict"], "pass")

    def test_last_json_object_wins(self) -> None:
        text = 'Thinking: a draft {"verdict": "concern", "notes": "draft"} ... final: {"verdict": "pass", "notes": "ok"}'
        self.assertEqual(extract_json(text)["verdict"], "concern")
        self.assertEqual(extract_json(text, last=True)["verdict"], "pass")

    def test_cdp_client_events_and_errors(self) -> None:
        server, _ = self.make(FakePage("https://example.test/chat", REPLY))
        try:
            client = CDP("127.0.0.1", server.http_port, 10)
            page = client.page("about:blank")
            self.assertEqual(page.evaluate("document.readyState"), "complete")
            client.close()
        finally:
            server.close()


if __name__ == "__main__":
    unittest.main(verbosity=1)
