#include "Commands/AssetEditCommands.h"
#include "Commands/CommonUtils.h"
#include "Commands/PropertyWriter.h"

#include "Engine/Blueprint.h"
#include "DataTableEditorUtils.h"
#include "Engine/DataTable.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Misc/PackageName.h"
#include "ScopedTransaction.h"
#include "UObject/UnrealType.h"
#include "UObject/UObjectGlobals.h"

namespace
{
	// Accepts /Game/Folder/Asset or /Game/Folder/Asset.Asset. Only /Game assets may be edited.
	UObject* LoadGameAsset(const FString& InPath, FString& OutError)
	{
		FString Path = InPath;
		if (!Path.StartsWith(TEXT("/Game/")))
		{
			OutError = TEXT("Only /Game assets can be edited");
			return nullptr;
		}
		if (!Path.Contains(TEXT(".")))
		{
			Path += TEXT(".") + FPackageName::GetShortName(Path);
		}
		UObject* Asset = StaticLoadObject(UObject::StaticClass(), nullptr, *Path);
		if (!Asset)
		{
			OutError = FString::Printf(TEXT("Asset not found: %s"), *InPath);
		}
		return Asset;
	}

	// Matches the real name or the name authored in the editor (user-defined struct fields carry a GUID suffix).
	FProperty* FindPropertyByAuthoredName(const UStruct* Struct, const FString& Name)
	{
		for (TFieldIterator<FProperty> It(Struct); It; ++It)
		{
			if (It->GetName() == Name || Struct->GetAuthoredNameForField(*It) == Name)
			{
				return *It;
			}
		}
		return nullptr;
	}

	// Splits "A.B[2].C" into tokens {"A", "B[2]", "C"}.
	TArray<FString> SplitPath(const FString& Path)
	{
		TArray<FString> Tokens;
		Path.ParseIntoArray(Tokens, TEXT("."), true);
		return Tokens;
	}

	// "Name[3]" -> Name, 3 (or -1 when there is no index).
	void SplitIndex(const FString& Token, FString& OutName, int32& OutIndex)
	{
		OutIndex = -1;
		OutName = Token;
		int32 Open = INDEX_NONE;
		if (Token.FindChar(TEXT('['), Open) && Token.EndsWith(TEXT("]")))
		{
			OutName = Token.Left(Open);
			OutIndex = FCString::Atoi(*Token.Mid(Open + 1, Token.Len() - Open - 2));
		}
	}
}

TSharedPtr<FJsonObject> FAssetEditCommands::HandleCommand(const FString& CommandType, const TSharedPtr<FJsonObject>& Params)
{
	if (CommandType == TEXT("set_datatable_row")) return HandleSetDataTableRow(Params);
	if (CommandType == TEXT("add_datatable_row")) return HandleAddDataTableRow(Params);
	if (CommandType == TEXT("remove_datatable_row")) return HandleRemoveDataTableRow(Params);
	if (CommandType == TEXT("set_asset_property")) return HandleSetAssetProperty(Params);
	return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("Unknown asset edit command: %s"), *CommandType));
}

TSharedPtr<FJsonObject> FAssetEditCommands::HandleAddDataTableRow(const TSharedPtr<FJsonObject>& Params)
{
	FString AssetPath, RowName;
	if (!Params->TryGetStringField(TEXT("asset_path"), AssetPath)) { return FCommonUtils::CreateErrorResponse(TEXT("Missing 'asset_path' parameter")); }
	if (!Params->TryGetStringField(TEXT("row_name"), RowName) || RowName.IsEmpty()) { return FCommonUtils::CreateErrorResponse(TEXT("Missing 'row_name' parameter")); }

	FString Error;
	UDataTable* Table = Cast<UDataTable>(LoadGameAsset(AssetPath, Error));
	if (!Table) { return FCommonUtils::CreateErrorResponse(Error.IsEmpty() ? TEXT("Not a DataTable") : Error); }
	const UScriptStruct* RowStruct = Table->GetRowStruct();
	if (!RowStruct) { return FCommonUtils::CreateErrorResponse(TEXT("The table has no row struct")); }
	if (Table->FindRowUnchecked(FName(*RowName))) { return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("Row already exists: %s"), *RowName)); }

	// Start from the struct's defaults, then apply any initial values (all-or-nothing).
	uint8* Temp = static_cast<uint8*>(FMemory::Malloc(RowStruct->GetStructureSize(), RowStruct->GetMinAlignment()));
	RowStruct->InitializeStruct(Temp);
	FString Failure;
	const TSharedPtr<FJsonObject>* Values = nullptr;
	if (Params->TryGetObjectField(TEXT("values"), Values) && Values)
	{
		for (const TPair<FString, TSharedPtr<FJsonValue>>& Pair : (*Values)->Values)
		{
			FProperty* Prop = FindPropertyByAuthoredName(RowStruct, Pair.Key);
			if (!Prop) { Failure = FString::Printf(TEXT("%s has no field '%s'"), *RowStruct->GetName(), *Pair.Key); break; }
			FString SetError;
			if (!FPropertyWriter::SetFromJson(Prop, Prop->ContainerPtrToValuePtr<void>(Temp), Table, Pair.Value, SetError)) { Failure = FString::Printf(TEXT("Field '%s': %s"), *Pair.Key, *SetError); break; }
		}
	}
	if (!Failure.IsEmpty())
	{
		RowStruct->DestroyStruct(Temp);
		FMemory::Free(Temp);
		return FCommonUtils::CreateErrorResponse(Failure + TEXT(" (no row was added)"));
	}

	const FScopedTransaction Transaction(FText::FromString(TEXT("MCP add data table row")));
	Table->Modify();
	Table->AddRow(FName(*RowName), Temp, RowStruct);
	RowStruct->DestroyStruct(Temp);
	FMemory::Free(Temp);
	Table->MarkPackageDirty();
	Table->HandleDataTableChanged(FName(*RowName));

	TSharedPtr<FJsonObject> R = MakeShared<FJsonObject>();
	R->SetBoolField(TEXT("success"), true);
	R->SetStringField(TEXT("asset"), Table->GetPathName());
	R->SetStringField(TEXT("row"), RowName);
	R->SetNumberField(TEXT("row_count"), Table->GetRowMap().Num());
	return R;
}

TSharedPtr<FJsonObject> FAssetEditCommands::HandleRemoveDataTableRow(const TSharedPtr<FJsonObject>& Params)
{
	FString AssetPath, RowName;
	if (!Params->TryGetStringField(TEXT("asset_path"), AssetPath)) { return FCommonUtils::CreateErrorResponse(TEXT("Missing 'asset_path' parameter")); }
	if (!Params->TryGetStringField(TEXT("row_name"), RowName)) { return FCommonUtils::CreateErrorResponse(TEXT("Missing 'row_name' parameter")); }

	FString Error;
	UDataTable* Table = Cast<UDataTable>(LoadGameAsset(AssetPath, Error));
	if (!Table) { return FCommonUtils::CreateErrorResponse(Error.IsEmpty() ? TEXT("Not a DataTable") : Error); }
	if (!Table->FindRowUnchecked(FName(*RowName))) { return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("Row not found: %s"), *RowName)); }

	const FScopedTransaction Transaction(FText::FromString(TEXT("MCP remove data table row")));
	Table->Modify();
	// UDataTable::RemoveRow() asserts inside the engine here; the table editor's own utility removes the row and
	// sends the change notifications correctly.
	if (!FDataTableEditorUtils::RemoveRow(Table, FName(*RowName)))
	{
		return FCommonUtils::CreateErrorResponse(TEXT("The engine refused to remove the row"));
	}
	Table->MarkPackageDirty();

	TSharedPtr<FJsonObject> R = MakeShared<FJsonObject>();
	R->SetBoolField(TEXT("success"), true);
	R->SetStringField(TEXT("removed"), RowName);
	R->SetNumberField(TEXT("row_count"), Table->GetRowMap().Num());
	return R;
}

TSharedPtr<FJsonObject> FAssetEditCommands::HandleSetDataTableRow(const TSharedPtr<FJsonObject>& Params)
{
	FString AssetPath, RowName;
	if (!Params->TryGetStringField(TEXT("asset_path"), AssetPath)) { return FCommonUtils::CreateErrorResponse(TEXT("Missing 'asset_path' parameter")); }
	if (!Params->TryGetStringField(TEXT("row_name"), RowName)) { return FCommonUtils::CreateErrorResponse(TEXT("Missing 'row_name' parameter")); }
	const TSharedPtr<FJsonObject>* Values = nullptr;
	if (!Params->TryGetObjectField(TEXT("values"), Values) || !Values || (*Values)->Values.Num() == 0)
	{
		return FCommonUtils::CreateErrorResponse(TEXT("Missing 'values' parameter (an object of field name -> new value)"));
	}

	FString Error;
	UDataTable* Table = Cast<UDataTable>(LoadGameAsset(AssetPath, Error));
	if (!Table) { return FCommonUtils::CreateErrorResponse(Error.IsEmpty() ? TEXT("Not a DataTable") : Error); }
	const UScriptStruct* RowStruct = Table->GetRowStruct();
	uint8* RowData = RowStruct ? Table->FindRowUnchecked(FName(*RowName)) : nullptr;
	if (!RowStruct) { return FCommonUtils::CreateErrorResponse(TEXT("The table has no row struct")); }
	if (!RowData) { return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("Row not found: %s"), *RowName)); }

	// Work on a copy so a failure part-way leaves the row untouched.
	uint8* Temp = static_cast<uint8*>(FMemory::Malloc(RowStruct->GetStructureSize(), RowStruct->GetMinAlignment()));
	RowStruct->InitializeStruct(Temp);
	RowStruct->CopyScriptStruct(Temp, RowData);

	TSharedPtr<FJsonObject> Changes = MakeShared<FJsonObject>();
	FString Failure;
	for (const TPair<FString, TSharedPtr<FJsonValue>>& Pair : (*Values)->Values)
	{
		FProperty* Prop = FindPropertyByAuthoredName(RowStruct, Pair.Key);
		if (!Prop) { Failure = FString::Printf(TEXT("%s has no field '%s'"), *RowStruct->GetName(), *Pair.Key); break; }
		void* Addr = Prop->ContainerPtrToValuePtr<void>(Temp);
		const FString Old = FPropertyWriter::Export(Prop, Addr, Table);
		FString SetError;
		if (!FPropertyWriter::SetFromJson(Prop, Addr, Table, Pair.Value, SetError)) { Failure = FString::Printf(TEXT("Field '%s': %s"), *Pair.Key, *SetError); break; }
		TSharedPtr<FJsonObject> C = MakeShared<FJsonObject>();
		C->SetStringField(TEXT("old_value"), Old);
		C->SetStringField(TEXT("new_value"), FPropertyWriter::Export(Prop, Addr, Table));
		Changes->SetObjectField(Pair.Key, C);
	}
	if (!Failure.IsEmpty())
	{
		RowStruct->DestroyStruct(Temp);
		FMemory::Free(Temp);
		return FCommonUtils::CreateErrorResponse(Failure + TEXT(" (nothing was changed)"));
	}

	const FScopedTransaction Transaction(FText::FromString(TEXT("MCP set data table row")));
	Table->Modify();
	RowStruct->CopyScriptStruct(RowData, Temp);
	RowStruct->DestroyStruct(Temp);
	FMemory::Free(Temp);
	Table->MarkPackageDirty();
	Table->HandleDataTableChanged(FName(*RowName));

	TSharedPtr<FJsonObject> R = MakeShared<FJsonObject>();
	R->SetBoolField(TEXT("success"), true);
	R->SetStringField(TEXT("asset"), Table->GetPathName());
	R->SetStringField(TEXT("row"), RowName);
	R->SetObjectField(TEXT("changes"), Changes);
	return R;
}

TSharedPtr<FJsonObject> FAssetEditCommands::HandleSetAssetProperty(const TSharedPtr<FJsonObject>& Params)
{
	FString AssetPath, PropertyPath;
	if (!Params->TryGetStringField(TEXT("asset_path"), AssetPath)) { return FCommonUtils::CreateErrorResponse(TEXT("Missing 'asset_path' parameter")); }
	if (!Params->TryGetStringField(TEXT("property_path"), PropertyPath)) { return FCommonUtils::CreateErrorResponse(TEXT("Missing 'property_path' parameter (e.g. Health or Stats.MaxHealth or Items[2].Name)")); }
	if (!Params->HasField(TEXT("value"))) { return FCommonUtils::CreateErrorResponse(TEXT("Missing 'value' parameter")); }
	FString Target = TEXT("auto");
	Params->TryGetStringField(TEXT("target"), Target);

	FString Error;
	UObject* Asset = LoadGameAsset(AssetPath, Error);
	if (!Asset) { return FCommonUtils::CreateErrorResponse(Error); }

	// A Blueprint's values live on its class defaults (CDO); target "asset" edits the Blueprint asset object itself.
	UBlueprint* Blueprint = Cast<UBlueprint>(Asset);
	UObject* Root = Asset;
	if (Blueprint && Target != TEXT("asset"))
	{
		if (!Blueprint->GeneratedClass) { return FCommonUtils::CreateErrorResponse(TEXT("The Blueprint has no generated class (compile it first)")); }
		Root = Blueprint->GeneratedClass->GetDefaultObject();
	}

	// Walk the path.
	const UStruct* CurrentStruct = Root->GetClass();
	void* CurrentData = Root;
	UObject* CurrentOwner = Root;
	FProperty* FinalProp = nullptr;
	void* FinalAddr = nullptr;
	const TArray<FString> Tokens = SplitPath(PropertyPath);
	if (Tokens.Num() == 0) { return FCommonUtils::CreateErrorResponse(TEXT("Empty property path")); }
	for (int32 t = 0; t < Tokens.Num(); ++t)
	{
		FString Name; int32 Index;
		SplitIndex(Tokens[t], Name, Index);
		FProperty* Prop = FindPropertyByAuthoredName(CurrentStruct, Name);
		if (!Prop) { return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("%s has no property '%s'"), *CurrentStruct->GetName(), *Name)); }
		void* Addr = Prop->ContainerPtrToValuePtr<void>(CurrentData);
		FProperty* ElemProp = Prop;
		if (Index >= 0)
		{
			FArrayProperty* ArrProp = CastField<FArrayProperty>(Prop);
			if (!ArrProp) { return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("'%s' is not an array"), *Name)); }
			FScriptArrayHelper Helper(ArrProp, Addr);
			if (!Helper.IsValidIndex(Index)) { return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("%s has no element %d (size %d)"), *Name, Index, Helper.Num())); }
			Addr = Helper.GetRawPtr(Index);
			ElemProp = ArrProp->Inner;
		}
		if (t == Tokens.Num() - 1) { FinalProp = ElemProp; FinalAddr = Addr; break; }
		if (FStructProperty* StructProp = CastField<FStructProperty>(ElemProp))
		{
			CurrentStruct = StructProp->Struct; CurrentData = Addr;
		}
		else if (FObjectProperty* ObjProp = CastField<FObjectProperty>(ElemProp))
		{
			UObject* Sub = ObjProp->GetObjectPropertyValue(Addr);
			if (!Sub) { return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("'%s' is empty, so there is nothing to look inside"), *Name)); }
			CurrentStruct = Sub->GetClass(); CurrentData = Sub; CurrentOwner = Sub;
		}
		else
		{
			return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("'%s' is not a struct or object, so the path cannot continue"), *Name));
		}
	}

	const FString Old = FPropertyWriter::Export(FinalProp, FinalAddr, CurrentOwner);
	const FScopedTransaction Transaction(FText::FromString(TEXT("MCP set asset property")));
	Asset->Modify();
	CurrentOwner->Modify();
	FString SetError;
	if (!FPropertyWriter::SetFromJson(FinalProp, FinalAddr, CurrentOwner, Params->Values.FindRef(TEXT("value")), SetError))
	{
		return FCommonUtils::CreateErrorResponse(SetError);
	}
	if (Blueprint) { FBlueprintEditorUtils::MarkBlueprintAsModified(Blueprint); }
	else { Asset->MarkPackageDirty(); }

	TSharedPtr<FJsonObject> R = MakeShared<FJsonObject>();
	R->SetBoolField(TEXT("success"), true);
	R->SetStringField(TEXT("asset"), Asset->GetPathName());
	R->SetStringField(TEXT("edited"), Blueprint && Target != TEXT("asset") ? TEXT("class defaults") : TEXT("asset"));
	R->SetStringField(TEXT("property_path"), PropertyPath);
	R->SetStringField(TEXT("old_value"), Old);
	R->SetStringField(TEXT("new_value"), FPropertyWriter::Export(FinalProp, FinalAddr, CurrentOwner));
	return R;
}
