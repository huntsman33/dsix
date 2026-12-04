#!/usr/bin/env python3
"""A stand-in for the Claude Messages API, for testing the DSi CLI on a PC (tools/claude/test/run-tests.sh).

Serves plain HTTP on 127.0.0.1:PORT. Each POST is answered with the next scripted reply from SCRIPT (a JSON file: a list of
replies, each a list of content blocks plus a stop_reason), streamed as server-sent events the way the real API streams them.
Every request body and its headers are saved to OUTDIR/req-N.json so the test can check what the CLI sent.
"""
import json, sys, os
from http.server import BaseHTTPRequestHandler, HTTPServer

port, script_file, outdir = int(sys.argv[1]), sys.argv[2], sys.argv[3]
script = json.load(open(script_file))
state = {"n": 0}

def sse(w, obj):
    w.write(("event: %s\ndata: %s\n\n" % (obj["type"], json.dumps(obj))).encode())

class H(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    def log_message(self, *a):
        pass
    def do_POST(self):
        n = state["n"]; state["n"] += 1
        body = self.rfile.read(int(self.headers["Content-Length"]))
        with open(os.path.join(outdir, "req-%d.json" % n), "w") as f:
            json.dump({"headers": dict(self.headers), "body": json.loads(body)}, f, indent=1)
        if n >= len(script):
            reply = {"status": 500, "error": "script ran out"}
        else:
            reply = script[n]
        if "status" in reply:
            data = json.dumps({"type": "error", "error": {"type": "api_error", "message": reply["error"]}}).encode()
            self.send_response(reply["status"])
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(data)))
            self.end_headers()
            self.wfile.write(data)
            return
        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream")
        self.send_header("Transfer-Encoding", "chunked")
        self.end_headers()
        out = []
        class W:
            def write(self, b): out.append(b)
        w = W()
        sse(w, {"type": "message_start", "message": {"id": "msg_%d" % n, "type": "message", "role": "assistant",
            "model": reply.get("model", "claude-opus-5-5"), "content": [],
            "usage": {"input_tokens": 100, "cache_read_input_tokens": 50, "cache_creation_input_tokens": 10}}})
        sse(w, {"type": "ping"})
        for i, b in enumerate(reply["content"]):
            t = b["type"]
            if t == "text":
                sse(w, {"type": "content_block_start", "index": i, "content_block": {"type": "text", "text": ""}})
                txt = b["text"]
                for k in range(0, len(txt), 7):
                    sse(w, {"type": "content_block_delta", "index": i, "delta": {"type": "text_delta", "text": txt[k:k+7]}})
            elif t == "thinking":
                sse(w, {"type": "content_block_start", "index": i, "content_block": {"type": "thinking", "thinking": ""}})
                sse(w, {"type": "content_block_delta", "index": i, "delta": {"type": "thinking_delta", "thinking": b["thinking"]}})
                sse(w, {"type": "content_block_delta", "index": i, "delta": {"type": "signature_delta", "signature": b["signature"]}})
            elif t == "tool_use":
                sse(w, {"type": "content_block_start", "index": i, "content_block": {"type": "tool_use", "id": b["id"], "name": b["name"], "input": {}}})
                js = b.get("raw_input", json.dumps(b.get("input", {})))
                for k in range(0, len(js), 11):
                    sse(w, {"type": "content_block_delta", "index": i, "delta": {"type": "input_json_delta", "partial_json": js[k:k+11]}})
            else:
                sse(w, {"type": "content_block_start", "index": i, "content_block": b})
            sse(w, {"type": "content_block_stop", "index": i})
        md = {"type": "message_delta", "delta": {"stop_reason": reply["stop_reason"]}, "usage": {"output_tokens": 42}}
        if reply.get("category"):
            md["delta"]["stop_details"] = {"type": "refusal", "category": reply["category"]}
        sse(w, md)
        sse(w, {"type": "message_stop"})
        data = b"".join(out)
        # send in a few chunks, splitting lines, as a network would
        for k in range(0, len(data), 300):
            part = data[k:k+300]
            self.wfile.write(b"%x\r\n" % len(part) + part + b"\r\n")
            self.wfile.flush()
        self.wfile.write(b"0\r\n\r\n")

HTTPServer(("127.0.0.1", port), H).serve_forever()
