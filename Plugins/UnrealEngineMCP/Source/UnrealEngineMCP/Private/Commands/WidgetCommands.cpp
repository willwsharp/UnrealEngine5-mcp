#include "Commands/WidgetCommands.h"
#include "Commands/CommonUtils.h"
#include "Commands/PropertyWriter.h"

#include "Components/PanelSlot.h"
#include "Components/PanelWidget.h"
#include "Components/Widget.h"
#include "Blueprint/WidgetTree.h"
#include "JsonObjectConverter.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "UObject/TextProperty.h"
#include "UObject/UnrealType.h"
#include "ScopedTransaction.h"
#include "UObject/UObjectGlobals.h"
#include "WidgetBlueprint.h"

namespace
{
	// Finds the Widget Blueprint named by blueprint_name / blueprint_path (a FOLDER, like the other Blueprint commands).
	UWidgetBlueprint* LoadWidgetBlueprint(const TSharedPtr<FJsonObject>& Params, FString& OutError)
	{
		FString Name, Path;
		if (!Params->TryGetStringField(TEXT("blueprint_name"), Name))
		{
			OutError = TEXT("Missing 'blueprint_name' parameter");
			return nullptr;
		}
		if (!Params->TryGetStringField(TEXT("blueprint_path"), Path))
		{
			OutError = TEXT("Missing 'blueprint_path' parameter (the FOLDER, e.g. /Game/UI/Debug/)");
			return nullptr;
		}
		UBlueprint* BP = FCommonUtils::FindBlueprint(Name, Path);
		UWidgetBlueprint* WidgetBP = Cast<UWidgetBlueprint>(BP);
		if (!WidgetBP || !WidgetBP->WidgetTree)
		{
			OutError = FString::Printf(TEXT("Widget Blueprint not found: %s in %s"), *Name, *Path);
			return nullptr;
		}
		return WidgetBP;
	}

	UClass* ResolveWidgetClass(const FString& Name)
	{
		UClass* Class = nullptr;
		if (Name.StartsWith(TEXT("/")))
		{
			// A widget Blueprint class, e.g. /Game/UI/BaseWidgets/WBP_Text.WBP_Text_C
			Class = LoadClass<UWidget>(nullptr, *Name);
		}
		else
		{
			Class = FindObject<UClass>(nullptr, *(TEXT("/Script/UMG.") + Name));
		}
		return (Class && Class->IsChildOf(UWidget::StaticClass()) && !Class->HasAnyClassFlags(CLASS_Abstract)) ? Class : nullptr;
	}

	// Sets a widget or slot property through the shared writer (text, structs, enums, gameplay tags, asset references).
	bool SetWidgetProperty(UObject* Target, const FString& PropertyName, const TSharedPtr<FJsonValue>& Value, FString& OutError)
	{
		FProperty* Prop = Target->GetClass()->FindPropertyByName(FName(*PropertyName));
		if (!Prop)
		{
			OutError = FString::Printf(TEXT("%s has no property '%s'"), *Target->GetClass()->GetName(), *PropertyName);
			return false;
		}
		return FPropertyWriter::SetFromJson(Prop, Prop->ContainerPtrToValuePtr<void>(Target), Target, Value, OutError);
	}

	FString ExportProperty(const UObject* Object, const FString& PropertyName)
	{
		if (const FProperty* Prop = Object->GetClass()->FindPropertyByName(FName(*PropertyName)))
		{
			FString Text;
			Prop->ExportText_InContainer(0, Text, Object, Object, nullptr, PPF_None);
			return Text;
		}
		return FString();
	}
}

TSharedPtr<FJsonObject> FWidgetCommands::HandleCommand(const FString& CommandType, const TSharedPtr<FJsonObject>& Params)
{
	if (CommandType == TEXT("set_widget_property")) return HandleSetWidgetProperty(Params, false);
	if (CommandType == TEXT("set_widget_slot_property")) return HandleSetWidgetProperty(Params, true);
	if (CommandType == TEXT("add_widget")) return HandleAddWidget(Params);
	if (CommandType == TEXT("remove_widget")) return HandleRemoveWidget(Params);
	if (CommandType == TEXT("move_widget")) return HandleMoveWidget(Params);
	return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("Unknown widget command: %s"), *CommandType));
}

TSharedPtr<FJsonObject> FWidgetCommands::HandleSetWidgetProperty(const TSharedPtr<FJsonObject>& Params, bool bSlot)
{
	FString Error;
	UWidgetBlueprint* WidgetBP = LoadWidgetBlueprint(Params, Error);
	if (!WidgetBP) { return FCommonUtils::CreateErrorResponse(Error); }

	FString WidgetName, PropertyName;
	if (!Params->TryGetStringField(TEXT("widget_name"), WidgetName)) { return FCommonUtils::CreateErrorResponse(TEXT("Missing 'widget_name' parameter")); }
	if (!Params->TryGetStringField(TEXT("property_name"), PropertyName)) { return FCommonUtils::CreateErrorResponse(TEXT("Missing 'property_name' parameter")); }
	if (!Params->HasField(TEXT("value"))) { return FCommonUtils::CreateErrorResponse(TEXT("Missing 'value' parameter")); }

	UWidget* Widget = WidgetBP->WidgetTree->FindWidget(FName(*WidgetName));
	if (!Widget)
	{
		return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("Widget not found: %s"), *WidgetName));
	}
	UObject* Target = bSlot ? static_cast<UObject*>(Widget->Slot) : static_cast<UObject*>(Widget);
	if (!Target)
	{
		return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("Widget %s has no slot (it is the root)"), *WidgetName));
	}
	if (!Target->GetClass()->FindPropertyByName(FName(*PropertyName)))
	{
		return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("%s has no property '%s'"), *Target->GetClass()->GetName(), *PropertyName));
	}

	const FString OldValue = ExportProperty(Target, PropertyName);
	const FScopedTransaction Transaction(FText::FromString(TEXT("MCP set widget property")));
	WidgetBP->Modify();
	Target->Modify();

	FString SetError;
	if (!SetWidgetProperty(Target, PropertyName, Params->Values.FindRef(TEXT("value")), SetError))
	{
		return FCommonUtils::CreateErrorResponse(SetError);
	}
	FBlueprintEditorUtils::MarkBlueprintAsModified(WidgetBP);

	TSharedPtr<FJsonObject> R = MakeShared<FJsonObject>();
	R->SetBoolField(TEXT("success"), true);
	R->SetStringField(TEXT("widget"), WidgetName);
	R->SetStringField(TEXT("target"), bSlot ? TEXT("slot") : TEXT("widget"));
	R->SetStringField(TEXT("property"), PropertyName);
	R->SetStringField(TEXT("old_value"), OldValue);
	R->SetStringField(TEXT("new_value"), ExportProperty(Target, PropertyName));
	return R;
}

TSharedPtr<FJsonObject> FWidgetCommands::HandleAddWidget(const TSharedPtr<FJsonObject>& Params)
{
	FString Error;
	UWidgetBlueprint* WidgetBP = LoadWidgetBlueprint(Params, Error);
	if (!WidgetBP) { return FCommonUtils::CreateErrorResponse(Error); }

	FString ClassName, WidgetName, ParentName;
	if (!Params->TryGetStringField(TEXT("widget_class"), ClassName)) { return FCommonUtils::CreateErrorResponse(TEXT("Missing 'widget_class' parameter (e.g. TextBlock, VerticalBox, or /Game/UI/.../WBP_X.WBP_X_C)")); }
	if (!Params->TryGetStringField(TEXT("widget_name"), WidgetName)) { return FCommonUtils::CreateErrorResponse(TEXT("Missing 'widget_name' parameter")); }
	Params->TryGetStringField(TEXT("parent_name"), ParentName);
	bool bIsVariable = false;
	Params->TryGetBoolField(TEXT("is_variable"), bIsVariable);

	UWidgetTree* Tree = WidgetBP->WidgetTree;
	UClass* WidgetClass = ResolveWidgetClass(ClassName);
	if (!WidgetClass)
	{
		return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("Unknown or abstract widget class: %s"), *ClassName));
	}
	if (Tree->FindWidget(FName(*WidgetName)))
	{
		return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("A widget named %s already exists"), *WidgetName));
	}

	UPanelWidget* Parent = nullptr;
	if (ParentName.IsEmpty())
	{
		if (Tree->RootWidget)
		{
			return FCommonUtils::CreateErrorResponse(TEXT("'parent_name' is required: the tree already has a root widget"));
		}
	}
	else
	{
		Parent = Cast<UPanelWidget>(Tree->FindWidget(FName(*ParentName)));
		if (!Parent)
		{
			return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("Parent not found, or it is not a panel: %s"), *ParentName));
		}
		if (!Parent->CanAddMoreChildren())
		{
			return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("%s cannot take more children"), *ParentName));
		}
	}

	const FScopedTransaction Transaction(FText::FromString(TEXT("MCP add widget")));
	WidgetBP->Modify();
	Tree->Modify();

	UWidget* NewWidget = Tree->ConstructWidget<UWidget>(WidgetClass, FName(*WidgetName));
	if (!NewWidget)
	{
		return FCommonUtils::CreateErrorResponse(TEXT("Failed to construct the widget"));
	}
	NewWidget->bIsVariable = bIsVariable;
	if (Parent)
	{
		if (!Parent->AddChild(NewWidget))
		{
			return FCommonUtils::CreateErrorResponse(TEXT("The parent refused the new child"));
		}
	}
	else
	{
		Tree->RootWidget = NewWidget;
	}
	FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(WidgetBP);

	TSharedPtr<FJsonObject> R = MakeShared<FJsonObject>();
	R->SetBoolField(TEXT("success"), true);
	R->SetStringField(TEXT("widget"), NewWidget->GetName());
	R->SetStringField(TEXT("class"), WidgetClass->GetName());
	R->SetStringField(TEXT("parent"), Parent ? Parent->GetName() : FString());
	return R;
}

TSharedPtr<FJsonObject> FWidgetCommands::HandleRemoveWidget(const TSharedPtr<FJsonObject>& Params)
{
	FString Error;
	UWidgetBlueprint* WidgetBP = LoadWidgetBlueprint(Params, Error);
	if (!WidgetBP) { return FCommonUtils::CreateErrorResponse(Error); }

	FString WidgetName;
	if (!Params->TryGetStringField(TEXT("widget_name"), WidgetName)) { return FCommonUtils::CreateErrorResponse(TEXT("Missing 'widget_name' parameter")); }

	UWidgetTree* Tree = WidgetBP->WidgetTree;
	UWidget* Widget = Tree->FindWidget(FName(*WidgetName));
	if (!Widget)
	{
		return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("Widget not found: %s"), *WidgetName));
	}
	if (Widget == Tree->RootWidget)
	{
		return FCommonUtils::CreateErrorResponse(TEXT("Refusing to remove the root widget"));
	}
	if (const UPanelWidget* Panel = Cast<UPanelWidget>(Widget))
	{
		if (Panel->GetChildrenCount() > 0)
		{
			return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("%s still has %d children; remove them first"), *WidgetName, Panel->GetChildrenCount()));
		}
	}

	const FScopedTransaction Transaction(FText::FromString(TEXT("MCP remove widget")));
	WidgetBP->Modify();
	Tree->Modify();
	if (!Tree->RemoveWidget(Widget))
	{
		return FCommonUtils::CreateErrorResponse(TEXT("The widget tree refused to remove it"));
	}
	FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(WidgetBP);

	TSharedPtr<FJsonObject> R = MakeShared<FJsonObject>();
	R->SetBoolField(TEXT("success"), true);
	R->SetStringField(TEXT("removed"), WidgetName);
	return R;
}

TSharedPtr<FJsonObject> FWidgetCommands::HandleMoveWidget(const TSharedPtr<FJsonObject>& Params)
{
	FString Error;
	UWidgetBlueprint* WidgetBP = LoadWidgetBlueprint(Params, Error);
	if (!WidgetBP) { return FCommonUtils::CreateErrorResponse(Error); }

	FString WidgetName, NewParentName;
	if (!Params->TryGetStringField(TEXT("widget_name"), WidgetName)) { return FCommonUtils::CreateErrorResponse(TEXT("Missing 'widget_name' parameter")); }
	if (!Params->TryGetStringField(TEXT("new_parent_name"), NewParentName)) { return FCommonUtils::CreateErrorResponse(TEXT("Missing 'new_parent_name' parameter")); }
	double IndexD = -1;
	Params->TryGetNumberField(TEXT("index"), IndexD);
	const int32 Index = static_cast<int32>(IndexD);

	UWidgetTree* Tree = WidgetBP->WidgetTree;
	UWidget* Widget = Tree->FindWidget(FName(*WidgetName));
	if (!Widget) { return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("Widget not found: %s"), *WidgetName)); }
	if (Widget == Tree->RootWidget) { return FCommonUtils::CreateErrorResponse(TEXT("Refusing to move the root widget")); }
	UPanelWidget* NewParent = Cast<UPanelWidget>(Tree->FindWidget(FName(*NewParentName)));
	if (!NewParent) { return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("New parent not found, or it is not a panel: %s"), *NewParentName)); }

	// A widget cannot move into itself or into one of its own descendants.
	for (const UWidget* Cursor = NewParent; Cursor; Cursor = Cursor->GetParent())
	{
		if (Cursor == Widget) { return FCommonUtils::CreateErrorResponse(TEXT("A widget cannot be moved into itself or its own children")); }
	}
	UPanelWidget* OldParent = Widget->GetParent();
	if (NewParent != OldParent && !NewParent->CanAddMoreChildren())
	{
		return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("%s cannot take more children"), *NewParentName));
	}

	const FScopedTransaction Transaction(FText::FromString(TEXT("MCP move widget")));
	WidgetBP->Modify();
	Tree->Modify();
	if (OldParent) { OldParent->Modify(); OldParent->RemoveChild(Widget); }
	NewParent->Modify();
	UPanelSlot* NewSlot = (Index >= 0 && Index <= NewParent->GetChildrenCount()) ? NewParent->InsertChildAt(Index, Widget) : NewParent->AddChild(Widget);
	if (!NewSlot)
	{
		// put it back where it was so a refusal does not lose the widget
		if (OldParent) { OldParent->AddChild(Widget); }
		return FCommonUtils::CreateErrorResponse(TEXT("The new parent refused the widget (it was left where it was)"));
	}
	FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(WidgetBP);

	TSharedPtr<FJsonObject> R = MakeShared<FJsonObject>();
	R->SetBoolField(TEXT("success"), true);
	R->SetStringField(TEXT("widget"), WidgetName);
	R->SetStringField(TEXT("old_parent"), OldParent ? OldParent->GetName() : FString());
	R->SetStringField(TEXT("new_parent"), NewParentName);
	R->SetNumberField(TEXT("index"), NewParent->GetChildIndex(Widget));
	return R;
}
