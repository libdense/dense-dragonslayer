"""Local models from Hugging Face: the file listing, the names, the pull
through a fake Ollama, and the worker's commands around it.

    python3 -I tests/test_hub.py
"""
from __future__ import annotations

import io
import json
import sys
import tempfile
import threading
import time
import unittest
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from typing import Any, Dict, List
from urllib import error

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "python"))

from dragonslayer import hub  # noqa: E402
from dragonslayer.agents import Registry  # noqa: E402

TREE = [
    {"type": "file", "path": "README.md", "size": 1200},
    {"type": "file", "path": "Qwen2.5-Coder-14B-Instruct-Q4_K_M.gguf", "size": 135, "lfs": {"size": 8_990_000_000}},
    {"type": "file", "path": "Qwen2.5-Coder-14B-Instruct-IQ4_XS.gguf", "size": 135, "lfs": {"size": 8_120_000_000}},
    {"type": "file", "path": "Qwen2.5-Coder-14B-Instruct-Q3_K_M.gguf", "size": 135, "lfs": {"size": 6_300_000_000}},
    {"type": "file", "path": "Qwen2.5-Coder-14B-Instruct-Q8_0/Qwen2.5-Coder-14B-Instruct-Q8_0-00001-of-00002.gguf", "lfs": {"size": 8_000_000_000}},
    {"type": "file", "path": "Qwen2.5-Coder-14B-Instruct-Q8_0/Qwen2.5-Coder-14B-Instruct-Q8_0-00002-of-00002.gguf", "lfs": {"size": 7_700_000_000}},
    {"type": "file", "path": "mmproj-model-f16.gguf", "lfs": {"size": 600_000_000}},
    {"type": "directory", "path": "Qwen2.5-Coder-14B-Instruct-Q8_0"},
]


class Answer(io.BytesIO):
    def __enter__(self) -> "Answer":
        return self

    def __exit__(self, *_: Any) -> None:
        self.close()


def opener_for(items: Any, code: int = 200) -> Any:
    def opener(req: Any, timeout: float = 0) -> Any:
        opener.url = req.full_url
        opener.headers = dict(req.header_items())
        if code != 200:
            raise error.HTTPError(req.full_url, code, "no", {}, io.BytesIO(b"{}"))
        return Answer(json.dumps(items).encode())
    return opener


class FakeOllama:
    """/api/pull streams progress lines like Ollama's; /api/tags lists."""

    def __init__(self, slow: bool = False, fail: str = "") -> None:
        parent = self
        self.pulled: List[str] = []
        self.closed_early = threading.Event()

        class Handler(BaseHTTPRequestHandler):
            def log_message(self, *_: Any) -> None:
                pass

            def do_GET(self) -> None:
                body = json.dumps({"models": [{"name": n, "size": 1} for n in parent.pulled]}).encode()
                self.send_response(200)
                self.send_header("Content-Type", "application/json")
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)

            def do_POST(self) -> None:
                data = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
                if self.path == "/api/chat":
                    body = json.dumps({"message": {"content": "ok"}, "done": True}).encode()
                    self.send_response(200)
                    self.send_header("Content-Length", str(len(body)))
                    self.end_headers()
                    self.wfile.write(body)
                    return
                self.send_response(200)
                self.send_header("Content-Type", "application/x-ndjson")
                self.end_headers()

                def line(obj: Dict[str, Any]) -> None:
                    self.wfile.write((json.dumps(obj) + "\n").encode())
                    self.wfile.flush()

                try:
                    line({"status": "pulling manifest"})
                    if fail:
                        line({"error": fail})
                        return
                    total = 1000
                    for done in range(0, total + 1, 100 if not slow else 10):
                        line({"status": "pulling abc123", "digest": "sha256:abc123", "total": total, "completed": done})
                        time.sleep(0.01 if not slow else 0.2)
                    line({"status": "verifying sha256 digest"})
                    line({"status": "writing manifest"})
                    line({"status": "success"})
                    parent.pulled.append(data["model"])
                except (BrokenPipeError, ConnectionResetError):
                    parent.closed_early.set()

        self.server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        self.url = f"http://127.0.0.1:{self.server.server_address[1]}"
        threading.Thread(target=self.server.serve_forever, daemon=True).start()

    def close(self) -> None:
        self.server.shutdown()
        self.server.server_close()


class NamesTest(unittest.TestCase):
    def test_parse_repo(self) -> None:
        for text in ("bartowski/Qwen2.5-Coder-14B-Instruct-GGUF", "https://huggingface.co/bartowski/Qwen2.5-Coder-14B-Instruct-GGUF",
                     "https://huggingface.co/bartowski/Qwen2.5-Coder-14B-Instruct-GGUF/tree/main", "hf.co/bartowski/Qwen2.5-Coder-14B-Instruct-GGUF"):
            self.assertEqual(hub.parse_repo(text), ("bartowski/Qwen2.5-Coder-14B-Instruct-GGUF", ""), text)
        self.assertEqual(hub.parse_repo("hf.co/unsloth/Qwen3-14B-GGUF:UD-Q4_K_XL"), ("unsloth/Qwen3-14B-GGUF", "UD-Q4_K_XL"))
        self.assertEqual(hub.parse_repo("https://huggingface.co/a/b/blob/main/x.gguf"), ("a/b", ""), "a page of the repository")
        for bad in ("", "justaname", "a/b:Q4 K", "https://example.com/x/y z", "a b/c"):
            with self.assertRaises(hub.HubError):
                hub.parse_repo(bad)

    def test_quant_and_ids(self) -> None:
        self.assertEqual(hub.quant_of("Qwen2.5-Coder-14B-Instruct-Q4_K_M.gguf"), "Q4_K_M")
        self.assertEqual(hub.quant_of("model.Q8_0.gguf"), "Q8_0")
        self.assertEqual(hub.quant_of("Qwen3-14B-UD-Q4_K_XL.gguf"), "UD-Q4_K_XL")
        self.assertEqual(hub.quant_of("x-IQ4_XS-00001-of-00002.gguf"), "IQ4_XS")
        self.assertEqual(hub.quant_of("tiny-f16.gguf"), "F16")
        self.assertEqual(hub.derive_id("hf.co/bartowski/Qwen2.5-Coder-14B-Instruct-GGUF:Q4_K_M"), "qwen2.5-coder-14b-instruct-q4_k_m")
        self.assertEqual(hub.derive_id("qwen2.5-coder:14b"), "qwen2.5-coder-14b")
        self.assertEqual(hub.check_name("hf.co/a/b:Q4_K_M"), "hf.co/a/b:Q4_K_M")
        for bad in ("", "a b", "x;rm -rf", "../x"):
            with self.assertRaises(hub.HubError):
                hub.check_name(bad)

    def test_list_files(self) -> None:
        opener = opener_for(TREE)
        listing = hub.list_files("bartowski/Qwen2.5-Coder-14B-Instruct-GGUF", opener, token_env="", vram_mb=8192)
        self.assertIn("/api/models/bartowski/Qwen2.5-Coder-14B-Instruct-GGUF/tree/main", opener.url)
        by_quant = {f["quant"]: f for f in listing["files"]}
        self.assertEqual(sorted(by_quant), ["IQ4_XS", "Q3_K_M", "Q4_K_M", "Q8_0"])
        self.assertEqual(by_quant["Q4_K_M"]["name"], "hf.co/bartowski/Qwen2.5-Coder-14B-Instruct-GGUF:Q4_K_M")
        self.assertTrue(by_quant["Q4_K_M"]["pullable"])
        self.assertIn("more than", by_quant["Q4_K_M"]["note"], "9 GB does not fit 8 GiB of VRAM (8.6 GB)")
        self.assertIn("little room", by_quant["IQ4_XS"]["note"], "8.1 of 8.6 GB")
        self.assertIn("fits on the GPU", by_quant["Q3_K_M"]["note"])
        q8 = by_quant["Q8_0"]
        self.assertEqual((q8["parts"], q8["pullable"]), (2, False))
        self.assertAlmostEqual(q8["size"], 15_700_000_000)
        self.assertTrue(listing["projector"])
        self.assertEqual([f["quant"] for f in listing["files"]], ["Q3_K_M", "IQ4_XS", "Q4_K_M", "Q8_0"], "smallest first")

    def test_list_errors(self) -> None:
        with self.assertRaises(hub.HubError) as caught:
            hub.list_files("meta-llama/Llama-3.1-8B", opener_for([], code=401), token_env="")
        self.assertIn("gated", str(caught.exception))
        with self.assertRaises(hub.HubError) as caught:
            hub.list_files("someone/not-here", opener_for([], code=404), token_env="")
        self.assertIn("no such repository", str(caught.exception))
        with self.assertRaises(hub.HubError) as caught:
            hub.list_files("Qwen/Qwen2.5-Coder-14B-Instruct", opener_for([{"type": "file", "path": "model.safetensors", "size": 9}]), token_env="")
        self.assertIn("no GGUF files", str(caught.exception))


class PullTest(unittest.TestCase):
    def setUp(self) -> None:
        self.tmp = Path(tempfile.mkdtemp(prefix="dragonslayer-hub-"))

    def registry(self, url: str) -> Registry:
        return Registry([], str(self.tmp / "models.json"), None, url)

    def test_pull_reports_progress_and_succeeds(self) -> None:
        ollama = FakeOllama()
        try:
            seen: List[float] = []
            job = hub.pull(ollama.url, "hf.co/a/b:Q4_K_M", self.registry(ollama.url)._stream_http, lambda: False,
                           lambda j: seen.append(j.report()["fraction"]))
            self.assertTrue(job.done)
            self.assertEqual(job.report()["fraction"], 1.0)
            self.assertTrue(seen and seen[-1] == 1.0)
            self.assertEqual(ollama.pulled, ["hf.co/a/b:Q4_K_M"])
        finally:
            ollama.close()

    def test_pull_error_and_cancel(self) -> None:
        ollama = FakeOllama(fail="pull model manifest: file does not exist")
        try:
            with self.assertRaises(hub.HubError) as caught:
                hub.pull(ollama.url, "hf.co/a/missing", self.registry(ollama.url)._stream_http, lambda: False)
            self.assertIn("file does not exist", str(caught.exception))
        finally:
            ollama.close()
        ollama = FakeOllama(slow=True)
        try:
            from dragonslayer.agents import AgentCancelled
            job = hub.Pull("hf.co/a/b:Q8_0")
            threading.Timer(0.6, lambda: setattr(job, "cancelled", True)).start()
            started = time.time()
            with self.assertRaises(AgentCancelled):
                hub.pull(ollama.url, job.name, self.registry(ollama.url)._stream_http, lambda: job.cancelled, None, job)
            self.assertLess(time.time() - started, 3.0)
            self.assertEqual(job.report()["status"], "cancelled")
            self.assertEqual(ollama.pulled, [])
        finally:
            ollama.close()


class WorkerCommandsTest(unittest.TestCase):
    """The worker's ollama_pull: refused at once when it cannot run,
    otherwise pulled, then registered with its roles and context."""

    def setUp(self) -> None:
        sys.path.insert(0, str(ROOT / "tests"))
        import test_daemon  # the worker fixture: a fake desk, repo and models

        self.case = test_daemon.DaemonTest("test_full_cycle")
        self.case.setUp()
        self.daemon = self.case.daemon
        self.ollama = FakeOllama()
        self.daemon.cfg["ollama"]["base_url"] = self.ollama.url

    def tearDown(self) -> None:
        self.ollama.close()
        self.case.tearDown()

    def wait_ack(self, cid: str, states: tuple = ("done", "error"), timeout: float = 10.0) -> Dict[str, Any]:
        deadline = time.time() + timeout
        while time.time() < deadline:
            for ack in list(self.daemon.acks):
                if ack["cid"] == cid and ack["state"] in states:
                    return ack
            time.sleep(0.05)
        self.fail(f"no ack {states} for {cid}")

    def test_pull_registers_the_model(self) -> None:
        d = self.daemon
        d.commands.write({"cmd": "ollama_pull", "cid": "p1", "name": "https://huggingface.co/bartowski/Tiny-GGUF",
                          "roles": ["executor", "verifier"], "num_ctx": 16384})
        self.assertEqual(self.wait_ack("p1", ("started", "error"))["state"], "started")
        self.assertEqual(self.wait_ack("p1")["state"], "done")
        model = d.registry.get("tiny")
        self.assertIsNotNone(model)
        self.assertEqual(model["model"], "hf.co/bartowski/Tiny-GGUF")
        self.assertEqual(model["roles"], ["executor", "verifier"])
        self.assertEqual(model["options"], {"num_ctx": 16384})
        self.assertEqual(model["base_url"], self.ollama.url)
        snap = d.build_snapshot()
        self.assertTrue(any(p["done"] and p["name"] == "hf.co/bartowski/Tiny-GGUF" for p in snap["pulls"]))
        saved = json.loads(Path(d.cfg["models_file"]).read_text())
        self.assertTrue(any(m["id"] == "tiny" for m in saved["models"]), "the registry file has it")

    def test_impossible_pulls_are_refused_at_once(self) -> None:
        d = self.daemon
        d.commands.write({"cmd": "ollama_pull", "cid": "p2", "name": "x", "id": "coder"})
        ack = self.wait_ack("p2", ("started", "error"), 3.0)
        self.assertEqual(ack["state"], "error")
        self.assertIn("exists", ack["text"])
        d.commands.write({"cmd": "ollama_pull", "cid": "p3", "name": "bad name;rm"})
        self.assertEqual(self.wait_ack("p3", ("started", "error"), 3.0)["state"], "error")
        d.commands.write({"cmd": "ollama_pull", "cid": "p4", "name": "qwen2.5-coder:14b", "roles": ["cook"]})
        self.assertIn("roles", self.wait_ack("p4", ("started", "error"), 3.0)["text"])
        d.commands.write({"cmd": "ollama_pull", "cid": "p5", "name": "qwen2.5-coder:14b", "num_ctx": 100})
        self.assertIn("num_ctx", self.wait_ack("p5", ("started", "error"), 3.0)["text"])

    def test_hf_files_command(self) -> None:
        d = self.daemon
        d.gpu = {"present": True, "mem_total_mb": 8192}
        original = hub.list_files
        hub.list_files = lambda repo, opener=None, token_env="HF_TOKEN", vram_mb=0.0: original(repo, opener_for(TREE), "", vram_mb)
        try:
            d.commands.write({"cmd": "hf_files", "cid": "h1", "repo": "https://huggingface.co/bartowski/Qwen2.5-Coder-14B-Instruct-GGUF"})
            self.assertEqual(self.wait_ack("h1")["state"], "done")
            snap = d.build_snapshot()
            self.assertEqual(snap["hub"]["repo"], "bartowski/Qwen2.5-Coder-14B-Instruct-GGUF")
            self.assertEqual(len(snap["hub"]["files"]), 4)
            d.commands.write({"cmd": "hf_files", "cid": "h2", "repo": "not a repo"})
            self.assertEqual(self.wait_ack("h2")["state"], "error")
            self.assertIn("not a Hugging Face repository", d.build_snapshot()["hub"]["error"])
        finally:
            hub.list_files = original


if __name__ == "__main__":
    unittest.main(verbosity=1)
