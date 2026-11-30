"""
General-purpose tools that reach most of the editor through reflection. They keep the plugin's rules:
/Game assets only, nothing is saved (save only when the user asks, with save_asset), and a deny list blocks
saving, deleting, quitting, console commands and scripting. Ask the user before changing a real asset.
"""
from typing import Any, Dict, Optional
from mcp.server.fastmcp import FastMCP
from ..unreal_client import get_unreal_client


def register_generic_tools(mcp: FastMCP):
    """Register the general-purpose reflection tools."""

    @mcp.tool()
    def create_asset(
        asset_path: str,
        asset_class: str,
        factory_class: str = "",
        factory_properties: Optional[Dict[str, Any]] = None
    ) -> Dict[str, Any]:
        """Create a new asset of any class through the engine's own factory, under /Game, in memory only
        (it is not saved). asset_path is /Game/Folder/AssetName. asset_class is a class name such as
        DataTable, WidgetBlueprint, Blueprint, DataAsset, Material, Texture2D. factory_properties are the
        factory's settings, e.g. {"ParentClass": "/Script/UMG.UserWidget"} for a widget Blueprint or
        {"Struct": "/Game/Structs/MyRow.MyRow"} for a DataTable. Refuses if the asset already exists."""
        return get_unreal_client().execute_command("create_asset", {
            "asset_path": asset_path,
            "asset_class": asset_class,
            "factory_class": factory_class,
            "factory_properties": factory_properties or {}
        })

    @mcp.tool()
    def call_function(
        target: str,
        function_name: str,
        args: Optional[Dict[str, Any]] = None
    ) -> Dict[str, Any]:
        """Call any reflected function with typed arguments, and get its return value and out parameters.
        target is one of: an object path (/Game/Folder/Asset.Asset), a static library class path
        (/Script/UnrealEd.EditorAssetLibrary), or a live editor subsystem (subsystem:/Script/UnrealEd.EditorActorSubsystem).
        Use get_class_functions to list a class's functions. args maps parameter name -> value (numbers,
        bools, strings, enums by name, asset paths for references, JSON objects for structs, arrays).
        Blocked: saving, deleting, quitting, console commands and scripting (use the dedicated tools).
        Some functions change assets; ask the user first, and compile affected Blueprints afterwards."""
        return get_unreal_client().execute_command("call_function", {
            "target": target,
            "function_name": function_name,
            "args": args or {}
        })
