#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonObject.h"

/**
 * Behavior Tree EDIT commands. They edit the tree's editor graph (the source of truth) and rebuild the runtime tree
 * from it, in memory and undoable; nothing is saved. Read the tree with get_behavior_tree_graph to get node_ids.
 *  - set_bt_node_property : set a property on a node (struct fields by dotted path, e.g. BlackboardKey.SelectedKeyName)
 *  - add_bt_node          : add a composite or task under a parent (index = child position), or a decorator / service on a node
 *  - remove_bt_node       : remove a node that has no children (never the root)
 */
class UNREALENGINEMCP_API FBehaviorTreeCommands
{
public:
	TSharedPtr<FJsonObject> HandleCommand(const FString& CommandType, const TSharedPtr<FJsonObject>& Params);

private:
	TSharedPtr<FJsonObject> HandleSetNodeProperty(const TSharedPtr<FJsonObject>& Params);
	TSharedPtr<FJsonObject> HandleAddNode(const TSharedPtr<FJsonObject>& Params);
	TSharedPtr<FJsonObject> HandleRemoveNode(const TSharedPtr<FJsonObject>& Params);
};
