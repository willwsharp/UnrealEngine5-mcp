#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonValue.h"

class FProperty;
class UObject;

/**
 * Writes a JSON value into any reflected property. Handles bool, numbers, enums (by name, display name or number),
 * strings, names, FText (JSON string), structs (JSON object or Unreal text form), FGameplayTag (JSON string, must be
 * a registered tag), FGameplayTagContainer (array of strings), object / soft object / class references (asset path
 * string, empty or null clears) and arrays of those. Maps and sets are not supported.
 */
struct UNREALENGINEMCP_API FPropertyWriter
{
	static bool SetFromJson(FProperty* Prop, void* ValuePtr, UObject* Owner, const TSharedPtr<FJsonValue>& Value, FString& OutError);
	static FString Export(const FProperty* Prop, const void* ValuePtr, const UObject* Owner);
};
