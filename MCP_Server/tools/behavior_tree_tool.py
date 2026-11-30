"""
Behavior Tree edit tools. They edit the tree's editor graph (the source of truth) and rebuild the runtime tree from
it, in memory and undoable; nothing is saved. Read the tree with get_behavior_tree_graph first: it gives each node a
node_id that these tools take. After an edit, check the result with get_behavior_tree_graph (or get_behavior_tree).
"""
from typing import Any, Dict
from mcp.server.fastmcp import FastMCP
from ..unreal_client import get_unreal_client


def register_behavior_tree_tools(mcp: FastMCP):
    """Register Behavior Tree edit tools."""

    @mcp.tool()
    def set_bt_node_property(
        asset_path: str,
        node_id: str,
        property_name: str,
        value: Any
    ) -> Dict[str, Any]:
        """Set a property on a behavior tree node (task, composite, decorator or service). property_name can be a
        dotted path through struct fields, e.g. WaitTime or BlackboardKey.SelectedKeyName. Returns old and new
        values. Does not save."""
        return get_unreal_client().execute_command("set_bt_node_property", {
            "asset_path": asset_path,
            "node_id": node_id,
            "property_name": property_name,
            "value": value
        })

    @mcp.tool()
    def add_bt_node(
        asset_path: str,
        node_class: str,
        parent_id: str = "",
        index: int = -1
    ) -> Dict[str, Any]:
        """Add a node to a behavior tree. node_class is a class name (BTComposite_Sequence, BTComposite_Selector,
        BTTask_Wait, BTTask_MoveTo, BTDecorator_Loop, BTService_DefaultFocus, ...) or a Blueprint node class path
        ending in _C. Composites and tasks are added as children of parent_id at position index (-1 = last); an
        empty parent_id adds the first child of the root. Decorators and services attach to parent_id (required).
        Returns the new node_id. Does not save."""
        return get_unreal_client().execute_command("add_bt_node", {
            "asset_path": asset_path,
            "node_class": node_class,
            "parent_id": parent_id,
            "index": index
        })

    @mcp.tool()
    def remove_bt_node(asset_path: str, node_id: str) -> Dict[str, Any]:
        """Remove a node from a behavior tree. Refuses the root and any composite that still has children
        (remove those first). Decorators and services are removed from the node they are on. Does not save."""
        return get_unreal_client().execute_command("remove_bt_node", {
            "asset_path": asset_path,
            "node_id": node_id
        })
