#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonObject.h"

/**
 * General-purpose commands that reach most of the editor through reflection.
 *  - create_asset  : create an asset of any class through the engine's own factory (in memory, never saved)
 *  - call_function : call any reflected function (editor libraries, subsystems, objects) with typed arguments
 * Both are write-capable. They keep the plugin's rules: /Game assets only, nothing is saved, and a deny list blocks
 * saving, deleting, quitting, console commands and scripting (use the dedicated tools for those).
 */
class UNREALENGINEMCP_API FGenericCommands
{
public:
	TSharedPtr<FJsonObject> HandleCommand(const FString& CommandType, const TSharedPtr<FJsonObject>& Params);

private:
	TSharedPtr<FJsonObject> HandleCreateAsset(const TSharedPtr<FJsonObject>& Params);
	TSharedPtr<FJsonObject> HandleCallFunction(const TSharedPtr<FJsonObject>& Params);
};
