"""
Token diet for tool results.

FastMCP turns a dict result into JSON with indent=2, and the plugin repeats some
fields. Both cost context tokens on every turn after the call. This module:

- serializes results as compact JSON (no indentation, no spaces),
- removes fields that repeat other fields:
    * `is_connected` (same as: the pin has `connections`)
    * `connected_to_node` / `connected_to_pin` when `connections` is present
      (they copy connections[0]),
- writes every pin list as one short text line (see pin_text.py) and removes
  target_node_pins when it repeats pins,

- replaces 32-digit GUIDs with short session IDs (#1, #2, ...) in results,
  and maps them back to the GUIDs in tool parameters. UE object names cannot
  contain '#', so a short ID cannot collide with a real name.

Turn it off with UE_MCP_COMPACT=false. Turn off only the short IDs with
UE_MCP_SHORT_IDS=false.
"""
import functools
import inspect
import json
import os
import re
import threading
from typing import Any

from mcp.server.fastmcp import FastMCP

from .pin_text import compact_pin_lists

def _env_on(key: str) -> bool:
    return os.getenv(key, "true").strip().lower() not in ("0", "false", "no", "off")


COMPACT_ENABLED = _env_on("UE_MCP_COMPACT")
SHORT_IDS_ENABLED = COMPACT_ENABLED and _env_on("UE_MCP_SHORT_IDS")

_GUID_RE = re.compile(r"(?<![0-9A-Fa-f])[0-9A-Fa-f]{32}(?![0-9A-Fa-f])")
_SHORT_RE = re.compile(r"^#(\d+)$")


class UnknownShortId(Exception):
    pass


class ShortIds:
    """Two-way map between GUIDs and short IDs, for the life of the server process."""

    def __init__(self):
        self._lock = threading.Lock()
        self._to_short = {}
        self._to_guid = {}

    def shorten(self, guid: str) -> str:
        key = guid.upper()
        with self._lock:
            sid = self._to_short.get(key)
            if sid is None:
                sid = f"#{len(self._to_short) + 1}"
                self._to_short[key] = sid
                self._to_guid[sid] = guid  # keep the original text, case included
            return sid

    def expand(self, sid: str) -> str:
        with self._lock:
            guid = self._to_guid.get(sid)
        if guid is None:
            raise UnknownShortId(sid)
        return guid

    def shorten_all(self, value: Any) -> Any:
        if isinstance(value, str):
            return _GUID_RE.sub(lambda m: self.shorten(m.group(0)), value)
        if isinstance(value, dict):
            return {self.shorten_all(k): self.shorten_all(v) for k, v in value.items()}
        if isinstance(value, list):
            return [self.shorten_all(v) for v in value]
        return value

    def expand_all(self, value: Any) -> Any:
        # Only a whole string such as "#12" is expanded; text that contains one is left as is.
        if isinstance(value, str):
            return self.expand(value) if _SHORT_RE.match(value) else value
        if isinstance(value, dict):
            return {k: self.expand_all(v) for k, v in value.items()}
        if isinstance(value, list):
            return [self.expand_all(v) for v in value]
        return value


short_ids = ShortIds()


def strip_redundant(value: Any) -> Any:
    """Recursively remove fields that only repeat other fields."""
    if isinstance(value, dict):
        out = {}
        has_connections = "connections" in value
        for k, v in value.items():
            if k == "is_connected":
                continue
            if has_connections and k in ("connected_to_node", "connected_to_pin"):
                continue
            out[k] = strip_redundant(v)
        return out
    if isinstance(value, list):
        return [strip_redundant(v) for v in value]
    return value


def to_compact_text(result: Any) -> Any:
    if isinstance(result, (dict, list)):
        result = compact_pin_lists(strip_redundant(result))
        if SHORT_IDS_ENABLED:
            result = short_ids.shorten_all(result)
        return json.dumps(result, separators=(",", ":"), ensure_ascii=False, default=str)
    if SHORT_IDS_ENABLED and isinstance(result, str):
        return short_ids.shorten_all(result)
    return result


def _expand_kwargs(kwargs: dict) -> dict:
    if not SHORT_IDS_ENABLED:
        return kwargs
    return {k: short_ids.expand_all(v) for k, v in kwargs.items()}


def _unknown_id_error(e: UnknownShortId) -> str:
    return json.dumps({
        "status": "error",
        "error": f"Unknown node id {e.args[0]}. Short ids reset when the MCP server restarts; "
                 "list the nodes again to get current ids.",
    }, separators=(",", ":"))


def _wrap(fn):
    sig = inspect.signature(fn)
    new_sig = sig.replace(return_annotation=str)

    if inspect.iscoroutinefunction(fn):
        @functools.wraps(fn)
        async def wrapper(*args, **kwargs):
            try:
                kwargs = _expand_kwargs(kwargs)
            except UnknownShortId as e:
                return _unknown_id_error(e)
            return to_compact_text(await fn(*args, **kwargs))
    else:
        @functools.wraps(fn)
        def wrapper(*args, **kwargs):
            try:
                kwargs = _expand_kwargs(kwargs)
            except UnknownShortId as e:
                return _unknown_id_error(e)
            return to_compact_text(fn(*args, **kwargs))

    wrapper.__signature__ = new_sig
    wrapper.__annotations__ = {**getattr(fn, "__annotations__", {}), "return": str}
    return wrapper


class CompactFastMCP(FastMCP):
    """FastMCP whose tools return compact JSON text."""

    def tool(self, *args, **kwargs):
        decorator = super().tool(*args, **kwargs)
        if not COMPACT_ENABLED:
            return decorator

        def apply(fn):
            return decorator(_wrap(fn))

        return apply
