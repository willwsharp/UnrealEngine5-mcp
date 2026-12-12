"""
Widget Blueprint edit tools. They change the Widget Blueprint in memory (undoable, marked modified)
and never save it. After any edit, compile with get_blueprint_compile_messages and report the result.
Read widgets with get_widget_tree first.
"""
from typing import Any, Dict, List
from mcp.server.fastmcp import FastMCP
from ..unreal_client import get_unreal_client


def register_widget_tools(mcp: FastMCP):
    """Register Widget Blueprint edit tools."""

    @mcp.tool()
    def set_widget_property(
        blueprint_name: str,
        blueprint_path: str,
        widget_name: str,
        property_name: str,
        value: Any
    ) -> Dict[str, Any]:
        """Set a property on a widget in a Widget Blueprint's designer tree (Text, Visibility, ...).
        blueprint_path is the FOLDER (e.g. /Game/UI/Debug/), blueprint_name the asset name.
        Returns old_value and new_value. Does not save."""
        return get_unreal_client().execute_command("set_widget_property", {
            "blueprint_name": blueprint_name,
            "blueprint_path": blueprint_path,
            "widget_name": widget_name,
            "property_name": property_name,
            "value": value
        })

    @mcp.tool()
    def set_widget_slot_property(
        blueprint_name: str,
        blueprint_path: str,
        widget_name: str,
        property_name: str,
        value: Any
    ) -> Dict[str, Any]:
        """Set a property on a widget's SLOT (padding, alignment, size, ...), i.e. how its parent panel
        lays it out. The root widget has no slot. Returns old_value and new_value. Does not save."""
        return get_unreal_client().execute_command("set_widget_slot_property", {
            "blueprint_name": blueprint_name,
            "blueprint_path": blueprint_path,
            "widget_name": widget_name,
            "property_name": property_name,
            "value": value
        })

    @mcp.tool()
    def add_widget(
        blueprint_name: str,
        blueprint_path: str,
        widget_class: str,
        widget_name: str,
        parent_name: str = "",
        is_variable: bool = False
    ) -> Dict[str, Any]:
        """Add a widget to a Widget Blueprint. widget_class is a UMG class name (TextBlock, Button, Image,
        VerticalBox, ...) or a widget Blueprint class path (/Game/UI/.../WBP_X.WBP_X_C). parent_name is the
        panel to add it under; leave it empty only to set the root of an empty tree. Does not save."""
        return get_unreal_client().execute_command("add_widget", {
            "blueprint_name": blueprint_name,
            "blueprint_path": blueprint_path,
            "widget_class": widget_class,
            "widget_name": widget_name,
            "parent_name": parent_name,
            "is_variable": is_variable
        })

    @mcp.tool()
    def remove_widget(
        blueprint_name: str,
        blueprint_path: str,
        widget_name: str
    ) -> Dict[str, Any]:
        """Remove a widget from a Widget Blueprint. Refuses the root widget and any panel that still has
        children (remove those first). Does not save."""
        return get_unreal_client().execute_command("remove_widget", {
            "blueprint_name": blueprint_name,
            "blueprint_path": blueprint_path,
            "widget_name": widget_name
        })

    @mcp.tool()
    def move_widget(
        blueprint_name: str,
        blueprint_path: str,
        widget_name: str,
        new_parent_name: str,
        index: int = -1
    ) -> Dict[str, Any]:
        """Move a widget (with its children) under another panel, optionally at a position (index; -1 = end).
        Refuses the root widget and moves into the widget's own children. Does not save."""
        return get_unreal_client().execute_command("move_widget", {
            "blueprint_name": blueprint_name,
            "blueprint_path": blueprint_path,
            "widget_name": widget_name,
            "new_parent_name": new_parent_name,
            "index": index
        })

    @mcp.tool()
    def add_widget_animation(
        blueprint_name: str,
        blueprint_path: str,
        animation_name: str,
        length: float,
        tracks: List[Dict[str, Any]],
        append_to_existing: bool = False
    ) -> Dict[str, Any]:
        """Add a UMG animation (UWidgetAnimation with a MovieScene) to a Widget Blueprint, bound to widgets by name.
        length is in seconds. tracks is a list of {widget_name, property, keys, interpolation?}:
        property is translation_x, translation_y, scale (both axes), scale_x, scale_y, rotation or opacity
        (RenderTransform.Translation.X, RenderOpacity, ... also work); keys is a list of {time, value} with
        increasing times between 0 and length; interpolation is "linear" (default) or "ease_out" (cubic ease out
        between keys, built from extra linear keys). Several tracks on one widget share one binding.
        Example: [{"widget_name": "RootBox", "property": "translation_x", "interpolation": "ease_out",
        "keys": [{"time": 0, "value": 400}, {"time": 0.25, "value": 0}]}]. append_to_existing=True adds the keys to tracks of an existing animation of that name (creating a missing
        track, keeping the animation length); without it an existing name is an error. Marks the Blueprint modified.
        Does not save."""
        return get_unreal_client().execute_command("add_widget_animation", {
            "blueprint_name": blueprint_name,
            "blueprint_path": blueprint_path,
            "animation_name": animation_name,
            "length": length,
            "tracks": tracks,
            "append_to_existing": append_to_existing
        })
