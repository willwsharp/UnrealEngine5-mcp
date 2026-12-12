#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonObject.h"

/**
 * Widget Blueprint EDIT commands. They change the Widget Blueprint in memory (undoable, marked modified)
 * and never save it; compile afterwards with get_blueprint_compile_messages.
 *  - set_widget_property      : set a property on a widget in the designer tree (text, visibility, ...)
 *  - set_widget_slot_property : set a property on a widget's slot (padding, alignment, size, ...)
 *  - add_widget               : add a new widget under a panel (or as the root of an empty tree)
 *  - remove_widget            : remove a widget that has no children (never the root)
 *  - add_widget_animation     : add a UMG animation (translation / scale / rotation / opacity tracks, bound by widget name)
 * All take blueprint_name (asset name) and blueprint_path (the FOLDER), like the other Blueprint commands.
 */
class UNREALENGINEMCP_API FWidgetCommands
{
public:
	TSharedPtr<FJsonObject> HandleCommand(const FString& CommandType, const TSharedPtr<FJsonObject>& Params);

private:
	TSharedPtr<FJsonObject> HandleSetWidgetProperty(const TSharedPtr<FJsonObject>& Params, bool bSlot);
	TSharedPtr<FJsonObject> HandleAddWidget(const TSharedPtr<FJsonObject>& Params);
	TSharedPtr<FJsonObject> HandleRemoveWidget(const TSharedPtr<FJsonObject>& Params);
	TSharedPtr<FJsonObject> HandleMoveWidget(const TSharedPtr<FJsonObject>& Params);
	TSharedPtr<FJsonObject> HandleAddWidgetAnimation(const TSharedPtr<FJsonObject>& Params);
};
