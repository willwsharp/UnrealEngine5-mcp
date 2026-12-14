#include "Commands/AssetManageCommands.h"
#include "Commands/CommonUtils.h"

#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetRegistry/IAssetRegistry.h"
#include "AssetToolsModule.h"
#include "EditorAssetLibrary.h"
#include "IAssetTools.h"
#include "Misc/PackageName.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "HAL/FileManager.h"
#include "AssetImportTask.h"
#include "Factories/TextureFactory.h"
#include "Engine/Texture2D.h"
#include "ImageUtils.h"
#include "ImageCore.h"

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

	if (CommandType == TEXT("import_texture"))
	{
		FString File, Folder, Name, Compression = TEXT("Default");
		bool bOverwrite = false, bSRGB = true;
		if (!Params->TryGetStringField(TEXT("file_path"), File)) { return FCommonUtils::CreateErrorResponse(TEXT("Missing 'file_path' parameter (absolute path of a PNG/JPG/TGA file)")); }
		if (!Params->TryGetStringField(TEXT("dest_folder"), Folder)) { return FCommonUtils::CreateErrorResponse(TEXT("Missing 'dest_folder' parameter (e.g. /Game/UI/HUD)")); }
		if (!Params->TryGetStringField(TEXT("asset_name"), Name)) { return FCommonUtils::CreateErrorResponse(TEXT("Missing 'asset_name' parameter (e.g. T_Icon)")); }
		Params->TryGetStringField(TEXT("compression"), Compression);
		Params->TryGetBoolField(TEXT("overwrite"), bOverwrite);
		Params->TryGetBoolField(TEXT("srgb"), bSRGB);
		if (FPaths::IsRelative(File)) { return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("'%s' is not an absolute path"), *File)); }
		if (!FPaths::FileExists(File)) { return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("File not found: %s"), *File)); }
		const FString Ext = FPaths::GetExtension(File).ToLower();
		if (Ext != TEXT("png") && Ext != TEXT("jpg") && Ext != TEXT("jpeg") && Ext != TEXT("tga") && Ext != TEXT("bmp"))
		{
			return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("Unsupported image type '.%s' (use png, jpg, tga or bmp)"), *Ext));
		}
		if (Name.Contains(TEXT("/")) || Name.Contains(TEXT("."))) { return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("'%s' is not a valid asset name"), *Name)); }
		while (Folder.EndsWith(TEXT("/"))) { Folder.LeftChopInline(1); }
		FString Dst;
		if (!NormalizeGamePath(Folder + TEXT("/") + Name, Dst, Error)) { return FCommonUtils::CreateErrorResponse(Error); }

		TEnumAsByte<TextureCompressionSettings> TC = TC_Default;
		TextureGroup Group = TEXTUREGROUP_World;
		bool bNoMips = false;
		const FString C = Compression.ToLower();
		if (C == TEXT("userinterface2d") || C == TEXT("ui")) { TC = TC_EditorIcon; Group = TEXTUREGROUP_UI; bNoMips = true; }
		else if (C == TEXT("default")) { TC = TC_Default; }
		else if (C == TEXT("normalmap")) { TC = TC_Normalmap; bSRGB = false; }
		else if (C == TEXT("masks")) { TC = TC_Masks; bSRGB = false; }
		else if (C == TEXT("grayscale")) { TC = TC_Grayscale; }
		else if (C == TEXT("hdr")) { TC = TC_HDR; }
		else { return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("Unknown compression '%s'. Use Default, UserInterface2D, NormalMap, Masks, Grayscale or HDR"), *Compression)); }

		const bool bExists = UEditorAssetLibrary::DoesAssetExist(Dst);
		if (bExists && !bOverwrite) { return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("Something already exists at %s. Pass overwrite=true to replace it."), *Dst)); }

		UAssetImportTask* Task = NewObject<UAssetImportTask>();
		Task->AddToRoot();
		Task->Filename = File;
		Task->DestinationPath = FPackageName::GetLongPackagePath(Dst);
		Task->DestinationName = FPackageName::GetShortName(Dst);
		Task->bAutomated = true;
		Task->bReplaceExisting = bOverwrite;
		Task->bSave = false;
		Task->Factory = NewObject<UTextureFactory>();
		IAssetTools& Tools = FModuleManager::LoadModuleChecked<FAssetToolsModule>("AssetTools").Get();
		Tools.ImportAssetTasks({ Task });
		UTexture2D* Tex = nullptr;
		for (UObject* Obj : Task->GetObjects()) { Tex = Cast<UTexture2D>(Obj); if (Tex) { break; } }
		Task->RemoveFromRoot();
		if (!Tex) { return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("Import failed for %s (see the editor log)"), *File)); }

		Tex->Modify();
		Tex->CompressionSettings = TC;
		Tex->LODGroup = Group;
		Tex->SRGB = bSRGB;
		if (bNoMips) { Tex->MipGenSettings = TMGS_NoMipmaps; }
		Tex->PostEditChange();
		Tex->MarkPackageDirty();

		R->SetStringField(TEXT("asset"), Dst);
		R->SetNumberField(TEXT("width"), Tex->Source.GetSizeX());
		R->SetNumberField(TEXT("height"), Tex->Source.GetSizeY());
		R->SetStringField(TEXT("compression"), Compression);
		R->SetBoolField(TEXT("srgb"), Tex->SRGB);
		R->SetBoolField(TEXT("replaced"), bExists);
		R->SetStringField(TEXT("note"), TEXT("The texture exists in memory only (not saved). Use save_asset to save it."));
		return R;
	}

	if (CommandType == TEXT("export_texture"))
	{
		FString Raw, Path, File;
		if (!Params->TryGetStringField(TEXT("asset_path"), Raw)) { return FCommonUtils::CreateErrorResponse(TEXT("Missing 'asset_path' parameter")); }
		if (!Params->TryGetStringField(TEXT("file_path"), File)) { return FCommonUtils::CreateErrorResponse(TEXT("Missing 'file_path' parameter (absolute path of the PNG to write)")); }
		if (!NormalizeGamePath(Raw, Path, Error)) { return FCommonUtils::CreateErrorResponse(Error); }
		if (FPaths::IsRelative(File)) { return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("'%s' is not an absolute path"), *File)); }
		if (!File.EndsWith(TEXT(".png"), ESearchCase::IgnoreCase)) { return FCommonUtils::CreateErrorResponse(TEXT("'file_path' must end in .png")); }
		if (!UEditorAssetLibrary::DoesAssetExist(Path)) { return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("Asset not found: %s"), *Path)); }
		UTexture2D* Tex = Cast<UTexture2D>(UEditorAssetLibrary::LoadAsset(Path));
		if (!Tex) { return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("%s is not a Texture2D"), *Path)); }
		if (!Tex->Source.IsValid()) { return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("%s has no source data to export"), *Path)); }
		FImage Image;
		if (!Tex->Source.GetMipImage(Image, 0, 0, 0)) { return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("Could not read the source image of %s"), *Path)); }
		FImage Out;
		Image.CopyTo(Out, ERawImageFormat::BGRA8, Tex->SRGB ? EGammaSpace::sRGB : EGammaSpace::Linear);
		IFileManager::Get().MakeDirectory(*FPaths::GetPath(File), true);
		if (!FImageUtils::SaveImageByExtension(*File, Out)) { return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("Could not write %s"), *File)); }
		R->SetStringField(TEXT("asset"), Path);
		R->SetStringField(TEXT("file_path"), File);
		R->SetNumberField(TEXT("width"), Out.SizeX);
		R->SetNumberField(TEXT("height"), Out.SizeY);
		R->SetNumberField(TEXT("bytes"), (double)IFileManager::Get().FileSize(*File));
		return R;
	}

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
