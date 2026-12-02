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
 *  - get_niagara_system   : emitters, renderers, module stack and exposed parameters of a NiagaraSystem
 *  - get_anim_state_machines: states and transitions (with rule graphs) of an AnimBlueprint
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
	TSharedPtr<FJsonObject> HandleGetWidgetTree(const TSharedPtr<FJsonObject>& Params);
	TSharedPtr<FJsonObject> HandleGetBehaviorTreeGraph(const TSharedPtr<FJsonObject>& Params);
	TSharedPtr<FJsonObject> HandleGetAssetReferences(const TSharedPtr<FJsonObject>& Params);
	TSharedPtr<FJsonObject> HandleGetAnimAsset(const TSharedPtr<FJsonObject>& Params);
	TSharedPtr<FJsonObject> HandleGetBlueprintComponents(const TSharedPtr<FJsonObject>& Params);
	TSharedPtr<FJsonObject> HandleGetRuntimeState(const TSharedPtr<FJsonObject>& Params);
	TSharedPtr<FJsonObject> HandleGetEditorLog(const TSharedPtr<FJsonObject>& Params);
	TSharedPtr<FJsonObject> HandleGetNiagaraSystem(const TSharedPtr<FJsonObject>& Params);
	TSharedPtr<FJsonObject> HandleGetAnimStateMachines(const TSharedPtr<FJsonObject>& Params);
};

/**
 * Editor actions that change editor STATE. They never edit assets; the only one that writes to disk is save_asset,
 * which saves exactly the one asset it is given.
 *  - pie_start / pie_stop / pie_status : control Play In Editor (pie_start refuses while Blueprints have compile errors)
 *  - get_blueprint_compile_messages    : compile a Blueprint in memory (no save) and return its messages
 *  - save_asset                        : save one /Game asset's package to disk
 *  - open_level                        : load a /Game map into the editor (refuses over unsaved changes, unless forced)
 *  - editor_quit                       : exit the editor (refuses while /Game packages are unsaved, unless forced)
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
	TSharedPtr<FJsonObject> HandleSaveAsset(const TSharedPtr<FJsonObject>& Params);
	TSharedPtr<FJsonObject> HandleOpenLevel(const TSharedPtr<FJsonObject>& Params);
	TSharedPtr<FJsonObject> HandleEditorQuit(const TSharedPtr<FJsonObject>& Params);
};
