#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonObject.h"

/**
 * Read-only inspection commands: values the graph readers cannot see.
 *  - get_asset_properties : property values of any asset, or of a Blueprint's class defaults
 *  - get_datatable_rows   : rows of a DataTable
 *  - find_blueprint_usages: call-site search across Blueprint graphs
 *  - get_world_settings   : GameMode override etc. for the open level
 *  - get_behavior_tree    : tree structure of a BehaviorTree
 *  - get_blackboard       : keys of a BlackboardData asset
 * None of these modify any asset.
 */
class UNREALENGINEMCP_API FInspectCommands
{
public:
	FInspectCommands();
	~FInspectCommands();

	TSharedPtr<FJsonObject> HandleCommand(const FString& CommandType, const TSharedPtr<FJsonObject>& Params);

private:
	TSharedPtr<FJsonObject> HandleGetAssetProperties(const TSharedPtr<FJsonObject>& Params);
	TSharedPtr<FJsonObject> HandleGetDataTableRows(const TSharedPtr<FJsonObject>& Params);
	TSharedPtr<FJsonObject> HandleFindBlueprintUsages(const TSharedPtr<FJsonObject>& Params);
	TSharedPtr<FJsonObject> HandleGetWorldSettings(const TSharedPtr<FJsonObject>& Params);
	TSharedPtr<FJsonObject> HandleGetBehaviorTree(const TSharedPtr<FJsonObject>& Params);
	TSharedPtr<FJsonObject> HandleGetBlackboard(const TSharedPtr<FJsonObject>& Params);
};
