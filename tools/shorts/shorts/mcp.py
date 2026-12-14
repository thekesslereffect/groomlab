# SPDX-License-Identifier: Apache-2.0
"""A small client for `groomlab-cli mcp` (the agent tools over stdio, JSON-RPC lines).

The shorts build each step's groom headless with the same tools an agent uses (new_groom,
add_guides, paint_map, add_node...), then save it as a .groom the app renders.
"""
from __future__ import annotations

import json
import subprocess
from pathlib import Path


class McpError(RuntimeError):
    pass


class GroomlabMcp:
    def __init__(self, cli: Path, root: Path):
        root.mkdir(parents=True, exist_ok=True)
        self.root = root
        # The server works inside its root folder: every path a tool takes is relative to it.
        self.proc = subprocess.Popen([str(cli), "mcp"], cwd=str(root), stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                     stderr=subprocess.DEVNULL, text=True, encoding="utf-8")
        self._id = 0
        self._rpc("initialize", {"protocolVersion": "2024-11-05", "capabilities": {},
                                 "clientInfo": {"name": "groomlab-shorts", "version": "1"}})

    def _rpc(self, method: str, params=None):
        self._id += 1
        msg = {"jsonrpc": "2.0", "id": self._id, "method": method}
        if params is not None:
            msg["params"] = params
        self.proc.stdin.write(json.dumps(msg) + "\n")
        self.proc.stdin.flush()
        while True:
            line = self.proc.stdout.readline()
            if not line:
                raise McpError(f"groomlab-cli mcp closed during {method}")
            reply = json.loads(line)
            if reply.get("id") == self._id:
                break
        if "error" in reply:
            raise McpError(f"{method}: {reply['error'].get('message')}")
        return reply["result"]

    def call(self, tool: str, **args) -> str:
        """Runs one tool; answers its text (images dropped). Raises McpError on a tool error."""
        result = self._rpc("tools/call", {"name": tool, "arguments": args})
        text = "\n".join(c.get("text", "") for c in result.get("content", []) if c.get("type") == "text")
        if result.get("isError"):
            raise McpError(f"{tool}: {text}")
        return text

    def call_json(self, tool: str, **args):
        text = self.call(tool, **args)
        try:
            return json.loads(text)
        except json.JSONDecodeError:
            return text

    def close(self):
        if self.proc.poll() is None:
            self.proc.stdin.close()
            try:
                self.proc.wait(timeout=10)
            except subprocess.TimeoutExpired:
                self.proc.kill()

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.close()
