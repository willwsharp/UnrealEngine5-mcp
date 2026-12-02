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
    def inspect_command(command: str, params: Dict[str, Any] = None) -> Dict[str, Any]:
        """Run any READ-ONLY plugin command by name, including ones added to the Unreal plugin after this
        server started (so new inspect commands work without a Python change or reconnecting the session).
        Only commands starting with get_, list_, find_ or search_ are accepted; anything else is refused.
        params is the command's JSON parameters, e.g. {"asset_path": "/Game/Niagara/Beams/NS_WindBeam"}."""
        if not command.startswith(("get_", "list_", "find_", "search_")):
            return {
                "status": "error",
                "error": "inspect_command only runs read-only commands (get_, list_, find_, search_). "
                         "Use the dedicated tool for '%s'." % command
            }
        return get_unreal_client().execute_command(command, params or {})

    @mcp.tool()
    def get_niagara_system(
        asset_path: str,
        max_depth: int = 3,
        renderer_detail: bool = False
    ) -> Dict[str, Any]:
        """Read a NiagaraSystem: for each emitter its name, enabled flag, sim target, renderers and the
        module stack per group (spawn/update/...) with each module's enabled flag, script and input
        overrides, plus module_input_values (the numbers set on module inputs, such as spawn rate and
        lifetime, named Constants.<Emitter>.<Module>.<Input>); plus the system's exposed user parameters.
        Renderers list just the assets they use (meshes, materials); renderer_detail=True returns all their
        changed properties instead (very long)."""
        return get_unreal_client().execute_command("get_niagara_system", {
            "asset_path": asset_path,
            "max_depth": max_depth,
            "renderer_detail": renderer_detail
        })

    @mcp.tool()
    def get_anim_state_machines(
        asset_path: str,
        graph_filter: str = "",
        include_state_contents: bool = True
    ) -> Dict[str, Any]:
        """Read an AnimBlueprint's state machines: every state/conduit (with the nodes it plays) and
        every transition (from, to, crossfade duration, blend mode, priority, and the nodes of its rule
        graph with their input pins). graph_filter is a substring of the state machine graph name."""
        return get_unreal_client().execute_command("get_anim_state_machines", {
            "asset_path": asset_path,
            "graph_filter": graph_filter,
            "include_state_contents": include_state_contents
        })

    @mcp.tool()
    def get_behavior_tree_graph(
        asset_path: str,
        properties: bool = True,
        max_depth: int = 20
    ) -> Dict[str, Any]:
        """Read a BehaviorTree from its editor graph (the source of truth), with a stable node_id on every node
        for the bt edit tools. Each node has kind (root, composite, task, decorator, service), class, title,
        its changed properties, and decorators / services / children (children in run order, left to right).
        properties=False leaves out the property values for a compact view."""
        return get_unreal_client().execute_command("get_behavior_tree_graph", {
            "asset_path": asset_path,
            "properties": properties,
            "max_depth": max_depth
        })

    @mcp.tool()
    def get_asset_references(
        asset_path: str,
        direction: str = "both",
        include_engine: bool = False,
        limit: int = 200
    ) -> Dict[str, Any]:
        """List what references an asset (referenced_by) and what it references (uses), by package, with the
        asset class and whether the link is hard (loads with it) or soft. direction: both, referencers or
        dependencies. Reads the on-disk asset registry, so unsaved edits are not reflected."""
        return get_unreal_client().execute_command("get_asset_references", {
            "asset_path": asset_path,
            "direction": direction,
            "include_engine": include_engine,
            "limit": limit
        })

    @mcp.tool()
    def get_anim_asset(asset_path: str) -> Dict[str, Any]:
        """Read an animation asset: AnimSequence/Montage notifies (name, time, duration, class); Montage
        slots with their segments, sections and blend times; BlendSpace/AimOffset axes (name, min, max, grid)
        and samples (animation and position)."""
        return get_unreal_client().execute_command("get_anim_asset", {"asset_path": asset_path})

    @mcp.tool()
    def get_widget_tree(
        asset_path: str,
        detail: bool = False,
        max_depth: int = 20
    ) -> Dict[str, Any]:
        """Read a Widget Blueprint's designer tree as a nested list: each widget's name, class, visibility,
        whether it is a variable, its text (TextBlocks) and its children, plus the designer bindings
        (widget property -> function). Nested widget Blueprints show as their class (e.g. WBP_Text_C).
        detail=True adds each widget's changed properties and slot settings (padding, alignment, size)."""
        return get_unreal_client().execute_command("get_widget_tree", {
            "asset_path": asset_path,
            "detail": detail,
            "max_depth": max_depth
        })

    @mcp.tool()
    def get_blackboard(asset_path: str) -> Dict[str, Any]:
        """Read a Blackboard asset: parent and keys with their types."""
        return get_unreal_client().execute_command("get_blackboard", {
            "asset_path": asset_path
        })

    @mcp.tool()
    def get_blueprint_components(
        asset_path: str,
        property_filter: str = "",
        max_depth: int = 3
    ) -> Dict[str, Any]:
        """Read a Blueprint's components with the values that differ from their defaults:
        components added in the Blueprint (and its Blueprint parents) plus the native components
        on the class defaults (Mesh, Capsule, CharacterMovement...). Does not include overrides
        that a child Blueprint makes to a parent Blueprint's added components."""
        return get_unreal_client().execute_command("get_blueprint_components", {
            "asset_path": asset_path,
            "property_filter": property_filter,
            "max_depth": max_depth
        })

    @mcp.tool()
    def get_runtime_state(
        actor_filter: str = "",
        component_filter: str = "",
        property_filter: str = "",
        limit: int = 10,
        max_depth: int = 3
    ) -> Dict[str, Any]:
        """Read LIVE values from the running Play-In-Editor world (errors if not playing).
        actor_filter matches actor label or class name. With only actor_filter you get names,
        classes and locations. Add property_filter (substring of a property name, e.g. 'Health')
        to read actor properties and those of matching components; component_filter narrows
        which components are read (e.g. 'CharacterStats')."""
        return get_unreal_client().execute_command("get_runtime_state", {
            "actor_filter": actor_filter,
            "component_filter": component_filter,
            "property_filter": property_filter,
            "limit": limit,
            "max_depth": max_depth
        })

    @mcp.tool()
    def get_editor_log(lines: int = 100, contains: str = "") -> Dict[str, Any]:
        """Tail the editor's Output Log file. contains: case-insensitive substring filter
        (e.g. 'Error', 'LogBlueprintUserMessages', 'Automation')."""
        return get_unreal_client().execute_command("get_editor_log", {
            "lines": lines,
            "contains": contains
        })

    @mcp.tool()
    def pie_start(ignore_compile_errors: bool = False) -> Dict[str, Any]:
        """Start a Play-In-Editor session (changes editor state; no assets are edited or saved).
        Starts on the next editor tick; poll pie_status. In the normal (windowed) editor this refuses
        while any /Game Blueprint has compile errors, because Unreal would show a modal dialog that freezes
        the editor; use a headless editor for play tests, fix the errors, or pass ignore_compile_errors=True."""
        return get_unreal_client().execute_command("pie_start", {
            "ignore_compile_errors": ignore_compile_errors
        })

    @mcp.tool()
    def pie_stop() -> Dict[str, Any]:
        """End the Play-In-Editor session."""
        return get_unreal_client().execute_command("pie_stop", {})

    @mcp.tool()
    def pie_status() -> Dict[str, Any]:
        """Whether a Play-In-Editor session is running or queued."""
        return get_unreal_client().execute_command("pie_status", {})

    @mcp.tool()
    def save_asset(asset_path: str) -> Dict[str, Any]:
        """Save ONE /Game asset to disk (e.g. a Blueprint after editing it through the other tools).
        asset_path: /Game/Folder/AssetName (the .Name suffix is optional). Nothing else is saved.
        Refuses during a play session. Saved files then show as modified in version control."""
        return get_unreal_client().execute_command("save_asset", {"asset_path": asset_path})

    @mcp.tool()
    def open_level(level_path: str, force: bool = False) -> Dict[str, Any]:
        """Open a /Game map in the editor (e.g. /Game/Tests/FTM_StatsEffects), so the level tools
        (search_actors, delete_actor, ...) work on it. Refuses while the current level has unsaved
        changes unless force=True, which discards them. Use save_asset on the map to save it."""
        return get_unreal_client().execute_command("open_level", {"level_path": level_path, "force": force})

    @mcp.tool()
    def editor_quit(force: bool = False) -> Dict[str, Any]:
        """Exit the editor (a headless editor has no window to close). Refuses while /Game packages are
        unsaved unless force=True, which discards those changes."""
        return get_unreal_client().execute_command("editor_quit", {"force": force})

    @mcp.tool()
    def get_blueprint_compile_messages(blueprint_name: str, blueprint_path: str) -> Dict[str, Any]:
        """Compile a Blueprint IN MEMORY (nothing is saved) and return its errors and warnings.
        blueprint_path is the folder, like the other Blueprint tools. The Blueprint may then show
        as modified in the editor; do not save it unless that is intended."""
        return get_unreal_client().execute_command("get_blueprint_compile_messages", {
            "blueprint_name": blueprint_name,
            "blueprint_path": blueprint_path
        })
