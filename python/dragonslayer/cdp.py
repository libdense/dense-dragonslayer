"""A small Chrome DevTools Protocol client on the standard library.

Chromium (`--remote-debugging-port`) and Lightpanda (`lightpanda serve`)
both speak CDP over a WebSocket. This client does the little the browser
driver needs: connect to the browser endpoint, create and attach a target
(a page) with flattened sessions, send commands and wait for their
results, and keep the events that arrive meanwhile.

    client = CDP("127.0.0.1", 9222)
    page = client.page("about:blank")
    page.call("Page.navigate", url="https://example.org")
    value = page.evaluate("document.title")
    client.close()

Only plain-text frames of RFC 6455 are used; the browser is local, so no
TLS. Errors are CDPError with the browser's message.
"""

from __future__ import annotations

import base64
import json
import os
import socket
import struct
import threading
import time
from typing import Any, Dict, List, Optional
from urllib import request

WS_TIMEOUT_S = 30.0
MAX_FRAME = 64 * 1024 * 1024


class CDPError(Exception):
    pass


class WebSocket:
    """A client WebSocket: masked text frames out, any frames in."""

    def __init__(self, url: str, timeout_s: float = WS_TIMEOUT_S) -> None:
        if not url.startswith("ws://"):
            raise CDPError(f"only ws:// endpoints are supported, not {url}")
        rest = url[5:]
        host_port, _, path = rest.partition("/")
        host, _, port = host_port.partition(":")
        self.sock = socket.create_connection((host, int(port or 80)), timeout=timeout_s)
        key = base64.b64encode(os.urandom(16)).decode()
        head = (f"GET /{path} HTTP/1.1\r\nHost: {host_port}\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                f"Sec-WebSocket-Key: {key}\r\nSec-WebSocket-Version: 13\r\n\r\n")
        self.sock.sendall(head.encode())
        reply = b""
        while b"\r\n\r\n" not in reply:
            chunk = self.sock.recv(4096)
            if not chunk:
                raise CDPError("the websocket handshake was cut short")
            reply += chunk
            if len(reply) > 65536:
                raise CDPError("the websocket handshake answer is too long")
        status = reply.split(b"\r\n", 1)[0]
        if b" 101 " not in status:
            raise CDPError(f"websocket handshake refused: {status.decode(errors='replace')}")
        self.buffer = reply.split(b"\r\n\r\n", 1)[1]
        self.lock = threading.Lock()

    def _read(self, n: int) -> bytes:
        while len(self.buffer) < n:
            chunk = self.sock.recv(65536)
            if not chunk:
                raise CDPError("the websocket closed")
            self.buffer += chunk
        out, self.buffer = self.buffer[:n], self.buffer[n:]
        return out

    def send_text(self, text: str) -> None:
        data = text.encode("utf-8")
        head = bytearray([0x81])
        n = len(data)
        if n < 126:
            head.append(0x80 | n)
        elif n < 65536:
            head.append(0x80 | 126)
            head += struct.pack(">H", n)
        else:
            head.append(0x80 | 127)
            head += struct.pack(">Q", n)
        mask = os.urandom(4)
        head += mask
        masked = bytes(b ^ mask[i % 4] for i, b in enumerate(data))
        with self.lock:
            self.sock.sendall(bytes(head) + masked)

    def recv_text(self, timeout_s: float) -> Optional[str]:
        """The next text message, None on timeout; pings are answered."""
        self.sock.settimeout(timeout_s)
        message = bytearray()
        try:
            while True:
                b0, b1 = self._read(2)
                opcode = b0 & 0x0F
                fin = b0 & 0x80
                n = b1 & 0x7F
                if n == 126:
                    n = struct.unpack(">H", self._read(2))[0]
                elif n == 127:
                    n = struct.unpack(">Q", self._read(8))[0]
                if n > MAX_FRAME:
                    raise CDPError("websocket frame too large")
                mask = self._read(4) if b1 & 0x80 else b""
                payload = self._read(n)
                if mask:
                    payload = bytes(b ^ mask[i % 4] for i, b in enumerate(payload))
                if opcode == 0x8:
                    raise CDPError("the browser closed the websocket")
                if opcode == 0x9:
                    self._pong(payload)
                    continue
                if opcode in (0x1, 0x0):
                    message += payload
                    if fin:
                        return message.decode("utf-8", errors="replace")
                # binary and pong frames are ignored
        except socket.timeout:
            return None

    def _pong(self, payload: bytes) -> None:
        mask = os.urandom(4)
        head = bytes([0x8A, 0x80 | len(payload)]) + mask
        with self.lock:
            self.sock.sendall(head + bytes(b ^ mask[i % 4] for i, b in enumerate(payload)))

    def close(self) -> None:
        try:
            self.sock.close()
        except OSError:
            pass


def browser_endpoint(host: str, port: int, timeout_s: float = 10.0) -> str:
    """The browser's websocket URL: /json/version when the server has it
    (Chromium, Lightpanda), else ws://host:port/ directly."""
    try:
        with request.urlopen(f"http://{host}:{port}/json/version", timeout=timeout_s) as response:
            data = json.loads(response.read().decode("utf-8", errors="replace"))
        url = data.get("webSocketDebuggerUrl")
        if isinstance(url, str) and url.startswith("ws://"):
            return url
    except (OSError, ValueError):
        pass
    return f"ws://{host}:{port}/"


class CDP:
    def __init__(self, host: str, port: int, timeout_s: float = WS_TIMEOUT_S) -> None:
        self.host = host
        self.port = port
        self.timeout_s = timeout_s
        self.url = browser_endpoint(host, port)
        self.ws = WebSocket(self.url, timeout_s)
        self.next_id = 0
        self.events: List[Dict[str, Any]] = []
        self.lock = threading.Lock()

    def close(self) -> None:
        self.ws.close()

    def call(self, method: str, session_id: Optional[str] = None, timeout_s: Optional[float] = None, **params: Any) -> Dict[str, Any]:
        with self.lock:
            self.next_id += 1
            cid = self.next_id
            message: Dict[str, Any] = {"id": cid, "method": method, "params": params}
            if session_id:
                message["sessionId"] = session_id
            self.ws.send_text(json.dumps(message))
            deadline = time.monotonic() + (timeout_s or self.timeout_s)
            while True:
                remaining = deadline - time.monotonic()
                if remaining <= 0:
                    raise CDPError(f"{method}: no answer within {timeout_s or self.timeout_s:.0f} s")
                text = self.ws.recv_text(remaining)
                if text is None:
                    continue
                try:
                    data = json.loads(text)
                except ValueError:
                    continue
                if data.get("id") == cid:
                    if "error" in data:
                        err = data["error"]
                        raise CDPError(f"{method}: {err.get('message', err)} {err.get('data', '')}".strip())
                    return data.get("result", {})
                if "method" in data:
                    self.events.append(data)
                    del self.events[:-200]

    def page(self, url: str = "about:blank") -> "Page":
        created = self.call("Target.createTarget", url=url)
        target_id = created.get("targetId")
        if not target_id:
            raise CDPError("Target.createTarget gave no targetId")
        attached = self.call("Target.attachToTarget", targetId=target_id, flatten=True)
        session_id = attached.get("sessionId")
        if not session_id:
            raise CDPError("Target.attachToTarget gave no sessionId")
        page = Page(self, target_id, session_id)
        page.call("Page.enable")
        page.call("Runtime.enable")
        return page

    def targets(self) -> List[Dict[str, Any]]:
        return list(self.call("Target.getTargets").get("targetInfos", []))


class Page:
    def __init__(self, client: CDP, target_id: str, session_id: str) -> None:
        self.client = client
        self.target_id = target_id
        self.session_id = session_id

    def call(self, method: str, timeout_s: Optional[float] = None, **params: Any) -> Dict[str, Any]:
        return self.client.call(method, session_id=self.session_id, timeout_s=timeout_s, **params)

    def navigate(self, url: str, settle_s: float = 2.0, timeout_s: float = 60.0) -> None:
        self.call("Page.navigate", url=url, timeout_s=timeout_s)
        deadline = time.monotonic() + timeout_s
        while time.monotonic() < deadline:
            state = self.evaluate("document.readyState")
            if state == "complete":
                break
            time.sleep(0.5)
        time.sleep(settle_s)

    def evaluate(self, expression: str, timeout_s: Optional[float] = None, await_promise: bool = False) -> Any:
        result = self.call("Runtime.evaluate", expression=expression, returnByValue=True, awaitPromise=await_promise,
                           timeout_s=timeout_s)
        if "exceptionDetails" in result:
            detail = result["exceptionDetails"]
            text = detail.get("text", "")
            exc = detail.get("exception") or {}
            raise CDPError(f"page script failed: {text} {exc.get('description', '')}".strip())
        return (result.get("result") or {}).get("value")

    def insert_text(self, text: str) -> None:
        self.call("Input.insertText", text=text, timeout_s=120.0)

    def screenshot_png(self) -> bytes:
        data = self.call("Page.captureScreenshot", format="png", timeout_s=60.0).get("data", "")
        return base64.b64decode(data) if data else b""

    def close(self) -> None:
        try:
            self.client.call("Target.closeTarget", targetId=self.target_id)
        except CDPError:
            pass
