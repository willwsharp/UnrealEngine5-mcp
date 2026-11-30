#include "Commands/AssetManageCommands.h"
#include "Commands/CommonUtils.h"

#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetRegistry/IAssetRegistry.h"
#include "AssetToolsModule.h"
#include "EditorAssetLibrary.h"
#include "IAssetTools.h"
#include "Misc/PackageName.h"

namespace
{
	// Accepts /Game/Folder/Asset or /Game/Folder/Asset.Asset and returns the package path /Game/Folder/Asset.
	bool NormalizeGamePath(const FString& In, FString& Out, FString& Error)
	{
		Out = In;
		int32 Dot;
		if (Out.FindChar('.', Dot)) { Out.LeftInline(Dot); }
		if (!Out.StartsWith(TEXT("/Game/")) || Out.Contains(TEXT("..")) || Out.EndsWith(TEXT("/")))
		{
			Error = FString::Printf(TEXT("'%s' is not a /Game asset path"), *In);
			return false;
		}
		return true;
	}

	TArray<FString> Referencers(const FString& PackagePath)
	{
		TArray<FName> Names;
		IAssetRegistry::Get()->GetReferencers(FName(*PackagePath), Names, UE::AssetRegistry::EDependencyCategory::Package);
		TArray<FString> Out;
		for (const FName& N : Names)
		{
			const FString S = N.ToString();
			if (S != PackagePath) { Out.Add(S); }
		}
		Out.Sort();
		return Out;
	}

	TSharedPtr<FJsonValue> StringArray(const TArray<FString>& In)
	{
		TArray<TSharedPtr<FJsonValue>> A;
		for (const FString& S : In) { A.Add(MakeShared<FJsonValueString>(S)); }
		return MakeShared<FJsonValueArray>(A);
	}
}

TSharedPtr<FJsonObject> FAssetManageCommands::HandleCommand(const FString& CommandType, const TSharedPtr<FJsonObject>& Params)
{
	FString Error;
	bool bApply = false, bForce = false;
	Params->TryGetBoolField(TEXT("apply"), bApply);
	Params->TryGetBoolField(TEXT("force"), bForce);

	TSharedPtr<FJsonObject> R = MakeShared<FJsonObject>();
	R->SetBoolField(TEXT("success"), true);

	if (CommandType == TEXT("delete_asset"))
	{
		FString Path, Raw;
		if (!Params->TryGetStringField(TEXT("asset_path"), Raw)) { return FCommonUtils::CreateErrorResponse(TEXT("Missing 'asset_path' parameter")); }
		if (!NormalizeGamePath(Raw, Path, Error)) { return FCommonUtils::CreateErrorResponse(Error); }
		if (!UEditorAssetLibrary::DoesAssetExist(Path)) { return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("Asset not found: %s"), *Path)); }
		const TArray<FString> Refs = Referencers(Path);
		R->SetStringField(TEXT("asset"), Path);
		R->SetField(TEXT("referenced_by"), StringArray(Refs));
		if (Refs.Num() > 0 && !bForce)
		{
			return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("%s is still referenced by %d asset(s), e.g. %s. Fix those first, or pass force=true."), *Path, Refs.Num(), *Refs[0]));
		}
		if (!bApply)
		{
			R->SetBoolField(TEXT("applied"), false);
			R->SetStringField(TEXT("note"), TEXT("Dry run. Deleting removes the asset file from disk. Pass apply=true to do it."));
			return R;
		}
		if (!UEditorAssetLibrary::DeleteAsset(Path)) { return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("Could not delete %s"), *Path)); }
		R->SetBoolField(TEXT("applied"), true);
		return R;
	}

	if (CommandType == TEXT("rename_asset") || CommandType == TEXT("move_asset") || CommandType == TEXT("duplicate_asset"))
	{
		const bool bDuplicate = CommandType == TEXT("duplicate_asset");
		FString Src, Dst, RawSrc, RawDst;
		if (!Params->TryGetStringField(TEXT("source_path"), RawSrc)) { return FCommonUtils::CreateErrorResponse(TEXT("Missing 'source_path' parameter")); }
		if (!Params->TryGetStringField(TEXT("dest_path"), RawDst)) { return FCommonUtils::CreateErrorResponse(TEXT("Missing 'dest_path' parameter (the full new path, e.g. /Game/Folder/NewName)")); }
		if (!NormalizeGamePath(RawSrc, Src, Error) || !NormalizeGamePath(RawDst, Dst, Error)) { return FCommonUtils::CreateErrorResponse(Error); }
		if (Src == Dst) { return FCommonUtils::CreateErrorResponse(TEXT("Source and destination are the same")); }
		if (!UEditorAssetLibrary::DoesAssetExist(Src)) { return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("Asset not found: %s"), *Src)); }
		if (UEditorAssetLibrary::DoesAssetExist(Dst)) { return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("Something already exists at %s"), *Dst)); }
		R->SetStringField(TEXT("source"), Src);
		R->SetStringField(TEXT("dest"), Dst);

		if (bDuplicate)
		{
			// IAssetTools duplicates in memory; UEditorAssetLibrary::DuplicateAsset writes the copy to disk.
			UObject* SourceObj = UEditorAssetLibrary::LoadAsset(Src);
			if (!SourceObj) { return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("Could not load %s"), *Src)); }
			IAssetTools& Tools = FModuleManager::LoadModuleChecked<FAssetToolsModule>("AssetTools").Get();
			UObject* Copy = Tools.DuplicateAsset(FPackageName::GetShortName(Dst), FPackageName::GetLongPackagePath(Dst), SourceObj);
			if (!Copy) { return FCommonUtils::CreateErrorResponse(TEXT("Duplicate failed")); }
			R->SetStringField(TEXT("note"), TEXT("The copy exists in memory only (not saved)."));
			return R;
		}

		const TArray<FString> Refs = Referencers(Src);
		R->SetField(TEXT("referenced_by"), StringArray(Refs));
		if (!bApply)
		{
			R->SetBoolField(TEXT("applied"), false);
			R->SetStringField(TEXT("note"), TEXT("Dry run. Renaming saves the renamed asset to disk, leaves a redirector and may save the assets that reference this one (listed in referenced_by). Pass apply=true to do it."));
			return R;
		}
		if (!UEditorAssetLibrary::RenameAsset(Src, Dst)) { return FCommonUtils::CreateErrorResponse(TEXT("Rename failed")); }
		R->SetBoolField(TEXT("applied"), true);
		return R;
	}

	return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("Unknown asset management command: %s"), *CommandType));
}
