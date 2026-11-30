"""
Asset edit tools. They change the asset in memory (undoable, marked modified) and never save it.
Only /Game assets. After an edit, compile any affected Blueprint with get_blueprint_compile_messages
and report the result; save only when the user asks (save_asset).
"""
from typing import Any, Dict
from mcp.server.fastmcp import FastMCP
from ..unreal_client import get_unreal_client


def register_asset_edit_tools(mcp: FastMCP):
    """Register asset edit tools."""

    @mcp.tool()
    def set_datatable_row(
        asset_path: str,
        row_name: str,
        values: Dict[str, Any]
    ) -> Dict[str, Any]:
        """Set fields on an EXISTING row of a DataTable. values maps field name -> new value, using the
        names shown in the editor (e.g. {"GameplayEffectTag": "Characters.Wasp.CC.Stun.Wall", "Value": -30}).
        Text is a string, enums take a name or display name, gameplay tags must be registered, structs take a
        JSON object. All-or-nothing: if any field fails, nothing changes. Returns old and new values per field.
        Does not save."""
        return get_unreal_client().execute_command("set_datatable_row", {
            "asset_path": asset_path,
            "row_name": row_name,
            "values": values
        })

    @mcp.tool()
    def set_asset_property(
        asset_path: str,
        property_path: str,
        value: Any,
        target: str = "auto"
    ) -> Dict[str, Any]:
        """Set one property on any /Game asset by path, e.g. "MaxHealth", "Stats.MaxHealth" or "Items[2].Name".
        For a Blueprint it edits the class defaults (target="auto"); target="asset" edits the Blueprint asset
        itself. Values: numbers, bools, strings, enums (name or display name), registered gameplay tags,
        asset paths for references, JSON objects for structs, arrays of those. Returns old_value and new_value.
        Does not save; compile the Blueprint (and check its children) afterwards."""
        return get_unreal_client().execute_command("set_asset_property", {
            "asset_path": asset_path,
            "property_path": property_path,
            "value": value,
            "target": target
        })
