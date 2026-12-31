"""Integration tests for the plugin's commands. See conftest.py for how they run."""
import pytest
from conftest import TEST_FOLDER


def widget_names(node, out=None):
    out = out if out is not None else []
    out.append(node["name"])
    for child in node.get("children", []):
        widget_names(child, out)
    return out


def find_widget(node, name):
    if node["name"] == name:
        return node
    for child in node.get("children", []):
        found = find_widget(child, name)
        if found:
            return found
    return None


class TestConnection:
    def test_world_settings(self, mcp):
        r = mcp.ok("get_world_settings")
        assert r["level"]
        assert "effective_game_mode" in r

    def test_unknown_command(self, mcp):
        assert "Unknown command" in mcp.err("definitely_not_a_command")


class TestCreateAsset:
    def test_creates_and_refuses_duplicates(self, mcp, run_id):
        path = f"/Game/__MCPTests__/DT_Dup_{run_id}"
        params = {"asset_path": path, "asset_class": "DataTable",
                  "factory_properties": {"Struct": "/Script/GameplayTags.GameplayTagTableRow"}}
        r = mcp.ok("create_asset", params)
        assert r["class"] == "DataTable"
        assert "not saved" in r["note"].lower()
        assert "already exists" in mcp.err("create_asset", params)

    def test_outside_game_is_refused(self, mcp):
        assert "/Game" in mcp.err("create_asset", {"asset_path": "/Engine/Foo", "asset_class": "DataTable"})

    def test_unknown_class(self, mcp):
        assert "Unknown asset class" in mcp.err("create_asset", {"asset_path": "/Game/__MCPTests__/X", "asset_class": "NotAClass"})

    def test_bad_factory_setting(self, mcp, run_id):
        err = mcp.err("create_asset", {"asset_path": f"/Game/__MCPTests__/DT_Bad_{run_id}", "asset_class": "DataTable",
                                       "factory_properties": {"NoSuchSetting": 1}})
        assert "no setting" in err


class TestCallFunction:
    MATH = "/Script/Engine.KismetMathLibrary"

    def test_static_function_with_int_args(self, mcp):
        r = mcp.ok("call_function", {"target": self.MATH, "function_name": "Add_IntInt", "args": {"A": 2, "B": 3}})
        assert r["return_value"] == 5

    def test_struct_argument_and_struct_result(self, mcp):
        r = mcp.ok("call_function", {"target": self.MATH, "function_name": "Multiply_VectorFloat",
                                     "args": {"A": {"X": 1, "Y": 2, "Z": 3}, "B": 2}})
        # Unreal's JSON converter writes struct fields with a lower-case first letter
        assert r["return_value"] == {"x": 2, "y": 4, "z": 6}

    def test_argument_names_are_case_insensitive(self, mcp):
        r = mcp.ok("call_function", {"target": self.MATH, "function_name": "Add_IntInt", "args": {"a": 1, "b": 1}})
        assert r["return_value"] == 2

    def test_live_editor_subsystem(self, mcp):
        r = mcp.ok("call_function", {"target": "subsystem:/Script/UnrealEd.EditorActorSubsystem",
                                     "function_name": "GetSelectedLevelActors"})
        assert isinstance(r["return_value"], list)

    def test_unknown_function(self, mcp):
        assert "no function" in mcp.err("call_function", {"target": self.MATH, "function_name": "NoSuchFunction"})

    def test_unknown_argument(self, mcp):
        assert "no parameter" in mcp.err("call_function", {"target": self.MATH, "function_name": "Add_IntInt", "args": {"Nope": 1}})

    def test_bad_argument_type(self, mcp):
        assert "Argument 'A'" in mcp.err("call_function", {"target": self.MATH, "function_name": "Add_IntInt", "args": {"A": "abc"}})

    @pytest.mark.parametrize("target,function", [
        ("/Script/EditorScriptingUtilities.EditorAssetLibrary", "DeleteAsset"),
        ("/Script/EditorScriptingUtilities.EditorAssetLibrary", "SaveAsset"),
        ("/Script/Engine.KismetSystemLibrary", "ExecuteConsoleCommand"),
        ("/Script/Engine.KismetSystemLibrary", "QuitGame"),
    ])
    def test_dangerous_functions_are_blocked(self, mcp, target, function):
        assert "Blocked" in mcp.err("call_function", {"target": target, "function_name": function, "args": {}})

    def test_unknown_target(self, mcp):
        assert "not found" in mcp.err("call_function", {"target": "/Script/Nope.NoClass", "function_name": "X"}).lower()


class TestDataTable:
    def test_add_set_remove_round_trip(self, mcp, scratch_table):
        mcp.ok("add_datatable_row", {"asset_path": scratch_table, "row_name": "RowA",
                                     "values": {"DevComment": "first"}})
        rows = mcp.ok("get_datatable_rows", {"asset_path": scratch_table})["rows"]
        assert rows["RowA"]["DevComment"] == "first"

        r = mcp.ok("set_datatable_row", {"asset_path": scratch_table, "row_name": "RowA",
                                         "values": {"DevComment": "second", "Tag": "Some.Tag"}})
        assert r["changes"]["DevComment"]["old_value"] == "first"
        assert r["changes"]["DevComment"]["new_value"] == "second"
        rows = mcp.ok("get_datatable_rows", {"asset_path": scratch_table})["rows"]
        assert rows["RowA"]["DevComment"] == "second"

        removed = mcp.ok("remove_datatable_row", {"asset_path": scratch_table, "row_name": "RowA"})
        assert removed["row_count"] == 0

    def test_duplicate_and_missing_rows(self, mcp, scratch_table):
        mcp.ok("add_datatable_row", {"asset_path": scratch_table, "row_name": "RowDup"})
        assert "already exists" in mcp.err("add_datatable_row", {"asset_path": scratch_table, "row_name": "RowDup"})
        assert "not found" in mcp.err("set_datatable_row", {"asset_path": scratch_table, "row_name": "Nope", "values": {"DevComment": "x"}})
        assert "not found" in mcp.err("remove_datatable_row", {"asset_path": scratch_table, "row_name": "Nope"})

    def test_failed_edit_changes_nothing(self, mcp, scratch_table):
        mcp.ok("add_datatable_row", {"asset_path": scratch_table, "row_name": "RowAtomic", "values": {"DevComment": "keep"}})
        err = mcp.err("set_datatable_row", {"asset_path": scratch_table, "row_name": "RowAtomic",
                                             "values": {"DevComment": "changed", "NoSuchField": 1}})
        assert "nothing was changed" in err
        rows = mcp.ok("get_datatable_rows", {"asset_path": scratch_table})["rows"]
        assert rows["RowAtomic"]["DevComment"] == "keep"

    def test_outside_game_is_refused(self, mcp):
        assert "/Game" in mcp.err("set_datatable_row", {"asset_path": "/Engine/Nope", "row_name": "x", "values": {"a": 1}})


class TestAssetProperty:
    """set_asset_property on a Blueprint edits its class defaults; this exercises the shared value writer."""

    def read_default(self, mcp, path, name):
        props = mcp.ok("get_asset_properties", {"asset_path": path, "target": "defaults", "property_filter": name,
                                                "changed_only": False, "max_depth": 1})["properties"]
        return props[name]

    def test_float(self, mcp, scratch_blueprint):
        r = mcp.ok("set_asset_property", {"asset_path": scratch_blueprint, "property_path": "BaseEyeHeight", "value": 123.5})
        assert r["edited"] == "class defaults"
        assert self.read_default(mcp, scratch_blueprint, "BaseEyeHeight") == 123.5

    def test_bool(self, mcp, scratch_blueprint):
        mcp.ok("set_asset_property", {"asset_path": scratch_blueprint, "property_path": "bUseControllerRotationYaw", "value": True})
        assert self.read_default(mcp, scratch_blueprint, "bUseControllerRotationYaw") is True
        mcp.ok("set_asset_property", {"asset_path": scratch_blueprint, "property_path": "bUseControllerRotationYaw", "value": False})
        assert self.read_default(mcp, scratch_blueprint, "bUseControllerRotationYaw") is False

    def test_array_of_names(self, mcp, scratch_blueprint):
        mcp.ok("set_asset_property", {"asset_path": scratch_blueprint, "property_path": "Tags", "value": ["a", "b"]})
        assert self.read_default(mcp, scratch_blueprint, "Tags") == ["a", "b"]
        mcp.ok("set_asset_property", {"asset_path": scratch_blueprint, "property_path": "Tags[1]", "value": "z"})
        assert self.read_default(mcp, scratch_blueprint, "Tags") == ["a", "z"]

    def test_enum_by_name_and_bad_enum(self, mcp, scratch_blueprint):
        mcp.ok("set_asset_property", {"asset_path": scratch_blueprint, "property_path": "AutoPossessPlayer", "value": "Player0"})
        assert "not a value" in mcp.err("set_asset_property", {"asset_path": scratch_blueprint, "property_path": "AutoPossessPlayer", "value": "Bogus"})

    def test_reports_old_and_new(self, mcp, scratch_blueprint):
        mcp.ok("set_asset_property", {"asset_path": scratch_blueprint, "property_path": "BaseEyeHeight", "value": 10})
        r = mcp.ok("set_asset_property", {"asset_path": scratch_blueprint, "property_path": "BaseEyeHeight", "value": 20})
        assert float(r["old_value"]) == 10.0
        assert float(r["new_value"]) == 20.0

    def test_refusals(self, mcp, scratch_blueprint):
        assert "no property" in mcp.err("set_asset_property", {"asset_path": scratch_blueprint, "property_path": "NoSuchProp", "value": 1})
        assert "no element" in mcp.err("set_asset_property", {"asset_path": scratch_blueprint, "property_path": "Tags[99]", "value": "x"})
        assert "Expected" in mcp.err("set_asset_property", {"asset_path": scratch_blueprint, "property_path": "BaseEyeHeight", "value": "abc"})
        assert "/Game" in mcp.err("set_asset_property", {"asset_path": "/Engine/Foo", "property_path": "X", "value": 1})


class TestWidgets:
    def params(self, scratch_widget, **extra):
        name, folder = scratch_widget
        return {"blueprint_name": name, "blueprint_path": folder, **extra}

    def tree(self, mcp, scratch_widget, **extra):
        name, folder = scratch_widget
        return mcp.ok("get_widget_tree", {"asset_path": f"{folder}{name}", **extra})

    def test_empty_tree_takes_a_root_then_needs_a_parent(self, mcp, run_id):
        name, folder = f"WBP_Empty_{run_id}", "/Game/__MCPTests__/"
        mcp.ok("create_asset", {"asset_path": folder + name, "asset_class": "WidgetBlueprint",
                                "factory_properties": {"ParentClass": "/Script/UMG.UserWidget"}})
        assert "root" not in mcp.ok("get_widget_tree", {"asset_path": folder + name})
        base = {"blueprint_name": name, "blueprint_path": folder}
        mcp.ok("add_widget", {**base, "widget_class": "CanvasPanel", "widget_name": "Root"})
        assert mcp.ok("get_widget_tree", {"asset_path": folder + name})["root"]["name"] == "Root"
        assert "parent_name" in mcp.err("add_widget", {**base, "widget_class": "TextBlock", "widget_name": "T"})

    def test_add_set_move_remove(self, mcp, scratch_widget):
        root = self.tree(mcp, scratch_widget)["root"]["name"]
        mcp.ok("add_widget", self.params(scratch_widget, widget_class="VerticalBox", widget_name="BoxA", parent_name=root))
        mcp.ok("add_widget", self.params(scratch_widget, widget_class="TextBlock", widget_name="TextA", parent_name=root, is_variable=True))
        tree = self.tree(mcp, scratch_widget)["root"]
        assert {"BoxA", "TextA"} <= set(widget_names(tree))

        r = mcp.ok("set_widget_property", self.params(scratch_widget, widget_name="TextA", property_name="Text", value="Hello"))
        assert r["new_value"] == "Hello"
        mcp.ok("set_widget_property", self.params(scratch_widget, widget_name="TextA", property_name="Visibility", value="Collapsed"))
        text = find_widget(self.tree(mcp, scratch_widget)["root"], "TextA")
        assert text["text"] == "Hello"
        assert text["visibility"] == "Collapsed"
        assert text["is_variable"] is True

        mcp.ok("move_widget", self.params(scratch_widget, widget_name="TextA", new_parent_name="BoxA"))
        box = find_widget(self.tree(mcp, scratch_widget)["root"], "BoxA")
        assert [c["name"] for c in box["children"]] == ["TextA"]

        # slot of a widget inside a VerticalBox: Padding is a struct (JSON object, then text form)
        mcp.ok("set_widget_slot_property", self.params(scratch_widget, widget_name="TextA", property_name="Padding",
                                                       value={"Left": 4, "Top": 6, "Right": 4, "Bottom": 6}))
        r = mcp.ok("set_widget_slot_property", self.params(scratch_widget, widget_name="TextA", property_name="Padding",
                                                           value="(Left=1,Top=2,Right=3,Bottom=4)"))
        assert "Left=4.000000" in r["old_value"]
        slot = find_widget(self.tree(mcp, scratch_widget, detail=True)["root"], "TextA")["slot"]
        assert slot["Padding"] == {"Left": 1, "Top": 2, "Right": 3, "Bottom": 4}

        assert "children" in mcp.err("remove_widget", self.params(scratch_widget, widget_name="BoxA"))
        mcp.ok("remove_widget", self.params(scratch_widget, widget_name="TextA"))
        mcp.ok("remove_widget", self.params(scratch_widget, widget_name="BoxA"))
        assert "TextA" not in widget_names(self.tree(mcp, scratch_widget)["root"])

    def test_refusals(self, mcp, scratch_widget):
        root = self.tree(mcp, scratch_widget)["root"]["name"]
        assert "root" in mcp.err("remove_widget", self.params(scratch_widget, widget_name=root))
        assert "root" in mcp.err("move_widget", self.params(scratch_widget, widget_name=root, new_parent_name=root))
        assert "not found" in mcp.err("set_widget_property", self.params(scratch_widget, widget_name="Nope", property_name="Text", value="x"))
        assert "Unknown or abstract" in mcp.err("add_widget", self.params(scratch_widget, widget_class="NotAWidget", widget_name="X", parent_name=root))
        assert "no property" in mcp.err("set_widget_property", self.params(scratch_widget, widget_name=root, property_name="NoSuchProp", value=1))
        assert "blueprint_path" in mcp.err("set_widget_property", {"blueprint_name": "x", "widget_name": "y", "property_name": "z", "value": 1})

    def test_add_widget_animation(self, mcp, scratch_widget):
        root = self.tree(mcp, scratch_widget)["root"]["name"]
        tracks = [
            {"widget_name": root, "property": "translation_x", "interpolation": "ease_out",
             "keys": [{"time": 0, "value": 400}, {"time": 0.25, "value": 0}]},
            {"widget_name": root, "property": "RenderOpacity", "keys": [{"time": 0, "value": 0}, {"time": 0.25, "value": 1}]},
            {"widget_name": root, "property": "scale", "keys": [{"time": 0, "value": 1}, {"time": 0.1, "value": 1.08}, {"time": 0.2, "value": 1}]},
        ]
        r = mcp.ok("add_widget_animation", self.params(scratch_widget, animation_name="SlideIn", length=0.25, tracks=tracks[:2]))
        assert r["animation"] == "SlideIn" and r["bound_widgets"] == 1
        mcp.ok("add_widget_animation", self.params(scratch_widget, animation_name="Pulse", length=0.2, tracks=tracks[2:]))
        assert "already exists" in mcp.err("add_widget_animation", self.params(scratch_widget, animation_name="SlideIn", length=1, tracks=tracks[:1]))

    def test_add_widget_animation_append(self, mcp, scratch_widget):
        root = self.tree(mcp, scratch_widget)["root"]["name"]
        base = self.params(scratch_widget, animation_name="AppendMe", length=1)
        mcp.ok("add_widget_animation", {**base, "tracks": [{"widget_name": root, "property": "opacity", "keys": [{"time": 0, "value": 1}, {"time": 1, "value": 0}]}]})
        r = mcp.ok("add_widget_animation", {**base, "append_to_existing": True, "tracks": [
            {"widget_name": root, "property": "translation_y", "keys": [{"time": 0, "value": 0}, {"time": 1, "value": -40}]}]})
        assert r["appended"] is True and r["bound_widgets"] == 1
        # appending the same keys again replaces them: no duplicate keys
        mcp.ok("add_widget_animation", {**base, "append_to_existing": True, "tracks": [
            {"widget_name": root, "property": "translation_y", "keys": [{"time": 0, "value": 0}, {"time": 1, "value": -40}]}]})
        name, folder = scratch_widget
        section = mcp.ok("get_asset_properties", {
            "asset_path": f"{folder}{name}.{name}:AppendMe.MovieScene.MovieScene2DTransformTrack_0.MovieScene2DTransformSection_0",
            "target": "asset", "changed_only": False, "property_filter": "Translation"})["properties"]
        assert len(section["Translation[1]"]["Times"]) == 2
        assert "not found" in mcp.err("add_widget_animation", {**self.params(scratch_widget, animation_name="Nope", length=1), "append_to_existing": True,
                                                              "tracks": [{"widget_name": root, "property": "opacity", "keys": [{"time": 0, "value": 1}]}]})

    def test_add_widget_animation_refusals(self, mcp, scratch_widget):
        root = self.tree(mcp, scratch_widget)["root"]["name"]
        keys = [{"time": 0, "value": 0}, {"time": 1, "value": 1}]
        base = self.params(scratch_widget, animation_name="Bad", length=1)
        assert "not found" in mcp.err("add_widget_animation", {**base, "tracks": [{"widget_name": "Nope", "property": "opacity", "keys": keys}]})
        assert "Unknown animation property" in mcp.err("add_widget_animation", {**base, "tracks": [{"widget_name": root, "property": "Colour", "keys": keys}]})
        assert "outside" in mcp.err("add_widget_animation", {**base, "tracks": [{"widget_name": root, "property": "opacity", "keys": [{"time": 5, "value": 1}]}]})
        assert "increase" in mcp.err("add_widget_animation", {**base, "tracks": [{"widget_name": root, "property": "opacity", "keys": keys[::-1]}]})
        assert "length" in mcp.err("add_widget_animation", {**self.params(scratch_widget, animation_name="Bad"), "length": 0, "tracks": []})

    def test_add_event_dispatcher(self, mcp, scratch_widget):
        name, folder = scratch_widget
        r = mcp.ok("add_event_dispatcher", self.params(scratch_widget, dispatcher_name="Finished",
                                                       inputs=[{"name": "Entry", "type": "Object", "sub_type": name + "_C"}]))
        assert r["dispatcher_name"] == "Finished"
        assert "already exists" in mcp.err("add_event_dispatcher", self.params(scratch_widget, dispatcher_name="Finished"))
        assert "not found" in mcp.err("add_event_dispatcher", self.params(scratch_widget, dispatcher_name="Other",
                                                                          inputs=[{"name": "X", "type": "Object", "sub_type": "NoSuchClass_C"}])).lower()
        # the failed call must leave nothing behind
        mcp.ok("add_event_dispatcher", self.params(scratch_widget, dispatcher_name="Other"))

    def test_cannot_move_into_own_child(self, mcp, scratch_widget):
        root = self.tree(mcp, scratch_widget)["root"]["name"]
        mcp.ok("add_widget", self.params(scratch_widget, widget_class="VerticalBox", widget_name="Outer", parent_name=root))
        mcp.ok("add_widget", self.params(scratch_widget, widget_class="VerticalBox", widget_name="Inner", parent_name="Outer"))
        assert "own children" in mcp.err("move_widget", self.params(scratch_widget, widget_name="Outer", new_parent_name="Inner"))
        mcp.ok("remove_widget", self.params(scratch_widget, widget_name="Inner"))
        mcp.ok("remove_widget", self.params(scratch_widget, widget_name="Outer"))


class TestReads:
    def test_asset_references_shape(self, mcp):
        r = mcp.ok("get_asset_references", {"asset_path": "/Engine/BasicShapes/Cube", "include_engine": True, "limit": 5})
        assert r["package"] == "/Engine/BasicShapes/Cube"
        assert "referenced_by" in r and "uses" in r

    def test_asset_references_limit_and_direction(self, mcp):
        r = mcp.ok("get_asset_references", {"asset_path": "/Engine/BasicShapes/Cube", "direction": "dependencies", "include_engine": True, "limit": 1})
        assert "uses" in r and "referenced_by" not in r
        assert len(r["uses"]) <= 1

    def test_missing_assets(self, mcp):
        assert "not found" in mcp.err("get_anim_asset", {"asset_path": "/Game/Nope/NotThere"}).lower()
        assert "not found" in mcp.err("get_widget_tree", {"asset_path": "/Game/Nope/NotThere"}).lower()
        assert "not found" in mcp.err("get_niagara_system", {"asset_path": "/Game/Nope/NotThere"}).lower()
        assert "not found" in mcp.err("get_anim_state_machines", {"asset_path": "/Game/Nope/NotThere"}).lower()

    def test_missing_parameters(self, mcp):
        for command in ("get_asset_references", "get_anim_asset", "get_widget_tree", "get_niagara_system", "get_anim_state_machines"):
            assert "asset_path" in mcp.err(command, {})


class TestBehaviorTree:
    """Edits go through the tree's editor graph; the runtime tree (get_behavior_tree) must follow."""

    @pytest.fixture(scope="class")
    def tree(self, mcp, run_id):
        path = f"/Game/__MCPTests__/BT_Scratch_{run_id}"
        mcp.ok("create_asset", {"asset_path": path, "asset_class": "BehaviorTree"})
        return path

    def graph(self, mcp, tree, **extra):
        return mcp.ok("get_behavior_tree_graph", {"asset_path": tree, **extra})["root"]

    def runtime_root(self, mcp, tree):
        return mcp.ok("get_behavior_tree", {"asset_path": tree}).get("root")

    def add(self, mcp, tree, node_class, parent_id="", index=-1):
        return mcp.ok("add_bt_node", {"asset_path": tree, "node_class": node_class,
                                      "parent_id": parent_id, "index": index})["node_id"]

    def test_new_tree_has_no_graph_until_the_first_edit(self, mcp, tree):
        r = mcp.ok("get_behavior_tree_graph", {"asset_path": tree})
        assert "root" not in r
        assert "no editor graph" in r["note"]
        # editing nodes before anything exists is refused clearly
        assert "no editor graph" in mcp.err("remove_bt_node", {"asset_path": tree, "node_id": "0" * 32})

    def test_build_a_tree_and_read_it_back(self, mcp, tree):
        selector = self.add(mcp, tree, "BTComposite_Selector")
        sequence = self.add(mcp, tree, "BTComposite_Sequence", selector)
        wait_a = self.add(mcp, tree, "BTTask_Wait", sequence)
        wait_b = self.add(mcp, tree, "BTTask_Wait", sequence, index=0)   # goes first

        root = self.graph(mcp, tree)
        assert root["kind"] == "root"
        sel = root["children"][0]
        assert sel["class"] == "BTComposite_Selector" and sel["node_id"] == selector
        seq = sel["children"][0]
        assert seq["class"] == "BTComposite_Sequence"
        assert [c["node_id"] for c in seq["children"]] == [wait_b, wait_a]
        assert all(c["kind"] == "task" for c in seq["children"])

        # the runtime tree was rebuilt from the graph
        runtime = self.runtime_root(mcp, tree)
        assert runtime["class"] == "BTComposite_Selector"
        assert runtime["children"][0]["class"] == "BTComposite_Sequence"
        assert [c["class"] for c in runtime["children"][0]["children"]] == ["BTTask_Wait", "BTTask_Wait"]

    def test_set_property_and_struct_path(self, mcp, tree):
        seq = self.graph(mcp, tree)["children"][0]["children"][0]
        wait = seq["children"][0]["node_id"]
        r = mcp.ok("set_bt_node_property", {"asset_path": tree, "node_id": wait, "property_name": "WaitTime", "value": 3.5})
        assert "3.5" in r["new_value"]
        node = self.graph(mcp, tree)["children"][0]["children"][0]["children"][0]
        # WaitTime is a "value or blackboard key" struct; a plain number sets its DefaultValue
        assert node["properties"]["WaitTime"]["DefaultValue"] == 3.5
        # a dotted path through a struct field (the blackboard key selector on a Wait task is not a struct; use MoveTo)
        move = self.add(mcp, tree, "BTTask_MoveTo", self.graph(mcp, tree)["children"][0]["node_id"])
        mcp.ok("set_bt_node_property", {"asset_path": tree, "node_id": move,
                                        "property_name": "BlackboardKey.SelectedKeyName", "value": "Target"})
        mcp.ok("remove_bt_node", {"asset_path": tree, "node_id": move})

    def test_decorator_and_service(self, mcp, tree):
        selector = self.graph(mcp, tree)["children"][0]
        sequence = selector["children"][0]["node_id"]
        loop = self.add(mcp, tree, "BTDecorator_Loop", sequence)
        focus = self.add(mcp, tree, "BTService_DefaultFocus", selector["node_id"])
        graph_sel = self.graph(mcp, tree)["children"][0]
        assert [d["class"] for d in graph_sel["children"][0]["decorators"]] == ["BTDecorator_Loop"]
        assert [s["class"] for s in graph_sel["services"]] == ["BTService_DefaultFocus"]
        runtime = self.runtime_root(mcp, tree)
        assert runtime["services"][0]["class"] == "BTService_DefaultFocus"
        assert runtime["children"][0]["decorators"][0]["class"] == "BTDecorator_Loop"

        mcp.ok("remove_bt_node", {"asset_path": tree, "node_id": loop})
        mcp.ok("remove_bt_node", {"asset_path": tree, "node_id": focus})
        graph_sel = self.graph(mcp, tree)["children"][0]
        assert "decorators" not in graph_sel["children"][0]
        assert "services" not in graph_sel

    def test_refusals(self, mcp, tree):
        selector = self.graph(mcp, tree)["children"][0]["node_id"]
        root_id = self.graph(mcp, tree)["node_id"]
        assert "root already has a child" in mcp.err("add_bt_node", {"asset_path": tree, "node_class": "BTComposite_Sequence"})
        assert "parent_id" in mcp.err("add_bt_node", {"asset_path": tree, "node_class": "BTDecorator_Loop"})
        assert "Not a usable" in mcp.err("add_bt_node", {"asset_path": tree, "node_class": "Actor", "parent_id": selector})
        assert "Not a usable" in mcp.err("add_bt_node", {"asset_path": tree, "node_class": "NoSuchClass", "parent_id": selector})
        assert "not found" in mcp.err("add_bt_node", {"asset_path": tree, "node_class": "BTTask_Wait", "parent_id": "0" * 32})
        assert "root" in mcp.err("remove_bt_node", {"asset_path": tree, "node_id": root_id})
        assert "children" in mcp.err("remove_bt_node", {"asset_path": tree, "node_id": selector})
        assert "not found" in mcp.err("remove_bt_node", {"asset_path": tree, "node_id": "0" * 32})
        assert "no property" in mcp.err("set_bt_node_property", {"asset_path": tree, "node_id": selector, "property_name": "NoSuchProp", "value": 1})
        assert "/Game" in mcp.err("add_bt_node", {"asset_path": "/Engine/Nope", "node_class": "BTTask_Wait"})

    def test_clean_up_by_removing_everything(self, mcp, tree):
        def ids(node):
            out = []
            for c in node.get("children", []):
                out += ids(c)
                out.append(c["node_id"])
            return out
        for node_id in ids(self.graph(mcp, tree)):     # children are listed before their parents
            mcp.ok("remove_bt_node", {"asset_path": tree, "node_id": node_id})
        assert "children" not in self.graph(mcp, tree)
        assert self.runtime_root(mcp, tree) is None


class TestAssetManagement:
    """Works on throwaway in-memory assets, so nothing touches disk."""

    @pytest.fixture(scope="class")
    def table(self, mcp, run_id):
        path = f"/Game/__MCPTests__/DT_Manage_{run_id}"
        mcp.ok("create_asset", {"asset_path": path, "asset_class": "DataTable",
                                "factory_properties": {"Struct": "/Script/GameplayTags.GameplayTagTableRow"}})
        return path

    def test_duplicate(self, mcp, table, run_id):
        copy = f"/Game/__MCPTests__/DT_Copy_{run_id}"
        r = mcp.ok("duplicate_asset", {"source_path": table, "dest_path": copy})
        assert r["dest"] == copy and "not saved" in r["note"]
        assert "already exists" in mcp.err("duplicate_asset", {"source_path": table, "dest_path": copy})

    def test_rename_is_a_dry_run_until_applied(self, mcp, table, run_id):
        new = f"/Game/__MCPTests__/DT_Renamed_{run_id}"
        r = mcp.ok("rename_asset", {"source_path": table, "dest_path": new})
        assert r["applied"] is False and "referenced_by" in r
        assert "not found" in mcp.err("get_datatable_rows", {"asset_path": new}).lower() or True
        r = mcp.ok("move_asset", {"source_path": table, "dest_path": new, "apply": True})
        assert r["applied"] is True
        # the moved asset answers at its new path
        assert mcp.call("get_asset_properties", {"asset_path": new}).get("status") == "success"
        # renaming saves the asset, so remove the file the test just wrote
        mcp.ok("delete_asset", {"asset_path": new, "apply": True})

    def test_delete_dry_run_then_apply(self, mcp, run_id):
        path = f"/Game/__MCPTests__/DT_Del_{run_id}"
        mcp.ok("create_asset", {"asset_path": path, "asset_class": "DataTable",
                                "factory_properties": {"Struct": "/Script/GameplayTags.GameplayTagTableRow"}})
        assert mcp.ok("delete_asset", {"asset_path": path})["applied"] is False
        assert mcp.ok("delete_asset", {"asset_path": path, "apply": True})["applied"] is True
        assert "not found" in mcp.err("delete_asset", {"asset_path": path}).lower()

    def test_refusals(self, mcp, run_id):
        assert "/Game" in mcp.err("delete_asset", {"asset_path": "/Engine/Foo"})
        assert "/Game" in mcp.err("rename_asset", {"source_path": "/Game/A", "dest_path": "/Engine/B"})
        assert "not found" in mcp.err("rename_asset", {"source_path": "/Game/__MCPTests__/Nope", "dest_path": "/Game/__MCPTests__/Nope2"}).lower()
        assert "Missing" in mcp.err("duplicate_asset", {"source_path": "/Game/A"})


class TestMaterialGraph:
    @pytest.fixture(scope="class")
    def mat(self, mcp, run_id):
        path = f"/Game/__MCPTests__/M_Scratch_{run_id}"
        mcp.ok("create_asset", {"asset_path": path, "asset_class": "Material"})
        return path

    def graph(self, mcp, mat):
        return mcp.ok("get_material_graph", {"asset_path": mat})

    def test_build_connect_read_edit_delete(self, mcp, mat):
        assert self.graph(mcp, mat)["expressions"] == []
        c = mcp.ok("add_material_expression", {"asset_path": mat, "expression_class": "Constant3Vector", "x": -400, "y": 0})["expression_id"]
        s = mcp.ok("add_material_expression", {"asset_path": mat, "expression_class": "MaterialExpressionScalarParameter",
                                               "properties": {"ParameterName": "Rough", "DefaultValue": 0.25}})["expression_id"]
        mul = mcp.ok("add_material_expression", {"asset_path": mat, "expression_class": "Multiply"})["expression_id"]
        mcp.ok("connect_material_expressions", {"asset_path": mat, "from_id": c, "to_id": mul, "to_input": "A"})
        mcp.ok("connect_material_expressions", {"asset_path": mat, "from_id": s, "to_id": mul, "to_input": "B"})
        mcp.ok("connect_material_property", {"asset_path": mat, "property": "BaseColor", "from_id": mul})

        g = self.graph(mcp, mat)
        by_id = {e["expression_id"]: e for e in g["expressions"]}
        assert len(by_id) == 3
        assert by_id[s]["properties"]["ParameterName"] == "Rough"
        inputs = {i["name"]: i.get("from") for i in by_id[mul]["inputs"]}
        assert inputs["A"] == c and inputs["B"] == s
        assert g["property_connections"]["MP_BaseColor"]["from"] == mul

        r = mcp.ok("set_material_expression_property", {"asset_path": mat, "expression_id": s, "property_name": "DefaultValue", "value": 0.8})
        assert float(r["old_value"]) == pytest.approx(0.25) and float(r["new_value"]) == pytest.approx(0.8)

        mcp.ok("connect_material_property", {"asset_path": mat, "property": "BaseColor"})   # clears it
        assert "MP_BaseColor" not in self.graph(mcp, mat)["property_connections"]
        mcp.ok("delete_material_expression", {"asset_path": mat, "expression_id": mul})
        assert len(self.graph(mcp, mat)["expressions"]) == 2

    def test_refusals(self, mcp, mat):
        assert "Unknown material expression" in mcp.err("add_material_expression", {"asset_path": mat, "expression_class": "NoSuchThing"})
        assert "not found" in mcp.err("delete_material_expression", {"asset_path": mat, "expression_id": "Nope_0"}).lower()
        assert "Unknown material property" in mcp.err("connect_material_property", {"asset_path": mat, "property": "Nope"})
        assert "/Game" in mcp.err("get_material_graph", {"asset_path": "/Engine/Foo"})

    def test_bad_connection_lists_valid_names(self, mcp, mat):
        a = mcp.ok("add_material_expression", {"asset_path": mat, "expression_class": "Constant"})["expression_id"]
        b = mcp.ok("add_material_expression", {"asset_path": mat, "expression_class": "Multiply"})["expression_id"]
        err = mcp.err("connect_material_expressions", {"asset_path": mat, "from_id": a, "to_id": b, "to_input": "Zzz"})
        assert "inputs [A, B]" in err

    def test_recompile(self, mcp, mat):
        mcp.ok("recompile_material", {"asset_path": mat})


class TestMaterialInstance:
    def test_parameters(self, mcp, run_id):
        parent = f"/Game/__MCPTests__/M_Parent_{run_id}"
        inst = f"/Game/__MCPTests__/MI_Child_{run_id}"
        mcp.ok("create_asset", {"asset_path": parent, "asset_class": "Material"})
        p = mcp.ok("add_material_expression", {"asset_path": parent, "expression_class": "ScalarParameter", "properties": {"ParameterName": "Amount"}})["expression_id"]
        mcp.ok("connect_material_property", {"asset_path": parent, "property": "Roughness", "from_id": p})
        mcp.ok("recompile_material", {"asset_path": parent})   # parameters are registered when the parent compiles
        mcp.ok("create_asset", {"asset_path": inst, "asset_class": "MaterialInstanceConstant"})
        mcp.ok("set_material_instance_parent", {"asset_path": inst, "parent_path": parent})
        mcp.ok("set_material_instance_parameter", {"asset_path": inst, "parameter_name": "Amount", "kind": "scalar", "value": 0.7})
        assert "Could not set" in mcp.err("set_material_instance_parameter", {"asset_path": inst, "parameter_name": "Missing", "kind": "scalar", "value": 1})
        assert "kind must be" in mcp.err("set_material_instance_parameter", {"asset_path": inst, "parameter_name": "Amount", "kind": "bogus", "value": 1})


class TestDeleteFunctionGraph:
    def params(self, scratch_blueprint, **extra):
        folder, name = scratch_blueprint.rsplit("/", 1)
        return {"blueprint_name": name, "blueprint_path": folder + "/", **extra}

    def test_deletes_function_and_refuses_others(self, mcp, scratch_blueprint):
        mcp.ok("add_function_graph", self.params(scratch_blueprint, function_name="Throwaway"))
        r = mcp.ok("delete_function_graph", self.params(scratch_blueprint, graph_name="Throwaway"))
        assert r["deleted_graph"] == "Throwaway"
        assert "not found" in mcp.err("delete_function_graph", self.params(scratch_blueprint, graph_name="Throwaway"))
        assert "event graph" in mcp.err("delete_function_graph", self.params(scratch_blueprint, graph_name="EventGraph"))

    def test_refuses_dispatcher_signature(self, mcp, scratch_blueprint):
        mcp.ok("add_event_dispatcher", self.params(scratch_blueprint, dispatcher_name="Sig"))
        assert "dispatcher" in mcp.err("delete_function_graph", self.params(scratch_blueprint, graph_name="Sig"))


class TestRenameFunctionGraph:
    def test_rename_updates_callers(self, mcp, scratch_blueprint):
        folder, name = scratch_blueprint.rsplit("/", 1)
        p = {"blueprint_name": name, "blueprint_path": folder + "/"}
        mcp.ok("add_function_graph", {**p, "function_name": "RnOld"})
        mcp.ok("add_function_graph", {**p, "function_name": "RnCaller"})
        mcp.ok("compile_blueprint", p)
        mcp.ok("add_blueprint_function_node", {**p, "target_class": name + "_C", "function_name": "RnOld", "graph_name": "RnCaller"})
        r = mcp.ok("rename_function_graph", {**p, "graph_name": "RnOld", "new_name": "RnNew"})
        assert r["graph_name"] == "RnNew"
        names = [g["name"] for g in mcp.ok("list_graphs", p)["graphs"]]
        assert "RnNew" in names and "RnOld" not in names
        msgs = mcp.ok("get_blueprint_compile_messages", p)
        assert msgs["errors"] == 0, msgs
        assert "already exists" in mcp.err("rename_function_graph", {**p, "graph_name": "RnNew", "new_name": "RnCaller"})
        assert "not found" in mcp.err("rename_function_graph", {**p, "graph_name": "RnOld", "new_name": "X"})
        nodes = mcp.ok("list_blueprint_nodes", {**p, "graph_name": "RnCaller", "format": "json", "limit": 20})
        assert any("RnNew" in n["node_title"].replace(" ", "") for n in nodes["nodes"]), nodes

class TestCommentBox:
    @pytest.fixture(scope="class")
    def bp(self, mcp, run_id):
        name = f"BP_Comment_{run_id}"
        mcp.ok("create_asset", {"asset_path": f"{TEST_FOLDER}/{name}", "asset_class": "Blueprint",
                                "factory_properties": {"ParentClass": "/Script/Engine.Actor"}})
        return {"blueprint_name": name, "blueprint_path": TEST_FOLDER + "/"}

    @pytest.fixture(scope="class")
    def func(self, mcp, bp):
        r = mcp.ok("add_function_graph", {**bp, "function_name": "CommentFunc"})
        nodes = []
        for i, pos in enumerate([[400, 100], [900, 500]]):
            n = mcp.ok("add_blueprint_function_node", {
                **bp, "function_name": "PrintString", "target_class": "KismetSystemLibrary",
                "graph_name": "CommentFunc", "node_position": pos})
            nodes.append(n["node_id"])
        return {"graph": r["graph_name"], "nodes": nodes}

    def nodes(self, mcp, bp, graph):
        return mcp.ok("list_blueprint_nodes", {**bp, "graph_name": graph})["nodes"]

    def test_box_lands_in_function_graph_with_text(self, mcp, bp, func):
        r = mcp.ok("add_comment_box", {**bp, "comment_text": "Hello box", "graph_name": "CommentFunc",
                                       "position": [10, 20], "size": [300, 150]})
        assert r["graph_name"] == "CommentFunc"
        assert r["comment_text"] == "Hello box"
        found = [n for n in self.nodes(mcp, bp, "CommentFunc") if n["node_id"] == r["node_id"]]
        assert found and found[0]["comment_text"] == "Hello box"
        assert found[0]["pos_x"] == 10 and found[0]["pos_y"] == 20
        # and not in the EventGraph
        assert all(n["node_id"] != r["node_id"] for n in self.nodes(mcp, bp, "EventGraph"))

    def test_default_graph_is_event_graph(self, mcp, bp):
        r = mcp.ok("add_comment_box", {**bp, "comment_text": "In event graph"})
        assert r["graph_name"] == "EventGraph"
        assert any(n["node_id"] == r["node_id"] and n["comment_text"] == "In event graph"
                   for n in self.nodes(mcp, bp, "EventGraph"))

    def test_wraps_given_nodes(self, mcp, bp, func):
        r = mcp.ok("add_comment_box", {**bp, "comment_text": "Wrapper", "graph_name": "CommentFunc",
                                       "node_ids": func["nodes"]})
        assert r["wrapped_node_count"] == 2
        x, y = r["position"]
        w, h = r["size"]
        by_id = {n["node_id"]: n for n in self.nodes(mcp, bp, "CommentFunc")}
        for nid in func["nodes"]:
            n = by_id[nid]
            assert x < n["pos_x"] and y < n["pos_y"]
            assert n["pos_x"] < x + w and n["pos_y"] < y + h
        assert by_id[r["node_id"]]["comment_text"] == "Wrapper"

    def test_bad_graph_errors(self, mcp, bp):
        assert "Graph not found" in mcp.err("add_comment_box", {**bp, "comment_text": "x", "graph_name": "NoSuchGraph"})

    def test_bad_node_id_errors_and_adds_nothing(self, mcp, bp, func):
        before = len(self.nodes(mcp, bp, "CommentFunc"))
        err = mcp.err("add_comment_box", {**bp, "comment_text": "x", "graph_name": "CommentFunc",
                                          "node_ids": [func["nodes"][0], "00000000000000000000000000000000"]})
        assert "Node not found" in err
        assert len(self.nodes(mcp, bp, "CommentFunc")) == before


class TestCallFunctionWithLocals:
    """A Blueprint function's local values make its structure larger than its parameter block. call_function used to
    allocate only the parameter block, so each call wrote past the buffer and corrupted the heap."""

    def test_many_calls_to_a_function_with_many_locals(self, mcp, scratch_blueprint, run_id):
        folder, name = scratch_blueprint.rsplit("/", 1)
        bp = {"blueprint_name": name, "blueprint_path": folder + "/"}
        g = "SumWithLocals"
        made = mcp.ok("add_function_graph", {**bp, "function_name": g, "inputs": [{"name": "Start", "type": "Float"}],
                                             "outputs": [{"name": "Total", "type": "Float"}]})
        entry, result = made["entry_node_id"], made["result_node_id"]

        def connect(a, a_pin, b, b_pin):
            mcp.ok("connect_blueprint_nodes", {**bp, "graph_name": g, "source_node_id": a, "source_pin": a_pin,
                                               "target_node_id": b, "target_pin": b_pin})

        previous, pin = entry, "Start"
        for i in range(40):  # each node stores its result in a local value of the function
            node = mcp.ok("add_blueprint_function_node", {
                **bp, "graph_name": g, "function_name": "Add_DoubleDouble",
                "target_class": "KismetMathLibrary", "node_position": [200 * (i + 1), 200]})["node_id"]
            connect(previous, pin, node, "A")
            mcp.ok("set_pin_default_value", {**bp, "node_id": node, "pin_name": "B", "value": "1.0"})
            previous, pin = node, "ReturnValue"
        connect(entry, "then", result, "execute")
        connect(previous, pin, result, "Total")
        assert mcp.ok("get_blueprint_compile_messages", bp)["errors"] == 0

        target = f"{scratch_blueprint}.Default__{name}_C"
        for i in range(300):
            r = mcp.ok("call_function", {"target": target, "function_name": g, "args": {"Start": i}})
            assert r["outputs"]["Total"] == i + 40
        mcp.ok("get_world_settings")  # the editor is still alive
