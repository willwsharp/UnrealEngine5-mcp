#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonObject.h"

/**
 * Structural Blueprint and enum edits that the node tools cannot do. All are in memory only (never saved).
 *  - add_function_graph : add a new function to a Blueprint, optionally with typed inputs and outputs
 *  - add_function_pin   : add a typed input or output parameter to an existing function graph
 *  - delete_function_graph : remove a user function graph (refuses event graphs, macros, dispatcher signatures)
 *  - rename_function_graph : rename a user function graph (call nodes follow)
 *  - add_event_dispatcher : add an event dispatcher (multicast delegate variable plus signature graph) with typed inputs
 *  - create_user_enum  : create a new UserDefinedEnum asset with named entries
 *  - add_enum_entry     : append an entry to an existing UserDefinedEnum
 * Type strings match add_blueprint_variable (Boolean, Integer, Float, String, Name, Text, GameplayTag, Object,
 * Class, Enum, Struct), plus is_array. Object and Class sub_type can be a class name or a /Game Blueprint path.
 * Enum sub_type is a /Game enum path.
 */
class UNREALENGINEMCP_API FGraphStructCommands
{
public:
	TSharedPtr<FJsonObject> HandleCommand(const FString& CommandType, const TSharedPtr<FJsonObject>& Params);
};
