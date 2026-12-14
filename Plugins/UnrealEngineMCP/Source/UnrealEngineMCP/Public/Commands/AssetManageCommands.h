#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonObject.h"

/**
 * Asset management commands (rename, move, duplicate, delete) for /Game assets.
 *  - duplicate_asset : copy an asset to a new path; the copy exists in memory only (unsaved)
 *  - rename_asset    : rename or move (same operation: dest_path is the full new path); leaves a redirector on disk
 *  - delete_asset    : delete an asset; refuses if anything still references it unless force is true
 *  - import_texture  : import a PNG/JPG/TGA/BMP file from disk as a Texture2D; in memory only (unsaved)
 *  - export_texture  : write a Texture2D's source image to a PNG file on disk
 * rename_asset and delete_asset change files on disk, so they only report what they would do until apply is true.
 */
class UNREALENGINEMCP_API FAssetManageCommands
{
public:
	TSharedPtr<FJsonObject> HandleCommand(const FString& CommandType, const TSharedPtr<FJsonObject>& Params);
};
