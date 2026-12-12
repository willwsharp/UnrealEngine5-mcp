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
#include "Animation/WidgetAnimation.h"
#include "Animation/MovieScene2DTransformSection.h"
#include "Animation/MovieScene2DTransformTrack.h"
#include "MovieScene.h"
#include "Sections/MovieSceneFloatSection.h"
#include "Tracks/MovieSceneFloatTrack.h"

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
	if (CommandType == TEXT("add_widget_animation")) return HandleAddWidgetAnimation(Params);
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

namespace
{
	enum class EAnimProp : uint8 { TranslationX, TranslationY, ScaleX, ScaleY, ScaleBoth, Rotation, Opacity };

	// Accepts "RenderTransform.Translation.X", "translation_x", "scale", "RenderOpacity", "opacity", ...
	bool ParseAnimProperty(const FString& In, EAnimProp& Out)
	{
		FString S;
		for (const TCHAR C : In) { if (FChar::IsAlnum(C)) { S.AppendChar(FChar::ToLower(C)); } }
		S.RemoveFromStart(TEXT("rendertransform"));
		S.RemoveFromStart(TEXT("render"));
		if (S == TEXT("opacity")) { Out = EAnimProp::Opacity; return true; }
		if (S == TEXT("translationx") || S == TEXT("translatex") || S == TEXT("x")) { Out = EAnimProp::TranslationX; return true; }
		if (S == TEXT("translationy") || S == TEXT("translatey") || S == TEXT("y")) { Out = EAnimProp::TranslationY; return true; }
		if (S == TEXT("scalex")) { Out = EAnimProp::ScaleX; return true; }
		if (S == TEXT("scaley")) { Out = EAnimProp::ScaleY; return true; }
		if (S == TEXT("scale")) { Out = EAnimProp::ScaleBoth; return true; }
		if (S == TEXT("rotation") || S == TEXT("angle")) { Out = EAnimProp::Rotation; return true; }
		return false;
	}

	struct FAnimKey { double Time; float Value; };

	struct FAnimTrackSpec
	{
		FString WidgetName;
		EAnimProp Property;
		TArray<FAnimKey> Keys;
		bool bEaseOut = false;
	};

	// Adds the keys to one channel. Ease out is built from linear keys sampled on a cubic ease-out curve,
	// so it does not depend on tangent units.
	void AddKeys(FMovieSceneFloatChannel& Channel, const FAnimTrackSpec& Spec, const FFrameRate& TickRes)
	{
		constexpr int32 EaseSteps = 10;
		// A key at an existing time replaces that key, so appending the same keys twice does not duplicate them.
		auto SetKey = [&Channel](FFrameNumber Frame, float Value)
		{
			FMovieSceneFloatValue Key(Value);
			Key.InterpMode = RCIM_Linear;
			Key.TangentMode = RCTM_Auto;
			Channel.GetData().UpdateOrAddKey(Frame, Key);
		};
		for (int32 i = 0; i < Spec.Keys.Num(); ++i)
		{
			const FAnimKey& K = Spec.Keys[i];
			if (Spec.bEaseOut && i > 0 && !FMath::IsNearlyEqual(Spec.Keys[i - 1].Value, K.Value))
			{
				const FAnimKey& P = Spec.Keys[i - 1];
				for (int32 Step = 1; Step < EaseSteps; ++Step)
				{
					const double S = static_cast<double>(Step) / EaseSteps;
					const double Eased = 1.0 - FMath::Pow(1.0 - S, 3.0);
					SetKey(TickRes.AsFrameNumber(P.Time + (K.Time - P.Time) * S), static_cast<float>(P.Value + (K.Value - P.Value) * Eased));
				}
			}
			SetKey(TickRes.AsFrameNumber(K.Time), K.Value);
		}
		Channel.AutoSetTangents();
	}
}

TSharedPtr<FJsonObject> FWidgetCommands::HandleAddWidgetAnimation(const TSharedPtr<FJsonObject>& Params)
{
	FString Error;
	UWidgetBlueprint* WidgetBP = LoadWidgetBlueprint(Params, Error);
	if (!WidgetBP) { return FCommonUtils::CreateErrorResponse(Error); }

	FString AnimName;
	if (!Params->TryGetStringField(TEXT("animation_name"), AnimName) || AnimName.IsEmpty()) { return FCommonUtils::CreateErrorResponse(TEXT("Missing 'animation_name' parameter")); }
	double Length = 0;
	if (!Params->TryGetNumberField(TEXT("length"), Length) || Length <= 0) { return FCommonUtils::CreateErrorResponse(TEXT("'length' (seconds) must be greater than 0")); }
	const TArray<TSharedPtr<FJsonValue>>* TrackArr = nullptr;
	if (!Params->TryGetArrayField(TEXT("tracks"), TrackArr) || !TrackArr || TrackArr->Num() == 0) { return FCommonUtils::CreateErrorResponse(TEXT("'tracks' must be a non-empty list")); }

	// append_to_existing adds keys to tracks of an animation that is already there (new tracks are created when missing).
	bool bAppend = false;
	Params->TryGetBoolField(TEXT("append_to_existing"), bAppend);

	// Name must not clash with another animation, a widget, or a variable (they all become properties on the class).
	const FName AnimFName(*AnimName);
	UWidgetAnimation* ExistingAnim = nullptr;
	for (UWidgetAnimation* Existing : WidgetBP->Animations)
	{
		if (Existing && Existing->GetFName() == AnimFName) { ExistingAnim = Existing; }
	}
	if (bAppend)
	{
		if (!ExistingAnim || !ExistingAnim->MovieScene) { return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("Animation not found: %s"), *AnimName)); }
	}
	else
	{
		if (ExistingAnim) { return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("An animation named %s already exists"), *AnimName)); }
		if (WidgetBP->WidgetTree->FindWidget(AnimFName)) { return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("A widget named %s already exists"), *AnimName)); }
		for (const FBPVariableDescription& Var : WidgetBP->NewVariables)
		{
			if (Var.VarName == AnimFName) { return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("A variable named %s already exists"), *AnimName)); }
		}
	}

	// Parse and check everything first so a bad track leaves the Blueprint untouched.
	TArray<FAnimTrackSpec> Specs;
	for (const TSharedPtr<FJsonValue>& TV : *TrackArr)
	{
		const TSharedPtr<FJsonObject>* TO = nullptr;
		if (!TV->TryGetObject(TO) || !TO) { return FCommonUtils::CreateErrorResponse(TEXT("Each track must be an object")); }
		FAnimTrackSpec Spec;
		FString PropText, Interp;
		if (!(*TO)->TryGetStringField(TEXT("widget_name"), Spec.WidgetName)) { return FCommonUtils::CreateErrorResponse(TEXT("Each track needs 'widget_name'")); }
		if (!(*TO)->TryGetStringField(TEXT("property"), PropText)) { return FCommonUtils::CreateErrorResponse(TEXT("Each track needs 'property'")); }
		if (!ParseAnimProperty(PropText, Spec.Property))
		{
			return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("Unknown animation property '%s' (use translation_x, translation_y, scale, scale_x, scale_y, rotation, opacity)"), *PropText));
		}
		if (!WidgetBP->WidgetTree->FindWidget(FName(*Spec.WidgetName)))
		{
			return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("Widget not found: %s"), *Spec.WidgetName));
		}
		if ((*TO)->TryGetStringField(TEXT("interpolation"), Interp) && !Interp.IsEmpty())
		{
			const FString I = Interp.ToLower().Replace(TEXT("_"), TEXT("")).Replace(TEXT(" "), TEXT("")).Replace(TEXT("-"), TEXT(""));
			if (I == TEXT("easeout") || I == TEXT("cubic")) { Spec.bEaseOut = true; }
			else if (I != TEXT("linear")) { return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("Unknown interpolation '%s' (use linear or ease_out)"), *Interp)); }
		}
		const TArray<TSharedPtr<FJsonValue>>* KeyArr = nullptr;
		if (!(*TO)->TryGetArrayField(TEXT("keys"), KeyArr) || !KeyArr || KeyArr->Num() == 0) { return FCommonUtils::CreateErrorResponse(TEXT("Each track needs a non-empty 'keys' list of {time, value}")); }
		for (const TSharedPtr<FJsonValue>& KV : *KeyArr)
		{
			const TSharedPtr<FJsonObject>* KO = nullptr;
			double T = 0, V = 0;
			if (!KV->TryGetObject(KO) || !KO || !(*KO)->TryGetNumberField(TEXT("time"), T) || !(*KO)->TryGetNumberField(TEXT("value"), V))
			{
				return FCommonUtils::CreateErrorResponse(TEXT("Each key must be {time, value} with numbers"));
			}
			if (T < 0 || T > Length) { return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("Key time %g is outside 0..%g"), T, Length)); }
			if (Spec.Keys.Num() > 0 && T <= Spec.Keys.Last().Time) { return FCommonUtils::CreateErrorResponse(TEXT("Key times must increase")); }
			Spec.Keys.Add({ T, static_cast<float>(V) });
		}
		Specs.Add(MoveTemp(Spec));
	}

	const FScopedTransaction Transaction(FText::FromString(TEXT("MCP add widget animation")));
	WidgetBP->Modify();

	UWidgetAnimation* Anim = ExistingAnim;
	if (!bAppend)
	{
		Anim = NewObject<UWidgetAnimation>(WidgetBP, AnimFName, RF_Transactional);
		Anim->MovieScene = NewObject<UMovieScene>(Anim, FName("MovieScene"), RF_Transactional);
		Anim->SetDisplayLabel(AnimName);
		Anim->MovieScene->SetDisplayRate(FFrameRate(20, 1));
	}
	else
	{
		Anim->Modify();
		Anim->MovieScene->Modify();
	}
	UMovieScene* MS = Anim->MovieScene;
	const FFrameRate TickRes = MS->GetTickResolution();
	FFrameNumber EndFrame = TickRes.AsFrameNumber(Length);
	if (!bAppend) { MS->SetPlaybackRange(FFrameNumber(0), EndFrame.Value); }
	else if (MS->GetPlaybackRange().HasUpperBound()) { EndFrame = MS->GetPlaybackRange().GetUpperBoundValue(); }
	const TRange<FFrameNumber> SectionRange = TRange<FFrameNumber>::Inclusive(FFrameNumber(0), EndFrame);

	TMap<FString, FGuid> Bindings;
	TMap<FString, UMovieScene2DTransformSection*> TransformSections;
	TMap<FString, UMovieSceneFloatSection*> OpacitySections;
	int32 KeyCount = 0;

	for (const FAnimTrackSpec& Spec : Specs)
	{
		UWidget* Widget = WidgetBP->WidgetTree->FindWidget(FName(*Spec.WidgetName));
		FGuid& Guid = Bindings.FindOrAdd(Spec.WidgetName);
		if (!Guid.IsValid() && bAppend)
		{
			for (const FWidgetAnimationBinding& B : Anim->AnimationBindings)
			{
				if (B.WidgetName == Widget->GetFName() && !B.bIsRootWidget && B.SlotWidgetName.IsNone()) { Guid = B.AnimationGuid; break; }
			}
		}
		if (!Guid.IsValid())
		{
			Guid = MS->AddPossessable(Spec.WidgetName, Widget->GetClass());
			FWidgetAnimationBinding Binding;
			Binding.AnimationGuid = Guid;
			Binding.WidgetName = Widget->GetFName();
			Anim->AnimationBindings.Add(Binding);
		}

		if (Spec.Property == EAnimProp::Opacity)
		{
			UMovieSceneFloatSection*& Section = OpacitySections.FindOrAdd(Spec.WidgetName);
			if (!Section)
			{
				UMovieSceneFloatTrack* Track = bAppend ? MS->FindTrack<UMovieSceneFloatTrack>(Guid, FName("RenderOpacity")) : nullptr;
				if (Track && Track->GetAllSections().Num() > 0)
				{
					Section = Cast<UMovieSceneFloatSection>(Track->GetAllSections()[0]);
					Section->Modify();
				}
				if (!Section)
				{
					if (!Track)
					{
						Track = MS->AddTrack<UMovieSceneFloatTrack>(Guid);
						Track->SetPropertyNameAndPath(FName("RenderOpacity"), TEXT("RenderOpacity"));
					}
					Section = Cast<UMovieSceneFloatSection>(Track->CreateNewSection());
					Section->SetRange(SectionRange);
					Track->AddSection(*Section);
				}
			}
			AddKeys(Section->GetChannel(), Spec, TickRes);
		}
		else
		{
			UMovieScene2DTransformSection*& Section = TransformSections.FindOrAdd(Spec.WidgetName);
			if (!Section)
			{
				UMovieScene2DTransformTrack* Track = bAppend ? MS->FindTrack<UMovieScene2DTransformTrack>(Guid, FName("RenderTransform")) : nullptr;
				if (Track && Track->GetAllSections().Num() > 0)
				{
					Section = Cast<UMovieScene2DTransformSection>(Track->GetAllSections()[0]);
					Section->Modify();
				}
				if (!Section)
				{
					if (!Track)
					{
						Track = MS->AddTrack<UMovieScene2DTransformTrack>(Guid);
						Track->SetPropertyNameAndPath(FName("RenderTransform"), TEXT("RenderTransform"));
					}
					Section = Cast<UMovieScene2DTransformSection>(Track->CreateNewSection());
					Section->SetRange(SectionRange);
					Track->AddSection(*Section);
				}
			}
			switch (Spec.Property)
			{
			case EAnimProp::TranslationX: AddKeys(Section->Translation[0], Spec, TickRes); break;
			case EAnimProp::TranslationY: AddKeys(Section->Translation[1], Spec, TickRes); break;
			case EAnimProp::ScaleX: AddKeys(Section->Scale[0], Spec, TickRes); break;
			case EAnimProp::ScaleY: AddKeys(Section->Scale[1], Spec, TickRes); break;
			case EAnimProp::ScaleBoth: AddKeys(Section->Scale[0], Spec, TickRes); AddKeys(Section->Scale[1], Spec, TickRes); break;
			case EAnimProp::Rotation: AddKeys(Section->Rotation, Spec, TickRes); break;
			default: break;
			}
		}
		KeyCount += Spec.Keys.Num();
	}

	if (bAppend)
	{
		FBlueprintEditorUtils::MarkBlueprintAsModified(WidgetBP);
	}
	else
	{
		WidgetBP->Animations.Add(Anim);
		FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(WidgetBP);
	}

	TSharedPtr<FJsonObject> R = MakeShared<FJsonObject>();
	R->SetBoolField(TEXT("success"), true);
	R->SetStringField(TEXT("animation"), Anim->GetName());
	R->SetBoolField(TEXT("appended"), bAppend);
	R->SetNumberField(TEXT("length"), Length);
	R->SetNumberField(TEXT("track_specs"), Specs.Num());
	R->SetNumberField(TEXT("bound_widgets"), Bindings.Num());
	R->SetNumberField(TEXT("keys_given"), KeyCount);
	return R;
}
