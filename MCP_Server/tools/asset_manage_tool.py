"""
Asset management tools: duplicate, rename/move and delete /Game assets. rename and delete change files on disk, so
they only report what they would do (including which assets reference the target) until apply=true.
"""
from typing import Any, Dict
from mcp.server.fastmcp import FastMCP
from ..unreal_client import get_unreal_client


def register_asset_manage_tools(mcp: FastMCP):
    """Register asset management tools."""

    @mcp.tool()
    def duplicate_asset(source_path: str, dest_path: str) -> Dict[str, Any]:
        """Copy an asset to dest_path (the full new path, e.g. /Game/Folder/NewName). The copy exists in memory only
        and is not saved."""
        return get_unreal_client().execute_command("duplicate_asset", {"source_path": source_path, "dest_path": dest_path})

    @mcp.tool()
    def rename_asset(source_path: str, dest_path: str, apply: bool = False) -> Dict[str, Any]:
        """Rename or move an asset (dest_path is the full new path). Writes to disk: the renamed asset is saved, a
        redirector is left, and the assets that reference it may be saved to fix them, so by default this only reports what it would do and which assets
        reference it. Pass apply=true to do it."""
        return get_unreal_client().execute_command("rename_asset", {"source_path": source_path, "dest_path": dest_path, "apply": apply})

    @mcp.tool()
    def move_asset(source_path: str, dest_path: str, apply: bool = False) -> Dict[str, Any]:
        """Same as rename_asset: move an asset to dest_path (the full new path including the asset name)."""
        return get_unreal_client().execute_command("move_asset", {"source_path": source_path, "dest_path": dest_path, "apply": apply})

    @mcp.tool()
    def delete_asset(asset_path: str, force: bool = False, apply: bool = False) -> Dict[str, Any]:
        """Delete an asset (removes its file from disk). Refuses while other assets reference it unless force=true,
        and by default only reports what it would do. Pass apply=true to do it."""
        return get_unreal_client().execute_command("delete_asset", {"asset_path": asset_path, "force": force, "apply": apply})
