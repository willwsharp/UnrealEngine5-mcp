"""
Material graph tools. Edits are in memory and undoable; nothing is saved. Read the graph with get_material_graph
first: it gives every expression an expression_id that the other tools take. Recompile once after a batch of edits.
"""
from typing import Any, Dict, Optional
from mcp.server.fastmcp import FastMCP
from ..unreal_client import get_unreal_client


def register_material_graph_tools(mcp: FastMCP):
    """Register material graph tools."""

    @mcp.tool()
    def get_material_graph(asset_path: str) -> Dict[str, Any]:
        """Read a Material's graph: every expression (id, class, position, outputs, inputs and what feeds each,
        editable properties) and which expression drives each material property (BaseColor, Roughness, ...)."""
        return get_unreal_client().execute_command("get_material_graph", {"asset_path": asset_path})

    @mcp.tool()
    def add_material_expression(
        asset_path: str,
        expression_class: str,
        x: int = 0,
        y: int = 0,
        properties: Optional[Dict[str, Any]] = None
    ) -> Dict[str, Any]:
        """Add an expression to a Material. expression_class is e.g. Constant, Constant3Vector, Multiply, Add,
        Lerp, ScalarParameter, VectorParameter, TextureSample, TextureCoordinate (the MaterialExpression prefix is
        optional). properties sets values at creation (e.g. {"R": 0.5} or {"ParameterName": "Tint"}). Returns the
        expression_id. Does not save."""
        return get_unreal_client().execute_command("add_material_expression", {
            "asset_path": asset_path, "expression_class": expression_class, "x": x, "y": y, "properties": properties or {}
        })

    @mcp.tool()
    def delete_material_expression(asset_path: str, expression_id: str) -> Dict[str, Any]:
        """Remove an expression from a Material (connections to it are cleared). Does not save."""
        return get_unreal_client().execute_command("delete_material_expression", {"asset_path": asset_path, "expression_id": expression_id})

    @mcp.tool()
    def set_material_expression_property(asset_path: str, expression_id: str, property_name: str, value: Any) -> Dict[str, Any]:
        """Set a property on a Material expression (e.g. R on a Constant, DefaultValue/ParameterName on a parameter,
        Texture on a TextureSample). Returns old and new values. Does not save."""
        return get_unreal_client().execute_command("set_material_expression_property", {
            "asset_path": asset_path, "expression_id": expression_id, "property_name": property_name, "value": value
        })

    @mcp.tool()
    def connect_material_expressions(asset_path: str, from_id: str, to_id: str, from_output: str = "", to_input: str = "") -> Dict[str, Any]:
        """Wire one expression's output into another's input. Empty from_output / to_input mean the first. On a
        mismatch the error lists the valid input and output names. Does not save."""
        return get_unreal_client().execute_command("connect_material_expressions", {
            "asset_path": asset_path, "from_id": from_id, "to_id": to_id, "from_output": from_output, "to_input": to_input
        })

    @mcp.tool()
    def connect_material_property(asset_path: str, property: str, from_id: str = "", from_output: str = "") -> Dict[str, Any]:
        """Wire an expression's output to a material property (BaseColor, Metallic, Specular, Roughness,
        EmissiveColor, Opacity, OpacityMask, Normal, WorldPositionOffset, AmbientOcclusion, ...). An empty from_id
        clears the property. Does not save."""
        return get_unreal_client().execute_command("connect_material_property", {
            "asset_path": asset_path, "property": property, "from_id": from_id, "from_output": from_output
        })

    @mcp.tool()
    def recompile_material(asset_path: str) -> Dict[str, Any]:
        """Recompile a Material's shaders after edits (slow, so do it once after a batch). Does not save."""
        return get_unreal_client().execute_command("recompile_material", {"asset_path": asset_path})

    @mcp.tool()
    def set_material_instance_parent(asset_path: str, parent_path: str) -> Dict[str, Any]:
        """Set the parent material (or instance) of a Material Instance Constant. Does not save."""
        return get_unreal_client().execute_command("set_material_instance_parent", {"asset_path": asset_path, "parent_path": parent_path})

    @mcp.tool()
    def set_material_instance_parameter(asset_path: str, parameter_name: str, kind: str, value: Any) -> Dict[str, Any]:
        """Set a parameter on a Material Instance Constant. kind is scalar (number), vector ([r,g,b,a]), texture
        (a /Game texture path) or switch (bool). Does not save."""
        return get_unreal_client().execute_command("set_material_instance_parameter", {
            "asset_path": asset_path, "parameter_name": parameter_name, "kind": kind, "value": value
        })
