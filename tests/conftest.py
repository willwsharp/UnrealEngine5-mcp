"""
Integration tests for the UnrealEngineMCP editor plugin.

They talk to a RUNNING editor over the plugin's socket (default 127.0.0.1:55557) and skip themselves when none answers.
Edit tests build their own throwaway assets with create_asset under /Game/__MCPTests__/, which exist in memory only and
are never saved, so no real project asset is touched. Those assets stay in memory until the editor restarts: after a
run, restart the editor (Tools/Editor.ps1 stop -Force, then start) to discard them.

Run:  uv run pytest tests -q          (from the fork folder, with the editor running)
"""
import json
import os
import socket
import time
import uuid

import pytest

HOST = os.environ.get("UE_MCP_HOST", "127.0.0.1")
PORT = int(os.environ.get("UE_MCP_PORT", "55557"))
TEST_FOLDER = "/Game/__MCPTests__"


class PluginClient:
    """One request per connection, like the Python MCP server does."""

    def call(self, command, params=None, timeout=60):
        # The plugin occasionally drops a connection that arrives right after another one (it logs "Client
        # disconnected (zero bytes)" and sends nothing). Like the real MCP server, retry when no reply came back.
        last_error = None
        for attempt in range(5):
            try:
                return self._call_once(command, params, timeout)
            except (ConnectionError, ValueError) as e:
                last_error = e
                time.sleep(0.4)
        raise last_error

    def _call_once(self, command, params, timeout):
        with socket.create_connection((HOST, PORT), timeout=timeout) as s:
            s.sendall((json.dumps({"type": command, "params": params or {}}) + "\n").encode("utf-8"))
            buf = b""
            while True:
                chunk = s.recv(65536)
                if not chunk:
                    break
                buf += chunk
                try:
                    return json.loads(buf.decode("utf-8"))
                except ValueError:
                    continue
        return json.loads(buf.decode("utf-8"))  # raises ValueError when nothing arrived

    def ok(self, command, params=None):
        """Call and require success; returns the result object."""
        r = self.call(command, params)
        assert r.get("status") == "success", f"{command} failed: {r}"
        return r["result"]

    def err(self, command, params=None):
        """Call and require an error; returns the error text."""
        r = self.call(command, params)
        assert r.get("status") == "error", f"{command} should have failed but returned: {r}"
        return r["error"]


@pytest.fixture(scope="session")
def mcp():
    client = PluginClient()
    try:
        client.call("get_world_settings", timeout=10)
    except OSError:
        pytest.skip(f"No editor answering on {HOST}:{PORT}; start one (Tools/Editor.ps1 start)")
    return client


@pytest.fixture(scope="session")
def run_id():
    return f"{int(time.time())}_{uuid.uuid4().hex[:6]}"


@pytest.fixture(scope="session")
def scratch_table(mcp, run_id):
    """An empty DataTable whose rows are FGameplayTagTableRow (Tag: FName, DevComment: FString)."""
    path = f"{TEST_FOLDER}/DT_Scratch_{run_id}"
    mcp.ok("create_asset", {
        "asset_path": path,
        "asset_class": "DataTable",
        "factory_properties": {"Struct": "/Script/GameplayTags.GameplayTagTableRow"},
    })
    return path


@pytest.fixture(scope="session")
def scratch_widget(mcp, run_id):
    """A new Widget Blueprint with a CanvasPanel root called 'Root'; returns (name, folder)."""
    name = f"WBP_Scratch_{run_id}"
    mcp.ok("create_asset", {
        "asset_path": f"{TEST_FOLDER}/{name}",
        "asset_class": "WidgetBlueprint",
        "factory_properties": {"ParentClass": "/Script/UMG.UserWidget"},
    })
    # a new Widget Blueprint starts with an empty tree; an empty parent_name adds the root
    mcp.ok("add_widget", {"blueprint_name": name, "blueprint_path": TEST_FOLDER + "/",
                          "widget_class": "CanvasPanel", "widget_name": "Root"})
    return name, TEST_FOLDER + "/"


@pytest.fixture(scope="session")
def scratch_blueprint(mcp, run_id):
    """A new Blueprint deriving from Pawn; returns its asset path."""
    path = f"{TEST_FOLDER}/BP_Scratch_{run_id}"
    mcp.ok("create_asset", {
        "asset_path": path,
        "asset_class": "Blueprint",
        "factory_properties": {"ParentClass": "/Script/Engine.Pawn"},
    })
    return path
