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
	TSharedPtr<FJsonObject> HandleGetBlueprintComponents(const TSharedPtr<FJsonObject>& Params);
	TSharedPtr<FJsonObject> HandleGetRuntimeState(const TSharedPtr<FJsonObject>& Params);
	TSharedPtr<FJsonObject> HandleGetEditorLog(const TSharedPtr<FJsonObject>& Params);
};

/**
 * Editor actions that change editor STATE but never save or edit assets:
 *  - pie_start / pie_stop / pie_status : control Play In Editor
 *  - get_blueprint_compile_messages    : compile a Blueprint in memory (no save) and return its messages
 */
class UNREALENGINEMCP_API FEditorActionCommands
{
public:
	TSharedPtr<FJsonObject> HandleCommand(const FString& CommandType, const TSharedPtr<FJsonObject>& Params);

private:
	TSharedPtr<FJsonObject> HandlePieStart(const TSharedPtr<FJsonObject>& Params);
	TSharedPtr<FJsonObject> HandlePieStop(const TSharedPtr<FJsonObject>& Params);
	TSharedPtr<FJsonObject> HandlePieStatus(const TSharedPtr<FJsonObject>& Params);
	TSharedPtr<FJsonObject> HandleGetBlueprintCompileMessages(const TSharedPtr<FJsonObject>& Params);
};
