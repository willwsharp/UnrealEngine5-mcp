#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonObject.h"

/**
 * Asset EDIT commands. They change the asset in memory (undoable, marked modified) and never save it;
 * save is a separate, explicit step (save_asset). Only /Game assets can be edited.
 *  - set_datatable_row  : set fields on an EXISTING row of a DataTable (all-or-nothing)
 *  - set_asset_property : set one property, by path, on any asset (a Blueprint's class defaults by default)
 * Each reports old_value and new_value for what it changed.
 */
class UNREALENGINEMCP_API FAssetEditCommands
{
public:
	TSharedPtr<FJsonObject> HandleCommand(const FString& CommandType, const TSharedPtr<FJsonObject>& Params);

private:
	TSharedPtr<FJsonObject> HandleSetDataTableRow(const TSharedPtr<FJsonObject>& Params);
	TSharedPtr<FJsonObject> HandleAddDataTableRow(const TSharedPtr<FJsonObject>& Params);
	TSharedPtr<FJsonObject> HandleRemoveDataTableRow(const TSharedPtr<FJsonObject>& Params);
	TSharedPtr<FJsonObject> HandleSetAssetProperty(const TSharedPtr<FJsonObject>& Params);
};
