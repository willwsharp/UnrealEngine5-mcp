"""
Token diet for tool results.

FastMCP turns a dict result into JSON with indent=2, and the plugin repeats some
fields. Both cost context tokens on every turn after the call. This module:

- serializes results as compact JSON (no indentation, no spaces),
- removes fields that repeat other fields:
    * `is_connected` (same as: the pin has `connections`)
    * `connected_to_node` / `connected_to_pin` when `connections` is present
      (they copy connections[0]).

Turn it off with UE_MCP_COMPACT=false.
"""
import functools
import inspect
import json
import os
from typing import Any

from mcp.server.fastmcp import FastMCP

COMPACT_ENABLED = os.getenv("UE_MCP_COMPACT", "true").strip().lower() not in ("0", "false", "no", "off")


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
        return json.dumps(strip_redundant(result), separators=(",", ":"), ensure_ascii=False, default=str)
    return result


def _wrap(fn):
    sig = inspect.signature(fn)
    new_sig = sig.replace(return_annotation=str)

    if inspect.iscoroutinefunction(fn):
        @functools.wraps(fn)
        async def wrapper(*args, **kwargs):
            return to_compact_text(await fn(*args, **kwargs))
    else:
        @functools.wraps(fn)
        def wrapper(*args, **kwargs):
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
