"""
Structural edits the node tools cannot do: add, delete and rename function graphs, add function pins, create and extend user enums.
All edits are in memory only (nothing is saved). Compile the Blueprint afterwards.
Type strings match add_blueprint_variable: Boolean, Integer, Float, Double, String, Name, Text, GameplayTag, Object,
Class, Enum, Struct. Object/Class sub_type can be a class name or a /Game Blueprint path. Enum sub_type is a /Game
enum path.
"""
from typing import Any, Dict, List, Literal, Optional
from mcp.server.fastmcp import FastMCP
from ..unreal_client import get_unreal_client


def register_graph_struct_tools(mcp: FastMCP):
    """Register function-graph and enum structure tools."""

    @mcp.tool()
    def add_function_graph(
        blueprint_name: str,
        blueprint_path: str,
        function_name: str,
        inputs: Optional[List[Dict[str, Any]]] = None,
        outputs: Optional[List[Dict[str, Any]]] = None,
    ) -> Dict[str, Any]:
        """Add a new function to a Blueprint. inputs/outputs are lists of {name, type, sub_type?, is_array?}.
        Returns the entry node id (and the result node id when there are outputs). Outputs create a Return node;
        you connect exec and data pins with connect_blueprint_nodes."""
        params: Dict[str, Any] = {
            "blueprint_name": blueprint_name,
            "blueprint_path": blueprint_path,
            "function_name": function_name,
        }
        if inputs:
            params["inputs"] = inputs
        if outputs:
            params["outputs"] = outputs
        return get_unreal_client().execute_command("add_function_graph", params)

    @mcp.tool()
    def delete_function_graph(
        blueprint_name: str,
        blueprint_path: str,
        graph_name: str,
    ) -> Dict[str, Any]:
        """Delete a function graph from a Blueprint by name. Refuses the EventGraph, macros and dispatcher
        signature graphs. Not saved. Use list_graphs to see names."""
        return get_unreal_client().execute_command("delete_function_graph", {
            "blueprint_name": blueprint_name,
            "blueprint_path": blueprint_path,
            "graph_name": graph_name,
        })

    @mcp.tool()
    def rename_function_graph(
        blueprint_name: str,
        blueprint_path: str,
        graph_name: str,
        new_name: str,
    ) -> Dict[str, Any]:
        """Rename a user function graph. Call nodes that use it are updated. Not saved; compile afterwards."""
        return get_unreal_client().execute_command("rename_function_graph", {
            "blueprint_name": blueprint_name,
            "blueprint_path": blueprint_path,
            "graph_name": graph_name,
            "new_name": new_name,
        })

    @mcp.tool()
    def add_function_pin(
        blueprint_name: str,
        blueprint_path: str,
        graph_name: str,
        direction: Literal["input", "output"],
        pin_name: str,
        pin_type: str,
        sub_type: Optional[str] = None,
        is_array: bool = False,
    ) -> Dict[str, Any]:
        """Add a typed input or output parameter to an existing function graph (creates the Return node for the
        first output)."""
        params: Dict[str, Any] = {
            "blueprint_name": blueprint_name,
            "blueprint_path": blueprint_path,
            "graph_name": graph_name,
            "direction": direction,
            "pin_name": pin_name,
            "pin_type": pin_type,
            "is_array": is_array,
        }
        if sub_type:
            params["sub_type"] = sub_type
        return get_unreal_client().execute_command("add_function_pin", params)

    @mcp.tool()
    def create_user_enum(asset_path: str, entries: Optional[List[str]] = None) -> Dict[str, Any]:
        """Create a new UserDefinedEnum at asset_path (/Game/Folder/Name) with the given display names. In memory
        only, not saved."""
        params: Dict[str, Any] = {"asset_path": asset_path}
        if entries:
            params["entries"] = entries
        return get_unreal_client().execute_command("create_user_enum", params)

    @mcp.tool()
    def add_enum_entry(asset_path: str, display_name: str = "") -> Dict[str, Any]:
        """Append an entry to an existing UserDefinedEnum and give it display_name. Appending keeps existing
        values unchanged. In memory only, not saved. Returns all entries."""
        return get_unreal_client().execute_command("add_enum_entry", {"asset_path": asset_path, "display_name": display_name})

    @mcp.tool()
    def add_event_dispatcher(
        blueprint_name: str,
        blueprint_path: str,
        dispatcher_name: str,
        inputs: Optional[List[Dict[str, Any]]] = None,
    ) -> Dict[str, Any]:
        """Add an event dispatcher (multicast delegate variable plus signature graph) to a Blueprint.
        inputs is a list of {name, type, sub_type?, is_array?} like add_function_graph. An Object sub_type may be
        the Blueprint's own generated class (e.g. WBP_X_C). Returns the signature graph name and entry node id.
        In memory only, not saved. Compile afterwards."""
        params: Dict[str, Any] = {
            "blueprint_name": blueprint_name,
            "blueprint_path": blueprint_path,
            "dispatcher_name": dispatcher_name,
        }
        if inputs:
            params["inputs"] = inputs
        return get_unreal_client().execute_command("add_event_dispatcher", params)
