"""
Short text forms for Blueprint pins and node lists.

A pin list becomes one string:
    in[execute:exec<-#3.then; Condition:bool="true"] out[then:exec->#8.execute; else:exec]

- name:type, with /SubType when the pin has one (e.g. object/Actor)
- <-node.pin  links of an input pin, ->node.pin  links of an output pin (comma-separated)
- ="value"    literal on an unconnected input; obj=/Path for default_object; text="..." for default_text
- a pin with no arrow is unconnected
"""
import json
from typing import Any, Dict, List

PIN_LIST_KEYS = ("pins", "source_node_pins", "target_node_pins", "create_event_pins")
_KNOWN_PIN_KEYS = {
    "name", "direction", "type", "sub_type", "is_connected", "connected_to_node",
    "connected_to_pin", "connections", "default_value", "default_object", "default_text",
}
_KNOWN_NODE_KEYS = {"node_id", "node_title", "node_class", "pins"}

LEGEND = ('format: id [title] class in[pin:type<-node.pin; ...] out[pin:type->node.pin; ...]; '
          '="v" literal input value; obj= default object; text= default text; no arrow = unconnected')


def _q(value: Any) -> str:
    return json.dumps(value, ensure_ascii=False) if isinstance(value, str) else json.dumps(value, default=str)


def is_pin_list(value: Any) -> bool:
    return (isinstance(value, list) and len(value) > 0 and all(isinstance(p, dict) for p in value)
            and all("name" in p and "direction" in p for p in value))


def _pin(p: Dict[str, Any]) -> str:
    s = f'{p.get("name")}:{p.get("type", "?")}'
    if p.get("sub_type"):
        s += f'/{p["sub_type"]}'
    links = p.get("connections")
    if links is None and p.get("connected_to_node"):
        links = [{"node_id": p["connected_to_node"], "pin": p.get("connected_to_pin", "")}]
    if links:
        arrow = "<-" if p.get("direction") == "input" else "->"
        s += arrow + ",".join(f'{l.get("node_id")}.{l.get("pin")}' for l in links if isinstance(l, dict))
    if "default_value" in p:
        s += "=" + _q(p["default_value"])
    if "default_object" in p:
        s += " obj=" + str(p["default_object"])
    if "default_text" in p:
        s += " text=" + _q(p["default_text"])
    extra = {k: v for k, v in p.items() if k not in _KNOWN_PIN_KEYS}
    if extra:
        s += " {" + ",".join(f"{k}={_q(v)}" for k, v in extra.items()) + "}"
    return s


def pins_to_text(pins: List[Dict[str, Any]]) -> str:
    ins = [_pin(p) for p in pins if p.get("direction") == "input"]
    outs = [_pin(p) for p in pins if p.get("direction") != "input"]
    parts = []
    if ins:
        parts.append("in[" + "; ".join(ins) + "]")
    if outs:
        parts.append("out[" + "; ".join(outs) + "]")
    return " ".join(parts) if parts else "no pins"


def compact_pin_lists(value: Any) -> Any:
    """Turn every pin list in a result into its text form; drop target_node_pins when it repeats pins."""
    if isinstance(value, dict):
        out = {}
        for k, v in value.items():
            if k == "target_node_pins" and v == value.get("pins"):
                continue
            if k in PIN_LIST_KEYS and is_pin_list(v):
                out[k] = pins_to_text(v)
            else:
                out[k] = compact_pin_lists(v)
        return out
    if isinstance(value, list):
        return [compact_pin_lists(v) for v in value]
    return value


def node_list_to_text(result: Dict[str, Any]) -> Any:
    """Render a list_blueprint_nodes result as one line per node. Errors pass through unchanged."""
    nodes = result.get("nodes")
    if not isinstance(nodes, list) or result.get("success") is False or result.get("status") == "error":
        return result
    header = [f"{k}={_q(v)}" for k, v in result.items() if k not in ("nodes", "success")]
    header.append(f"shown={len(nodes)}")
    lines = [" ".join(header), LEGEND]
    for n in nodes:
        if not isinstance(n, dict):
            lines.append(_q(n))
            continue
        line = f'{n.get("node_id")} [{n.get("node_title", "")}] {n.get("node_class", "")}'
        extra = {k: v for k, v in n.items() if k not in _KNOWN_NODE_KEYS}
        if extra:
            line += " {" + ",".join(f"{k}={_q(v)}" for k, v in extra.items()) + "}"
        pins = n.get("pins")
        if is_pin_list(pins):
            line += " " + pins_to_text(pins)
        lines.append(line)
    return "\n".join(lines)
