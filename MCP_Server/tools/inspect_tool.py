"""
Read-only inspection tools: values the graph readers cannot see.
None of these tools modify any asset.
"""
from typing import Any, Dict
from mcp.server.fastmcp import FastMCP
from ..unreal_client import get_unreal_client


def register_inspect_tools(mcp: FastMCP):
    """Register read-only inspection tools."""

    @mcp.tool()
    def get_asset_properties(
        asset_path: str,
        target: str = "auto",
        changed_only: bool = True,
        property_filter: str = "",
        max_depth: int = 5
    ) -> Dict[str, Any]:
        """Read property values of any asset (data asset, input mapping context, widget, etc.).
        asset_path: e.g. /Game/DataAssets/DA_HeroAbilities (the .Name suffix is optional).
        For a Blueprint, target='defaults' (the default for Blueprints) returns its CLASS DEFAULTS
        (e.g. a GameMode's DefaultPawnClass); target='asset' returns the Blueprint asset object itself.
        changed_only=True lists only values that differ from the parent class defaults.
        Enum values show as 'Display Name [InternalName]'. Gameplay tags show as plain strings.
        property_filter: case-insensitive substring of the property name."""
        return get_unreal_client().execute_command("get_asset_properties", {
            "asset_path": asset_path,
            "target": target,
            "changed_only": changed_only,
            "property_filter": property_filter,
            "max_depth": max_depth
        })

    @mcp.tool()
    def get_datatable_rows(
        asset_path: str,
        row_filter: str = "",
        limit: int = 100,
        offset: int = 0,
        max_depth: int = 5
    ) -> Dict[str, Any]:
        """Read the rows of a DataTable with their field values. row_filter is a case-insensitive
        substring of the row name. Use limit/offset to page; check total_rows and matched."""
        return get_unreal_client().execute_command("get_datatable_rows", {
            "asset_path": asset_path,
            "row_filter": row_filter,
            "limit": limit,
            "offset": offset,
            "max_depth": max_depth
        })

    @mcp.tool()
    def find_blueprint_usages(
        kind: str,
        name: str,
        path_filter: str = "/Game",
        owner_class: str = "",
        limit: int = 100,
        max_blueprints: int = 1000,
        start_index: int = 0
    ) -> Dict[str, Any]:
        """Call-site search across Blueprint graphs (loads the Blueprints under path_filter).
        kind: 'call_function' (calls of a function; owner_class optionally narrows by class name),
        'variable' (gets and sets), 'event' (custom event or event override definitions),
        'cast' (casts to a class), 'node_title' (substring of the node title).
        Returns blueprint, graph, node_id and node_title per hit. The scan stops after about 20 seconds;
        if 'truncated' is true, call again with start_index=next_start_index to continue (accumulate hits).
        Does not see inside macro internals."""
        return get_unreal_client().execute_command("find_blueprint_usages", {
            "kind": kind,
            "name": name,
            "path_filter": path_filter,
            "owner_class": owner_class,
            "limit": limit,
            "max_blueprints": max_blueprints,
            "start_index": start_index
        })

    @mcp.tool()
    def get_world_settings() -> Dict[str, Any]:
        """For the currently open level: the GameMode override, the project's global default GameMode
        and default map (and whether they exist), the effective GameMode and its default pawn,
        controller, HUD and state classes, plus changed WorldSettings properties."""
        return get_unreal_client().execute_command("get_world_settings", {})

    @mcp.tool()
    def get_behavior_tree(asset_path: str, max_depth: int = 12) -> Dict[str, Any]:
        """Read a BehaviorTree: blackboard, root decorators, and the full node tree
        (composites, tasks, decorators, services) with each node's changed properties."""
        return get_unreal_client().execute_command("get_behavior_tree", {
            "asset_path": asset_path,
            "max_depth": max_depth
        })

    @mcp.tool()
    def get_blackboard(asset_path: str) -> Dict[str, Any]:
        """Read a Blackboard asset: parent and keys with their types."""
        return get_unreal_client().execute_command("get_blackboard", {
            "asset_path": asset_path
        })
