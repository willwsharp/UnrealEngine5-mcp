#include "Commands/InspectCommands.h"
#include "Commands/CommonUtils.h"

#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetRegistry/ARFilter.h"
#include "Editor.h"
#include "Engine/Blueprint.h"
#include "Engine/DataTable.h"
#include "Engine/World.h"
#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphNode.h"
#include "GameFramework/GameModeBase.h"
#include "GameFramework/WorldSettings.h"
#include "GameFramework/GameMode.h"
#include "GameFramework/SpectatorPawn.h"
#include "GameFramework/HUD.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/PlayerState.h"
#include "GameFramework/GameStateBase.h"
#include "GameMapsSettings.h"
#include "GameplayTagContainer.h"
#include "HAL/PlatformTime.h"
#include "HAL/FileManager.h"
#include "EngineUtils.h"
#include "Engine/SimpleConstructionScript.h"
#include "Engine/SCS_Node.h"
#include "GameFramework/Actor.h"
#include "Components/ActorComponent.h"
#include "GenericPlatform/GenericPlatformOutputDevices.h"
#include "Kismet2/CompilerResultsLog.h"
#include "UObject/SavePackage.h"
#include "Misc/PackageName.h"
#include "Misc/App.h"
#include "HAL/PlatformFileManager.h"
#include "GenericPlatform/GenericPlatformFile.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Logging/TokenizedMessage.h"
#include "Misc/Paths.h"
#include "Editor/EditorEngine.h"
#include "PlayInEditorDataTypes.h"
#include "K2Node_CallFunction.h"
#include "K2Node_CustomEvent.h"
#include "K2Node_DynamicCast.h"
#include "K2Node_Event.h"
#include "K2Node_Variable.h"
#include "UObject/EnumProperty.h"
#include "UObject/UnrealType.h"
#include "UObject/UObjectIterator.h"
#include "UObject/Package.h"
#include "UObject/SoftObjectPtr.h"

#include "BehaviorTree/BehaviorTree.h"
#include "BehaviorTree/BlackboardData.h"
#include "BehaviorTree/BTCompositeNode.h"
#include "BehaviorTree/BTDecorator.h"
#include "BehaviorTree/BTService.h"
#include "BehaviorTree/BTTaskNode.h"

// Animation graph and Niagara inspection
#include "Animation/AnimBlueprint.h"
#include "AnimStateNodeBase.h"
#include "AnimStateNode.h"
#include "AnimStateConduitNode.h"
#include "AnimStateTransitionNode.h"
#include "NiagaraSystem.h"
#include "NiagaraEmitter.h"
#include "NiagaraScript.h"
#include "NiagaraParameterStore.h"
#include "NiagaraEmitterHandle.h"
#include "NiagaraRendererProperties.h"
#include "NiagaraScriptSource.h"
#include "NiagaraGraph.h"
#include "NiagaraNodeFunctionCall.h"
#include "NiagaraNodeOutput.h"
#include "Algo/Reverse.h"

// Behavior tree editor graph inspection
#include "BehaviorTreeGraph.h"
#include "BehaviorTreeGraphNode.h"
#include "BehaviorTreeGraphNode_Composite.h"
#include "BehaviorTreeGraphNode_Decorator.h"
#include "BehaviorTreeGraphNode_Root.h"
#include "BehaviorTreeGraphNode_Service.h"
#include "BehaviorTreeGraphNode_Task.h"

// Animation asset and asset reference inspection
#include "Animation/AnimationAsset.h"
#include "Animation/AnimMontage.h"
#include "Animation/AnimSequenceBase.h"
#include "Animation/AnimTypes.h"
#include "Animation/BlendSpace.h"
#include "Animation/Skeleton.h"
#include "Animation/AnimNotifies/AnimNotify.h"
#include "Animation/AnimNotifies/AnimNotifyState.h"
#include "Modules/ModuleManager.h"
#include "FileHelpers.h"

// Widget tree inspection
#include "WidgetBlueprint.h"
#include "Blueprint/WidgetTree.h"
#include "Components/Widget.h"
#include "Components/PanelWidget.h"
#include "Components/PanelSlot.h"
#include "Components/TextBlock.h"

namespace
{
	constexpr int32 MaxArrayElements = 200;
	constexpr int32 DefaultDepth = 5;

	struct FInspectContext
	{
		// Objects living inside this root (same package, not an asset themselves) are expanded inline.
		const UObject* Root = nullptr;
	};

	TSharedPtr<FJsonValue> Str(const FString& S) { return MakeShared<FJsonValueString>(S); }
	TSharedPtr<FJsonValue> Num(double N) { return MakeShared<FJsonValueNumber>(N); }

	TSharedPtr<FJsonValue> ExportTextValue(const FProperty* Prop, const void* ValuePtr)
	{
		FString Text;
		Prop->ExportText_Direct(Text, ValuePtr, ValuePtr, nullptr, PPF_None);
		return Str(Text);
	}

	TSharedPtr<FJsonValue> EnumToJson(const UEnum* Enum, int64 Value)
	{
		if (!Enum)
		{
			return Num(static_cast<double>(Value));
		}
		const FString Name = Enum->GetNameStringByValue(Value);
		const FString Display = Enum->GetDisplayNameTextByValue(Value).ToString();
		if (Name.IsEmpty())
		{
			return Num(static_cast<double>(Value));
		}
		if (!Display.IsEmpty() && Display != Name)
		{
			return Str(FString::Printf(TEXT("%s [%s]"), *Display, *Name));
		}
		return Str(Name);
	}

	FString AuthoredName(const UStruct* Owner, const FProperty* Prop)
	{
		if (Owner)
		{
			return Owner->GetAuthoredNameForField(Prop);
		}
		return Prop->GetName();
	}

	TSharedPtr<FJsonValue> ValueToJson(const FProperty* Prop, const void* ValuePtr, int32 Depth, const FInspectContext& Ctx);

	TSharedPtr<FJsonObject> StructToJson(const UStruct* Struct, const void* Data, int32 Depth, const FInspectContext& Ctx)
	{
		TSharedPtr<FJsonObject> Obj = MakeShared<FJsonObject>();
		// Blackboard key selectors carry runtime-resolved fields that are always null/65535 on disk.
		const bool bKeySelector = Struct->GetName() == TEXT("BlackboardKeySelector");
		for (TFieldIterator<FProperty> It(Struct); It; ++It)
		{
			const FProperty* P = *It;
			if (bKeySelector && (P->GetFName() == FName("SelectedKeyID") || P->GetFName() == FName("SelectedKeyType")))
			{
				continue;
			}
			for (int32 Idx = 0; Idx < P->ArrayDim; ++Idx)
			{
				const void* Ptr = P->ContainerPtrToValuePtr<void>(Data, Idx);
				FString Key = AuthoredName(Struct, P);
				if (P->ArrayDim > 1)
				{
					Key += FString::Printf(TEXT("[%d]"), Idx);
				}
				Obj->SetField(Key, ValueToJson(P, Ptr, Depth, Ctx));
			}
		}
		return Obj;
	}

	TSharedPtr<FJsonObject> ObjectToJson(const UObject* Object, const UObject* Baseline, int32 Depth, const FInspectContext& Ctx,
		const FString& Filter, const TSet<FName>* Skip = nullptr)
	{
		TSharedPtr<FJsonObject> Out = MakeShared<FJsonObject>();
		if (!Object)
		{
			return Out;
		}
		for (TFieldIterator<FProperty> It(Object->GetClass()); It; ++It)
		{
			const FProperty* P = *It;
			if (P->HasAnyPropertyFlags(CPF_Deprecated))
			{
				continue;
			}
			static const TSet<FName> AlwaysSkip = { FName("ParentNode"), FName("TreeAsset"), FName("AttachParent"), FName("AttachChildren") };
			if (AlwaysSkip.Contains(P->GetFName()) || (Skip && Skip->Contains(P->GetFName())))
			{
				continue;
			}
			const FString Key = P->GetName();
			if (!Filter.IsEmpty() && !Key.Contains(Filter, ESearchCase::IgnoreCase))
			{
				continue;
			}
			if (Baseline && Baseline->GetClass()->IsChildOf(P->GetOwnerClass()) && P->Identical_InContainer(Object, Baseline))
			{
				continue;
			}
			for (int32 Idx = 0; Idx < P->ArrayDim; ++Idx)
			{
				const void* Ptr = P->ContainerPtrToValuePtr<void>(Object, Idx);
				const FString FieldKey = P->ArrayDim > 1 ? FString::Printf(TEXT("%s[%d]"), *Key, Idx) : Key;
				Out->SetField(FieldKey, ValueToJson(P, Ptr, Depth, Ctx));
			}
		}
		return Out;
	}

	TSharedPtr<FJsonValue> ValueToJson(const FProperty* Prop, const void* ValuePtr, int32 Depth, const FInspectContext& Ctx)
	{
		if (const FBoolProperty* B = CastField<FBoolProperty>(Prop))
		{
			return MakeShared<FJsonValueBoolean>(B->GetPropertyValue(ValuePtr));
		}
		if (const FEnumProperty* E = CastField<FEnumProperty>(Prop))
		{
			return EnumToJson(E->GetEnum(), E->GetUnderlyingProperty()->GetSignedIntPropertyValue(ValuePtr));
		}
		if (const FNumericProperty* N = CastField<FNumericProperty>(Prop))
		{
			if (const UEnum* Enum = N->GetIntPropertyEnum())
			{
				return EnumToJson(Enum, N->GetSignedIntPropertyValue(ValuePtr));
			}
			if (N->IsFloatingPoint())
			{
				return Num(N->GetFloatingPointPropertyValue(ValuePtr));
			}
			return Num(static_cast<double>(N->GetSignedIntPropertyValue(ValuePtr)));
		}
		if (const FStrProperty* S = CastField<FStrProperty>(Prop))
		{
			return Str(S->GetPropertyValue(ValuePtr));
		}
		if (const FNameProperty* Nm = CastField<FNameProperty>(Prop))
		{
			return Str(Nm->GetPropertyValue(ValuePtr).ToString());
		}
		if (const FTextProperty* T = CastField<FTextProperty>(Prop))
		{
			return Str(T->GetPropertyValue(ValuePtr).ToString());
		}
		if (const FSoftObjectProperty* SO = CastField<FSoftObjectProperty>(Prop))
		{
			return Str(SO->GetPropertyValue(ValuePtr).ToString());
		}
		if (const FObjectPropertyBase* O = CastField<FObjectPropertyBase>(Prop))
		{
			const UObject* Obj = O->GetObjectPropertyValue(ValuePtr);
			if (!Obj)
			{
				return MakeShared<FJsonValueNull>();
			}
			const bool bInline = Depth > 0 && !Obj->IsA<UClass>() && !Obj->IsAsset() && !Obj->IsA<UActorComponent>() && !Obj->IsA<AActor>() && Ctx.Root
				&& (Obj->IsIn(Ctx.Root) || Obj->GetOutermost() == Ctx.Root->GetOutermost());
			if (bInline)
			{
				TSharedPtr<FJsonObject> Sub = ObjectToJson(Obj, Obj->GetClass()->GetDefaultObject(), Depth - 1, Ctx, FString());
				Sub->SetStringField(TEXT("_class"), Obj->GetClass()->GetPathName());
				return MakeShared<FJsonValueObject>(Sub);
			}
			return Str(Obj->GetPathName());
		}
		if (const FStructProperty* St = CastField<FStructProperty>(Prop))
		{
			if (St->Struct == FGameplayTag::StaticStruct())
			{
				return Str(static_cast<const FGameplayTag*>(ValuePtr)->ToString());
			}
			if (St->Struct == FGameplayTagContainer::StaticStruct())
			{
				TArray<TSharedPtr<FJsonValue>> Tags;
				for (const FGameplayTag& Tag : *static_cast<const FGameplayTagContainer*>(ValuePtr))
				{
					Tags.Add(Str(Tag.ToString()));
				}
				return MakeShared<FJsonValueArray>(Tags);
			}
			const bool bAtomic = (St->Struct->StructFlags & STRUCT_Atomic) != 0;
			if (bAtomic || Depth <= 0)
			{
				return ExportTextValue(Prop, ValuePtr);
			}
			return MakeShared<FJsonValueObject>(StructToJson(St->Struct, ValuePtr, Depth - 1, Ctx));
		}
		if (const FArrayProperty* A = CastField<FArrayProperty>(Prop))
		{
			FScriptArrayHelper Helper(A, ValuePtr);
			TArray<TSharedPtr<FJsonValue>> Items;
			const int32 Count = FMath::Min(Helper.Num(), MaxArrayElements);
			for (int32 i = 0; i < Count; ++i)
			{
				Items.Add(ValueToJson(A->Inner, Helper.GetRawPtr(i), Depth, Ctx));
			}
			if (Helper.Num() > Count)
			{
				Items.Add(Str(FString::Printf(TEXT("... %d more"), Helper.Num() - Count)));
			}
			return MakeShared<FJsonValueArray>(Items);
		}
		if (const FSetProperty* Se = CastField<FSetProperty>(Prop))
		{
			FScriptSetHelper Helper(Se, ValuePtr);
			TArray<TSharedPtr<FJsonValue>> Items;
			for (int32 i = 0; i < Helper.GetMaxIndex() && Items.Num() < MaxArrayElements; ++i)
			{
				if (Helper.IsValidIndex(i))
				{
					Items.Add(ValueToJson(Se->ElementProp, Helper.GetElementPtr(i), Depth, Ctx));
				}
			}
			return MakeShared<FJsonValueArray>(Items);
		}
		if (const FMapProperty* M = CastField<FMapProperty>(Prop))
		{
			FScriptMapHelper Helper(M, ValuePtr);
			TArray<TSharedPtr<FJsonValue>> Items;
			for (int32 i = 0; i < Helper.GetMaxIndex() && Items.Num() < MaxArrayElements; ++i)
			{
				if (Helper.IsValidIndex(i))
				{
					TSharedPtr<FJsonObject> Pair = MakeShared<FJsonObject>();
					Pair->SetField(TEXT("key"), ValueToJson(M->KeyProp, Helper.GetKeyPtr(i), Depth, Ctx));
					Pair->SetField(TEXT("value"), ValueToJson(M->ValueProp, Helper.GetValuePtr(i), Depth, Ctx));
					Items.Add(MakeShared<FJsonValueObject>(Pair));
				}
			}
			return MakeShared<FJsonValueArray>(Items);
		}
		return ExportTextValue(Prop, ValuePtr);
	}

	UObject* LoadAnyAsset(FString Path)
	{
		Path.TrimStartAndEndInline();
		if (Path.IsEmpty())
		{
			return nullptr;
		}
		if (!Path.Contains(TEXT(".")))
		{
			FString Leaf;
			Path.Split(TEXT("/"), nullptr, &Leaf, ESearchCase::IgnoreCase, ESearchDir::FromEnd);
			Path = Path + TEXT(".") + Leaf;
		}
		return StaticLoadObject(UObject::StaticClass(), nullptr, *Path);
	}

	TSharedPtr<FJsonObject> Ok()
	{
		TSharedPtr<FJsonObject> R = MakeShared<FJsonObject>();
		R->SetBoolField(TEXT("success"), true);
		return R;
	}

	int32 GetIntParam(const TSharedPtr<FJsonObject>& Params, const TCHAR* Name, int32 Default)
	{
		double V = 0;
		return Params->TryGetNumberField(Name, V) ? static_cast<int32>(V) : Default;
	}

	// ----- Behavior tree helpers -----
	TSharedPtr<FJsonObject> BTNodeProps(const UBTNode* Node, const FInspectContext& Ctx)
	{
		// Structure is reported separately (children/decorators/services); key IDs are noise.
		static const TSet<FName> Skip = {
			FName("ParentNode"), FName("TreeAsset"), FName("NodeName"),
			FName("Children"), FName("Services"), FName("Decorators"), FName("DecoratorOps"),
			FName("SelectedKeyID"), FName("SelectedKeyType") };
		return ObjectToJson(Node, Node->GetClass()->GetDefaultObject(), 3, Ctx, FString(), &Skip);
	}

	TSharedPtr<FJsonObject> BTBase(const UBTNode* Node, const FInspectContext& Ctx)
	{
		TSharedPtr<FJsonObject> J = MakeShared<FJsonObject>();
		J->SetStringField(TEXT("class"), Node->GetClass()->GetName());
		J->SetStringField(TEXT("name"), Node->GetNodeName());
		TSharedPtr<FJsonObject> Props = BTNodeProps(Node, Ctx);
		if (Props->Values.Num() > 0)
		{
			J->SetObjectField(TEXT("properties"), Props);
		}
		return J;
	}

	TArray<TSharedPtr<FJsonValue>> BTDecorators(const TArray<TObjectPtr<UBTDecorator>>& Decorators, const FInspectContext& Ctx)
	{
		TArray<TSharedPtr<FJsonValue>> Out;
		for (const UBTDecorator* D : Decorators)
		{
			if (D)
			{
				Out.Add(MakeShared<FJsonValueObject>(BTBase(D, Ctx)));
			}
		}
		return Out;
	}

	TArray<TSharedPtr<FJsonValue>> BTServices(const TArray<TObjectPtr<UBTService>>& Services, const FInspectContext& Ctx)
	{
		TArray<TSharedPtr<FJsonValue>> Out;
		for (const UBTService* S : Services)
		{
			if (S)
			{
				Out.Add(MakeShared<FJsonValueObject>(BTBase(S, Ctx)));
			}
		}
		return Out;
	}

	TSharedPtr<FJsonObject> BTCompositeToJson(const UBTCompositeNode* Node, const FInspectContext& Ctx, int32 Depth)
	{
		TSharedPtr<FJsonObject> J = BTBase(Node, Ctx);
		J->SetArrayField(TEXT("services"), BTServices(Node->Services, Ctx));
		TArray<TSharedPtr<FJsonValue>> Children;
		if (Depth > 0)
		{
			for (const FBTCompositeChild& Child : Node->Children)
			{
				TSharedPtr<FJsonObject> C;
				if (Child.ChildComposite)
				{
					C = BTCompositeToJson(Child.ChildComposite, Ctx, Depth - 1);
				}
				else if (Child.ChildTask)
				{
					C = BTBase(Child.ChildTask, Ctx);
					C->SetArrayField(TEXT("services"), BTServices(Child.ChildTask->Services, Ctx));
				}
				else
				{
					continue;
				}
				C->SetArrayField(TEXT("decorators"), BTDecorators(Child.Decorators, Ctx));
				Children.Add(MakeShared<FJsonValueObject>(C));
			}
		}
		J->SetArrayField(TEXT("children"), Children);
		return J;
	}
}

FInspectCommands::FInspectCommands() {}
FInspectCommands::~FInspectCommands() {}

TSharedPtr<FJsonObject> FInspectCommands::HandleCommand(const FString& CommandType, const TSharedPtr<FJsonObject>& Params)
{
	if (CommandType == TEXT("get_asset_properties")) return HandleGetAssetProperties(Params);
	if (CommandType == TEXT("get_datatable_rows")) return HandleGetDataTableRows(Params);
	if (CommandType == TEXT("find_blueprint_usages")) return HandleFindBlueprintUsages(Params);
	if (CommandType == TEXT("get_world_settings")) return HandleGetWorldSettings(Params);
	if (CommandType == TEXT("get_behavior_tree")) return HandleGetBehaviorTree(Params);
	if (CommandType == TEXT("get_blackboard")) return HandleGetBlackboard(Params);
	if (CommandType == TEXT("get_blueprint_components")) return HandleGetBlueprintComponents(Params);
	if (CommandType == TEXT("get_runtime_state")) return HandleGetRuntimeState(Params);
	if (CommandType == TEXT("get_editor_log")) return HandleGetEditorLog(Params);
	if (CommandType == TEXT("get_niagara_system")) return HandleGetNiagaraSystem(Params);
	if (CommandType == TEXT("get_anim_state_machines")) return HandleGetAnimStateMachines(Params);
	if (CommandType == TEXT("get_widget_tree")) return HandleGetWidgetTree(Params);
	if (CommandType == TEXT("get_behavior_tree_graph")) return HandleGetBehaviorTreeGraph(Params);
	if (CommandType == TEXT("get_asset_references")) return HandleGetAssetReferences(Params);
	if (CommandType == TEXT("get_anim_asset")) return HandleGetAnimAsset(Params);
	return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("Unknown inspect command: %s"), *CommandType));
}

TSharedPtr<FJsonObject> FInspectCommands::HandleGetBlueprintComponents(const TSharedPtr<FJsonObject>& Params)
{
	FString AssetPath;
	if (!Params->TryGetStringField(TEXT("asset_path"), AssetPath))
	{
		return FCommonUtils::CreateErrorResponse(TEXT("Missing 'asset_path' parameter"));
	}
	FString Filter;
	Params->TryGetStringField(TEXT("property_filter"), Filter);
	const int32 Depth = GetIntParam(Params, TEXT("max_depth"), 3);

	UBlueprint* BP = Cast<UBlueprint>(LoadAnyAsset(AssetPath));
	if (!BP || !BP->GeneratedClass)
	{
		return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("Blueprint (compiled) not found: %s"), *AssetPath));
	}

	TArray<TSharedPtr<FJsonValue>> Components;

	// Components added in this Blueprint and its Blueprint parents (Components panel)
	TArray<UBlueprint*> Chain;
	UBlueprint::GetBlueprintHierarchyFromClass(BP->GeneratedClass, Chain);
	for (UBlueprint* B : Chain)
	{
		if (!B || !B->SimpleConstructionScript)
		{
			continue;
		}
		for (USCS_Node* Node : B->SimpleConstructionScript->GetAllNodes())
		{
			if (!Node || !Node->ComponentTemplate)
			{
				continue;
			}
			UActorComponent* Template = Node->ComponentTemplate;
			FInspectContext Ctx;
			Ctx.Root = Template;
			TSharedPtr<FJsonObject> C = MakeShared<FJsonObject>();
			C->SetStringField(TEXT("source"), TEXT("blueprint"));
			C->SetStringField(TEXT("defined_in"), B->GetName());
			C->SetStringField(TEXT("name"), Node->GetVariableName().ToString());
			C->SetStringField(TEXT("class"), Node->ComponentClass ? Node->ComponentClass->GetName() : FString());
			C->SetStringField(TEXT("attach_parent"), Node->ParentComponentOrVariableName.ToString());
			C->SetObjectField(TEXT("changed_properties"),
				ObjectToJson(Template, Template->GetClass()->GetDefaultObject(), Depth, Ctx, Filter));
			Components.Add(MakeShared<FJsonValueObject>(C));
		}
	}

	// Native components on the class defaults (Mesh, CapsuleComponent, CharacterMovement, ...)
	if (const AActor* CDO = Cast<AActor>(BP->GeneratedClass->GetDefaultObject()))
	{
		for (UActorComponent* Comp : CDO->GetComponents())
		{
			if (!Comp)
			{
				continue;
			}
			FInspectContext Ctx;
			Ctx.Root = Comp;
			const UObject* Baseline = Comp->GetArchetype();
			TSharedPtr<FJsonObject> C = MakeShared<FJsonObject>();
			C->SetStringField(TEXT("source"), TEXT("class_defaults"));
			C->SetStringField(TEXT("name"), Comp->GetName());
			C->SetStringField(TEXT("class"), Comp->GetClass()->GetName());
			C->SetObjectField(TEXT("changed_properties"), ObjectToJson(Comp, Baseline, Depth, Ctx, Filter));
			Components.Add(MakeShared<FJsonValueObject>(C));
		}
	}

	TSharedPtr<FJsonObject> R = Ok();
	R->SetStringField(TEXT("blueprint"), BP->GetPathName());
	R->SetNumberField(TEXT("count"), Components.Num());
	R->SetArrayField(TEXT("components"), Components);
	return R;
}

TSharedPtr<FJsonObject> FInspectCommands::HandleGetRuntimeState(const TSharedPtr<FJsonObject>& Params)
{
	UWorld* World = GEditor ? GEditor->PlayWorld.Get() : nullptr;
	if (!World)
	{
		return FCommonUtils::CreateErrorResponse(TEXT("Not playing in editor. Start a play session (pie_start, or press Play) first."));
	}
	FString ActorFilter, ComponentFilter, PropertyFilter;
	Params->TryGetStringField(TEXT("actor_filter"), ActorFilter);
	Params->TryGetStringField(TEXT("component_filter"), ComponentFilter);
	Params->TryGetStringField(TEXT("property_filter"), PropertyFilter);
	const int32 Limit = GetIntParam(Params, TEXT("limit"), 10);
	const int32 Depth = GetIntParam(Params, TEXT("max_depth"), 3);
	const bool bWantValues = !PropertyFilter.IsEmpty() || !ComponentFilter.IsEmpty();

	TArray<TSharedPtr<FJsonValue>> Actors;
	int32 Matched = 0;
	for (TActorIterator<AActor> It(World); It; ++It)
	{
		AActor* Actor = *It;
		const FString Label = Actor->GetActorNameOrLabel();
		const FString ClassName = Actor->GetClass()->GetName();
		if (!ActorFilter.IsEmpty() && !Label.Contains(ActorFilter, ESearchCase::IgnoreCase) && !ClassName.Contains(ActorFilter, ESearchCase::IgnoreCase))
		{
			continue;
		}
		++Matched;
		if (Actors.Num() >= Limit)
		{
			continue;
		}
		TSharedPtr<FJsonObject> A = MakeShared<FJsonObject>();
		A->SetStringField(TEXT("name"), Label);
		A->SetStringField(TEXT("class"), ClassName);
		A->SetStringField(TEXT("location"), Actor->GetActorLocation().ToString());
		if (bWantValues)
		{
			if (!PropertyFilter.IsEmpty())
			{
				FInspectContext Ctx;
				Ctx.Root = Actor;
				const TSharedPtr<FJsonObject> ActorProps = ObjectToJson(Actor, nullptr, Depth, Ctx, PropertyFilter); if (ActorProps->Values.Num() > 0) { A->SetObjectField(TEXT("properties"), ActorProps); }
			}
			TArray<TSharedPtr<FJsonValue>> Comps;
			for (UActorComponent* Comp : Actor->GetComponents())
			{
				if (!Comp)
				{
					continue;
				}
				if (!ComponentFilter.IsEmpty() && !Comp->GetName().Contains(ComponentFilter, ESearchCase::IgnoreCase)
					&& !Comp->GetClass()->GetName().Contains(ComponentFilter, ESearchCase::IgnoreCase))
				{
					continue;
				}
				FInspectContext Ctx;
				Ctx.Root = Comp;
				TSharedPtr<FJsonObject> C = MakeShared<FJsonObject>();
				C->SetStringField(TEXT("name"), Comp->GetName());
				C->SetStringField(TEXT("class"), Comp->GetClass()->GetName());
				const TSharedPtr<FJsonObject> CompProps = ObjectToJson(Comp, nullptr, Depth, Ctx, PropertyFilter); if (!PropertyFilter.IsEmpty() && CompProps->Values.Num() == 0) { continue; } C->SetObjectField(TEXT("properties"), CompProps);
				Comps.Add(MakeShared<FJsonValueObject>(C));
			}
			A->SetArrayField(TEXT("components"), Comps);
		}
		Actors.Add(MakeShared<FJsonValueObject>(A));
	}

	TSharedPtr<FJsonObject> R = Ok();
	R->SetStringField(TEXT("play_world"), World->GetPathName());
	R->SetNumberField(TEXT("matched"), Matched);
	R->SetNumberField(TEXT("returned"), Actors.Num());
	R->SetArrayField(TEXT("actors"), Actors);
	return R;
}

TSharedPtr<FJsonObject> FInspectCommands::HandleGetEditorLog(const TSharedPtr<FJsonObject>& Params)
{
	const int32 Lines = FMath::Clamp(GetIntParam(Params, TEXT("lines"), 100), 1, 2000);
	FString Contains;
	Params->TryGetStringField(TEXT("contains"), Contains);

	const FString Path = FGenericPlatformOutputDevices::GetAbsoluteLogFilename();
	TUniquePtr<FArchive> Reader(IFileManager::Get().CreateFileReader(*Path, FILEREAD_AllowWrite));
	if (!Reader)
	{
		return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("Cannot open log file: %s"), *Path));
	}
	const int64 Size = Reader->TotalSize();
	const int64 Window = FMath::Min<int64>(Size, 4 * 1024 * 1024);
	Reader->Seek(Size - Window);
	TArray<uint8> Bytes;
	Bytes.SetNumUninitialized(static_cast<int32>(Window));
	Reader->Serialize(Bytes.GetData(), Window);
	Bytes.Add(0);
	FString Text = FString(FUTF8ToTCHAR(reinterpret_cast<const ANSICHAR*>(Bytes.GetData())).Get());

	TArray<FString> All;
	Text.ParseIntoArrayLines(All, true);
	TArray<FString> Picked;
	for (const FString& Line : All)
	{
		if (Contains.IsEmpty() || Line.Contains(Contains, ESearchCase::IgnoreCase))
		{
			Picked.Add(Line);
		}
	}
	const int32 Skip = FMath::Max(0, Picked.Num() - Lines);

	TArray<TSharedPtr<FJsonValue>> Out;
	for (int32 i = Skip; i < Picked.Num(); ++i)
	{
		Out.Add(Str(Picked[i]));
	}
	TSharedPtr<FJsonObject> R = Ok();
	R->SetStringField(TEXT("log_file"), Path);
	R->SetNumberField(TEXT("returned"), Out.Num());
	R->SetArrayField(TEXT("lines"), Out);
	return R;
}

TSharedPtr<FJsonObject> FEditorActionCommands::HandleCommand(const FString& CommandType, const TSharedPtr<FJsonObject>& Params)
{
	if (CommandType == TEXT("pie_start")) return HandlePieStart(Params);
	if (CommandType == TEXT("pie_stop")) return HandlePieStop(Params);
	if (CommandType == TEXT("pie_status")) return HandlePieStatus(Params);
	if (CommandType == TEXT("get_blueprint_compile_messages")) return HandleGetBlueprintCompileMessages(Params);
	if (CommandType == TEXT("save_asset")) return HandleSaveAsset(Params);
	if (CommandType == TEXT("open_level")) return HandleOpenLevel(Params);
	if (CommandType == TEXT("editor_quit")) return HandleEditorQuit(Params);
	return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("Unknown editor action command: %s"), *CommandType));
}

TSharedPtr<FJsonObject> FEditorActionCommands::HandlePieStart(const TSharedPtr<FJsonObject>& Params)
{
	if (!GEditor)
	{
		return FCommonUtils::CreateErrorResponse(TEXT("No editor"));
	}
	if (GEditor->IsPlaySessionInProgress())
	{
		TSharedPtr<FJsonObject> R = Ok();
		R->SetStringField(TEXT("status"), TEXT("already running or queued"));
		return R;
	}
	// The normal editor shows a modal "Blueprint Compilation Errors" dialog when Blueprints have errors, which freezes
	// the editor (and this bridge) until someone clicks it. A headless (-unattended) editor answers it automatically.
	bool bIgnoreCompileErrors = false;
	Params->TryGetBoolField(TEXT("ignore_compile_errors"), bIgnoreCompileErrors);
	if (!bIgnoreCompileErrors && !FApp::IsUnattended())
	{
		TArray<FString> Broken;
		for (TObjectIterator<UBlueprint> It; It; ++It)
		{
			const UBlueprint* BP = *It;
			if (BP->Status == BS_Error && !BP->HasAnyFlags(RF_Transient | RF_ClassDefaultObject)
				&& BP->GetOutermost()->GetName().StartsWith(TEXT("/Game/")))
			{
				Broken.Add(BP->GetName());
			}
		}
		if (Broken.Num() > 0)
		{
			Broken.Sort();
			FString List = FString::Join(TArray<FString>(Broken.GetData(), FMath::Min(Broken.Num(), 8)), TEXT(", "));
			return FCommonUtils::CreateErrorResponse(FString::Printf(
				TEXT("Not starting: %d Blueprint(s) have compile errors (%s%s) and the editor would show a modal dialog that freezes it. Fix them, run play tests in a headless editor, or pass ignore_compile_errors=true."),
				Broken.Num(), *List, Broken.Num() > 8 ? TEXT(", ...") : TEXT("")));
		}
	}
	FRequestPlaySessionParams PlayParams;
	PlayParams.WorldType = EPlaySessionWorldType::PlayInEditor;
	GEditor->RequestPlaySession(PlayParams);
	TSharedPtr<FJsonObject> R = Ok();
	R->SetStringField(TEXT("status"), TEXT("play session requested; it starts on the next editor tick (poll pie_status)"));
	return R;
}

TSharedPtr<FJsonObject> FEditorActionCommands::HandlePieStop(const TSharedPtr<FJsonObject>& Params)
{
	if (!GEditor)
	{
		return FCommonUtils::CreateErrorResponse(TEXT("No editor"));
	}
	if (!GEditor->IsPlaySessionInProgress())
	{
		TSharedPtr<FJsonObject> R = Ok();
		R->SetStringField(TEXT("status"), TEXT("not playing"));
		return R;
	}
	GEditor->RequestEndPlayMap();
	TSharedPtr<FJsonObject> R = Ok();
	R->SetStringField(TEXT("status"), TEXT("stop requested"));
	return R;
}

TSharedPtr<FJsonObject> FEditorActionCommands::HandleSaveAsset(const TSharedPtr<FJsonObject>& Params)
{
	FString AssetPath;
	if (!Params->TryGetStringField(TEXT("asset_path"), AssetPath))
	{
		return FCommonUtils::CreateErrorResponse(TEXT("Missing 'asset_path' parameter"));
	}
	if (GEditor && GEditor->IsPlaySessionInProgress())
	{
		return FCommonUtils::CreateErrorResponse(TEXT("Stop the play session before saving (pie_stop)."));
	}
	UObject* Asset = LoadAnyAsset(AssetPath);
	if (!Asset)
	{
		return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("Asset not found: %s"), *AssetPath));
	}
	UPackage* Package = Asset->GetOutermost();
	const FString PackageName = Package->GetName();
	if (!PackageName.StartsWith(TEXT("/Game/")))
	{
		return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("Only /Game assets can be saved, not %s"), *PackageName));
	}
	const bool bWasDirty = Package->IsDirty();
	// Graph edits leave the Blueprint with a dirty status. Saving it as is makes the editor ask for a manual recompile on load.
	if (UBlueprint* BlueprintToSave = Cast<UBlueprint>(Asset))
	{
		// Nodes the plugin creates lack RF_Transactional. The editor sets it on open, marks the Blueprint dirty and says it fixed issues on load.
		// This sets the flag on every node (and sets the status to dirty if one was missing), so the compile below runs and the flag is saved.
		FBlueprintEditorUtils::UpdateTransactionalFlags(BlueprintToSave);
		if (BlueprintToSave->Status != BS_UpToDate && BlueprintToSave->Status != BS_UpToDateWithWarnings)
		{
			FKismetEditorUtilities::CompileBlueprint(BlueprintToSave, EBlueprintCompileOptions::SkipSave | EBlueprintCompileOptions::SkipGarbageCollection);
		}
	}
	// A level (world) package is a .umap; saving it as .uasset leaves a stray duplicate file next to the real map.
	const FString Extension = Asset->IsA<UWorld>() ? FPackageName::GetMapPackageExtension() : FPackageName::GetAssetPackageExtension();
	const FString File = FPackageName::LongPackageNameToFilename(PackageName, Extension);
	IPlatformFile& PlatformFile = FPlatformFileManager::Get().GetPlatformFile();
	if (PlatformFile.FileExists(*File) && PlatformFile.IsReadOnly(*File))
	{
		PlatformFile.SetReadOnly(*File, false);
	}
	FSavePackageArgs SaveArgs;
	SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
	SaveArgs.SaveFlags = SAVE_NoError;
	const bool bSaved = UPackage::SavePackage(Package, Asset, *File, SaveArgs);
	if (!bSaved)
	{
		return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("Saving %s failed (see the editor log)"), *PackageName));
	}
	TSharedPtr<FJsonObject> R = Ok();
	R->SetStringField(TEXT("package"), PackageName);
	R->SetStringField(TEXT("file"), File);
	R->SetBoolField(TEXT("was_dirty"), bWasDirty);
	return R;
}

TSharedPtr<FJsonObject> FEditorActionCommands::HandleOpenLevel(const TSharedPtr<FJsonObject>& Params)
{
	FString LevelPath;
	if (!Params->TryGetStringField(TEXT("level_path"), LevelPath))
	{
		return FCommonUtils::CreateErrorResponse(TEXT("Missing 'level_path' parameter (e.g. /Game/Tests/FTM_StatsEffects)"));
	}
	bool bForce = false;
	Params->TryGetBoolField(TEXT("force"), bForce);
	if (GEditor && GEditor->IsPlaySessionInProgress())
	{
		return FCommonUtils::CreateErrorResponse(TEXT("Stop the play session before opening a level (pie_stop)."));
	}
	if (!GEditor)
	{
		return FCommonUtils::CreateErrorResponse(TEXT("No editor"));
	}
	// Accept "/Game/Maps/X" or "/Game/Maps/X.X"
	const FString PackageName = FPackageName::ObjectPathToPackageName(LevelPath);
	if (!PackageName.StartsWith(TEXT("/Game/")))
	{
		return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("Only /Game levels can be opened, not %s"), *PackageName));
	}
	const FString File = FPackageName::LongPackageNameToFilename(PackageName, FPackageName::GetMapPackageExtension());
	if (!FPlatformFileManager::Get().GetPlatformFile().FileExists(*File))
	{
		return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("Level file not found: %s"), *File));
	}
	UWorld* Current = GEditor->GetEditorWorldContext().World();
	if (!bForce && Current && Current->GetOutermost()->IsDirty() && Current->GetOutermost()->GetName() != PackageName)
	{
		return FCommonUtils::CreateErrorResponse(FString::Printf(
			TEXT("Not opening: the current level %s has unsaved changes. Save it (save_asset) or pass force=true to discard."),
			*Current->GetOutermost()->GetName()));
	}
	if (!FEditorFileUtils::LoadMap(File, false, false))
	{
		return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("Opening %s failed (see the editor log)"), *PackageName));
	}
	UWorld* Opened = GEditor->GetEditorWorldContext().World();
	TSharedPtr<FJsonObject> R = Ok();
	R->SetStringField(TEXT("level"), Opened ? Opened->GetOutermost()->GetName() : FString());
	return R;
}

TSharedPtr<FJsonObject> FEditorActionCommands::HandleEditorQuit(const TSharedPtr<FJsonObject>& Params)
{
	bool bForce = false;
	Params->TryGetBoolField(TEXT("force"), bForce);
	if (!bForce)
	{
		TArray<FString> Dirty;
		for (TObjectIterator<UPackage> It; It; ++It)
		{
			const UPackage* Package = *It;
			if (Package->IsDirty() && Package->GetName().StartsWith(TEXT("/Game/")))
			{
				Dirty.Add(Package->GetName());
			}
		}
		if (Dirty.Num() > 0)
		{
			Dirty.Sort();
			FString List = FString::Join(TArray<FString>(Dirty.GetData(), FMath::Min(Dirty.Num(), 8)), TEXT(", "));
			return FCommonUtils::CreateErrorResponse(FString::Printf(
				TEXT("Not quitting: %d /Game package(s) are unsaved (%s%s). Save them (save_asset) or pass force=true to discard."),
				Dirty.Num(), *List, Dirty.Num() > 8 ? TEXT(", ...") : TEXT("")));
		}
	}
	FPlatformMisc::RequestExit(false);
	TSharedPtr<FJsonObject> R = Ok();
	R->SetStringField(TEXT("status"), TEXT("exit requested"));
	return R;
}

TSharedPtr<FJsonObject> FEditorActionCommands::HandlePieStatus(const TSharedPtr<FJsonObject>& Params)
{
	TSharedPtr<FJsonObject> R = Ok();
	R->SetBoolField(TEXT("playing"), GEditor && GEditor->IsPlayingSessionInEditor());
	R->SetBoolField(TEXT("start_queued"), GEditor && GEditor->IsPlaySessionRequestQueued());
	R->SetStringField(TEXT("play_world"), GEditor && GEditor->PlayWorld ? GEditor->PlayWorld->GetPathName() : FString());
	return R;
}

TSharedPtr<FJsonObject> FEditorActionCommands::HandleGetBlueprintCompileMessages(const TSharedPtr<FJsonObject>& Params)
{
	FString Name, Path = TEXT("/Game/Blueprints/");
	if (!Params->TryGetStringField(TEXT("blueprint_name"), Name))
	{
		return FCommonUtils::CreateErrorResponse(TEXT("Missing 'blueprint_name' parameter"));
	}
	Params->TryGetStringField(TEXT("blueprint_path"), Path);
	UBlueprint* BP = FCommonUtils::FindBlueprint(Name, Path);
	if (!BP)
	{
		return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("Blueprint not found: %s"), *Name));
	}

	FCompilerResultsLog Results;
	FKismetEditorUtilities::CompileBlueprint(BP, EBlueprintCompileOptions::SkipSave | EBlueprintCompileOptions::SkipGarbageCollection, &Results);

	TArray<TSharedPtr<FJsonValue>> Messages;
	for (const TSharedRef<FTokenizedMessage>& Msg : Results.Messages)
	{
		TSharedPtr<FJsonObject> M = MakeShared<FJsonObject>();
		const TCHAR* Severity = TEXT("Info");
		switch (Msg->GetSeverity())
		{
		case EMessageSeverity::Error: Severity = TEXT("Error"); break;
		case EMessageSeverity::PerformanceWarning: Severity = TEXT("PerformanceWarning"); break;
		case EMessageSeverity::Warning: Severity = TEXT("Warning"); break;
		default: break;
		}
		M->SetStringField(TEXT("severity"), Severity);
		M->SetStringField(TEXT("message"), Msg->ToText().ToString());
		Messages.Add(MakeShared<FJsonValueObject>(M));
	}
	TSharedPtr<FJsonObject> R = Ok();
	R->SetStringField(TEXT("blueprint"), BP->GetPathName());
	R->SetStringField(TEXT("note"), TEXT("Compiled in memory only; nothing was saved. The Blueprint may show as modified in the editor."));
	R->SetNumberField(TEXT("errors"), Results.NumErrors);
	R->SetNumberField(TEXT("warnings"), Results.NumWarnings);
	R->SetBoolField(TEXT("up_to_date"), BP->Status == BS_UpToDate || BP->Status == BS_UpToDateWithWarnings);
	R->SetArrayField(TEXT("messages"), Messages);
	return R;
}

TSharedPtr<FJsonObject> FInspectCommands::HandleGetAssetProperties(const TSharedPtr<FJsonObject>& Params)
{
	FString AssetPath;
	if (!Params->TryGetStringField(TEXT("asset_path"), AssetPath))
	{
		return FCommonUtils::CreateErrorResponse(TEXT("Missing 'asset_path' parameter"));
	}
	FString Filter;
	Params->TryGetStringField(TEXT("property_filter"), Filter);
	FString Target = TEXT("auto");
	Params->TryGetStringField(TEXT("target"), Target);
	bool bChangedOnly = true;
	Params->TryGetBoolField(TEXT("changed_only"), bChangedOnly);
	const int32 Depth = GetIntParam(Params, TEXT("max_depth"), DefaultDepth);

	UObject* Asset = LoadAnyAsset(AssetPath);
	if (!Asset)
	{
		return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("Asset not found: %s"), *AssetPath));
	}

	const UObject* Subject = Asset;
	const UObject* Baseline = nullptr;
	FString Mode = TEXT("asset");

	if (const UBlueprint* BP = Cast<UBlueprint>(Asset))
	{
		if (Target == TEXT("asset"))
		{
			Subject = Asset;
			Baseline = Asset->GetClass()->GetDefaultObject();
		}
		else
		{
			if (!BP->GeneratedClass)
			{
				return FCommonUtils::CreateErrorResponse(TEXT("Blueprint has no generated class. Compile it first."));
			}
			Subject = BP->GeneratedClass->GetDefaultObject();
			const UClass* Super = BP->GeneratedClass->GetSuperClass();
			Baseline = Super ? Super->GetDefaultObject() : nullptr;
			Mode = TEXT("class_defaults");
		}
	}
	else
	{
		Baseline = Asset->GetClass()->GetDefaultObject();
	}
	if (!bChangedOnly)
	{
		Baseline = nullptr;
	}

	FInspectContext Ctx;
	Ctx.Root = Subject;

	TSharedPtr<FJsonObject> R = Ok();
	R->SetStringField(TEXT("asset_path"), Asset->GetPathName());
	R->SetStringField(TEXT("asset_class"), Asset->GetClass()->GetPathName());
	R->SetStringField(TEXT("mode"), Mode);
	if (const UBlueprint* BP = Cast<UBlueprint>(Asset))
	{
		R->SetStringField(TEXT("parent_class"), BP->ParentClass ? BP->ParentClass->GetPathName() : FString());
	}
	R->SetBoolField(TEXT("changed_only"), Baseline != nullptr);
	R->SetObjectField(TEXT("properties"), ObjectToJson(Subject, Baseline, Depth, Ctx, Filter));
	return R;
}

TSharedPtr<FJsonObject> FInspectCommands::HandleGetDataTableRows(const TSharedPtr<FJsonObject>& Params)
{
	FString AssetPath;
	if (!Params->TryGetStringField(TEXT("asset_path"), AssetPath))
	{
		return FCommonUtils::CreateErrorResponse(TEXT("Missing 'asset_path' parameter"));
	}
	FString RowFilter;
	Params->TryGetStringField(TEXT("row_filter"), RowFilter);
	const int32 Limit = GetIntParam(Params, TEXT("limit"), 100);
	const int32 Offset = GetIntParam(Params, TEXT("offset"), 0);
	const int32 Depth = GetIntParam(Params, TEXT("max_depth"), DefaultDepth);

	UDataTable* Table = Cast<UDataTable>(LoadAnyAsset(AssetPath));
	if (!Table)
	{
		return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("DataTable not found: %s"), *AssetPath));
	}
	const UScriptStruct* RowStruct = Table->GetRowStruct();
	if (!RowStruct)
	{
		return FCommonUtils::CreateErrorResponse(TEXT("DataTable has no row struct"));
	}

	FInspectContext Ctx;
	Ctx.Root = Table;

	TSharedPtr<FJsonObject> Rows = MakeShared<FJsonObject>();
	int32 Matched = 0;
	int32 Returned = 0;
	for (const TPair<FName, uint8*>& Pair : Table->GetRowMap())
	{
		const FString RowName = Pair.Key.ToString();
		if (!RowFilter.IsEmpty() && !RowName.Contains(RowFilter, ESearchCase::IgnoreCase))
		{
			continue;
		}
		if (Matched++ < Offset || Returned >= Limit)
		{
			continue;
		}
		Rows->SetObjectField(RowName, StructToJson(RowStruct, Pair.Value, Depth, Ctx));
		++Returned;
	}

	TSharedPtr<FJsonObject> R = Ok();
	R->SetStringField(TEXT("asset_path"), Table->GetPathName());
	R->SetStringField(TEXT("row_struct"), RowStruct->GetPathName());
	R->SetNumberField(TEXT("total_rows"), Table->GetRowMap().Num());
	R->SetNumberField(TEXT("matched"), Matched);
	R->SetNumberField(TEXT("returned"), Returned);
	R->SetObjectField(TEXT("rows"), Rows);
	return R;
}

TSharedPtr<FJsonObject> FInspectCommands::HandleFindBlueprintUsages(const TSharedPtr<FJsonObject>& Params)
{
	FString Kind, Name;
	if (!Params->TryGetStringField(TEXT("kind"), Kind) || !Params->TryGetStringField(TEXT("name"), Name) || Name.IsEmpty())
	{
		return FCommonUtils::CreateErrorResponse(TEXT("Missing 'kind' (call_function|variable|event|cast|node_title) or 'name' parameter"));
	}
	FString PathFilter = TEXT("/Game");
	Params->TryGetStringField(TEXT("path_filter"), PathFilter);
	FString OwnerFilter;
	Params->TryGetStringField(TEXT("owner_class"), OwnerFilter);
	const int32 Limit = GetIntParam(Params, TEXT("limit"), 100);
	const int32 MaxBlueprints = GetIntParam(Params, TEXT("max_blueprints"), 1000);
	const int32 StartIndex = FMath::Max(0, GetIntParam(Params, TEXT("start_index"), 0));
	const double TimeBudget = 20.0;

	FAssetRegistryModule& Module = FModuleManager::LoadModuleChecked<FAssetRegistryModule>("AssetRegistry");
	FARFilter Filter;
	Filter.ClassPaths.Add(UBlueprint::StaticClass()->GetClassPathName());
	Filter.bRecursiveClasses = true;
	Filter.PackagePaths.Add(FName(*PathFilter));
	Filter.bRecursivePaths = true;
	TArray<FAssetData> Assets;
	Module.Get().GetAssets(Filter, Assets);

	const double Start = FPlatformTime::Seconds();
	int32 Scanned = 0;
	bool bTruncated = false;
	TArray<TSharedPtr<FJsonValue>> Hits;

	auto Matches = [&](UEdGraphNode* Node) -> bool
	{
		if (Kind == TEXT("call_function"))
		{
			const UK2Node_CallFunction* C = Cast<UK2Node_CallFunction>(Node);
			if (!C || !C->FunctionReference.GetMemberName().ToString().Equals(Name, ESearchCase::IgnoreCase))
			{
				return false;
			}
			if (!OwnerFilter.IsEmpty())
			{
				const UClass* Owner = C->FunctionReference.GetMemberParentClass(C->GetBlueprintClassFromNode());
				return Owner && Owner->GetName().Contains(OwnerFilter, ESearchCase::IgnoreCase);
			}
			return true;
		}
		if (Kind == TEXT("variable"))
		{
			const UK2Node_Variable* V = Cast<UK2Node_Variable>(Node);
			return V && V->GetVarName().ToString().Equals(Name, ESearchCase::IgnoreCase);
		}
		if (Kind == TEXT("event"))
		{
			if (const UK2Node_CustomEvent* CE = Cast<UK2Node_CustomEvent>(Node))
			{
				return CE->CustomFunctionName.ToString().Equals(Name, ESearchCase::IgnoreCase);
			}
			if (const UK2Node_Event* E = Cast<UK2Node_Event>(Node))
			{
				return E->EventReference.GetMemberName().ToString().Equals(Name, ESearchCase::IgnoreCase);
			}
			return false;
		}
		if (Kind == TEXT("cast"))
		{
			const UK2Node_DynamicCast* DC = Cast<UK2Node_DynamicCast>(Node);
			if (!DC || !DC->TargetType)
			{
				return false;
			}
			FString TargetName = DC->TargetType->GetName();
			TargetName.RemoveFromEnd(TEXT("_C"));
			FString Wanted = Name;
			Wanted.RemoveFromEnd(TEXT("_C"));
			return TargetName.Equals(Wanted, ESearchCase::IgnoreCase);
		}
		if (Kind == TEXT("node_title"))
		{
			return Node->GetNodeTitle(ENodeTitleType::ListView).ToString().Contains(Name, ESearchCase::IgnoreCase);
		}
		return false;
	};

	// Stable order so start_index can continue a truncated scan.
	Assets.Sort([](const FAssetData& A, const FAssetData& B) { return A.GetObjectPathString() < B.GetObjectPathString(); });

	int32 NextIndex = Assets.Num();
	for (int32 AssetIdx = StartIndex; AssetIdx < Assets.Num(); ++AssetIdx)
	{
		const FAssetData& Data = Assets[AssetIdx];
		if (Scanned >= MaxBlueprints || FPlatformTime::Seconds() - Start > TimeBudget || Hits.Num() >= Limit)
		{
			bTruncated = true;
			NextIndex = AssetIdx;
			break;
		}
		UBlueprint* BP = Cast<UBlueprint>(Data.GetAsset());
		if (!BP)
		{
			continue;
		}
		++Scanned;
		for (UEdGraph* Graph : FCommonUtils::GetAllGraphs(BP))
		{
			if (!Graph)
			{
				continue;
			}
			for (UEdGraphNode* Node : Graph->Nodes)
			{
				if (Node && Matches(Node) && Hits.Num() < Limit)
				{
					TSharedPtr<FJsonObject> H = MakeShared<FJsonObject>();
					H->SetStringField(TEXT("blueprint"), Data.GetObjectPathString());
					H->SetStringField(TEXT("graph"), Graph->GetName());
					H->SetStringField(TEXT("node_id"), Node->NodeGuid.ToString());
					H->SetStringField(TEXT("node_title"), Node->GetNodeTitle(ENodeTitleType::ListView).ToString());
					Hits.Add(MakeShared<FJsonValueObject>(H));
				}
			}
		}
	}

	TSharedPtr<FJsonObject> R = Ok();
	R->SetStringField(TEXT("kind"), Kind);
	R->SetStringField(TEXT("name"), Name);
	R->SetNumberField(TEXT("blueprints_total"), Assets.Num());
	R->SetNumberField(TEXT("blueprints_scanned"), Scanned);
	R->SetBoolField(TEXT("truncated"), bTruncated);
	R->SetNumberField(TEXT("start_index"), StartIndex);
	if (bTruncated)
	{
		R->SetNumberField(TEXT("next_start_index"), NextIndex);
	}
	R->SetNumberField(TEXT("hit_count"), Hits.Num());
	R->SetArrayField(TEXT("hits"), Hits);
	return R;
}

TSharedPtr<FJsonObject> FInspectCommands::HandleGetWorldSettings(const TSharedPtr<FJsonObject>& Params)
{
	UWorld* World = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
	if (!World)
	{
		return FCommonUtils::CreateErrorResponse(TEXT("No editor world"));
	}
	AWorldSettings* Settings = World->GetWorldSettings();

	TSharedPtr<FJsonObject> R = Ok();
	R->SetStringField(TEXT("level"), World->GetPathName());

	const UGameMapsSettings* MapSettings = GetDefault<UGameMapsSettings>();
	R->SetStringField(TEXT("project_game_default_map"), UGameMapsSettings::GetGameDefaultMap());
	const FSoftClassPath GlobalMode = UGameMapsSettings::GetGlobalDefaultGameMode();
	R->SetStringField(TEXT("project_global_default_game_mode"), GlobalMode.ToString());
	R->SetBoolField(TEXT("project_global_default_game_mode_exists"), GlobalMode.IsValid() && GlobalMode.TryLoadClass<AGameModeBase>() != nullptr);
	(void)MapSettings;

	UClass* EffectiveMode = nullptr;
	if (Settings)
	{
		TSubclassOf<AGameModeBase> Override = Settings->DefaultGameMode;
		R->SetStringField(TEXT("level_game_mode_override"), Override ? Override->GetPathName() : FString());
		EffectiveMode = Override;
	}
	if (!EffectiveMode && GlobalMode.IsValid())
	{
		EffectiveMode = GlobalMode.TryLoadClass<AGameModeBase>();
	}
	if (EffectiveMode)
	{
		R->SetStringField(TEXT("effective_game_mode"), EffectiveMode->GetPathName());
		if (const AGameModeBase* CDO = Cast<AGameModeBase>(EffectiveMode->GetDefaultObject()))
		{
			TSharedPtr<FJsonObject> Classes = MakeShared<FJsonObject>();
			auto Set = [&](const TCHAR* Key, const UClass* C) { Classes->SetStringField(Key, C ? C->GetPathName() : FString()); };
			Set(TEXT("DefaultPawnClass"), CDO->DefaultPawnClass);
			Set(TEXT("PlayerControllerClass"), CDO->PlayerControllerClass);
			Set(TEXT("PlayerStateClass"), CDO->PlayerStateClass);
			Set(TEXT("GameStateClass"), CDO->GameStateClass);
			Set(TEXT("HUDClass"), CDO->HUDClass);
			Set(TEXT("SpectatorClass"), CDO->SpectatorClass);
			R->SetObjectField(TEXT("effective_game_mode_classes"), Classes);
		}
	}
	else
	{
		R->SetStringField(TEXT("effective_game_mode"), TEXT("(none resolved)"));
	}

	return R;
}

TSharedPtr<FJsonObject> FInspectCommands::HandleGetBehaviorTree(const TSharedPtr<FJsonObject>& Params)
{
	FString AssetPath;
	if (!Params->TryGetStringField(TEXT("asset_path"), AssetPath))
	{
		return FCommonUtils::CreateErrorResponse(TEXT("Missing 'asset_path' parameter"));
	}
	UBehaviorTree* Tree = Cast<UBehaviorTree>(LoadAnyAsset(AssetPath));
	if (!Tree)
	{
		return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("BehaviorTree not found: %s"), *AssetPath));
	}
	const int32 Depth = GetIntParam(Params, TEXT("max_depth"), 12);

	FInspectContext Ctx;
	Ctx.Root = Tree;

	TSharedPtr<FJsonObject> R = Ok();
	R->SetStringField(TEXT("asset_path"), Tree->GetPathName());
	R->SetStringField(TEXT("blackboard"), Tree->BlackboardAsset ? Tree->BlackboardAsset->GetPathName() : FString());
	R->SetArrayField(TEXT("root_decorators"), BTDecorators(Tree->RootDecorators, Ctx));
	if (Tree->RootNode)
	{
		R->SetObjectField(TEXT("root"), BTCompositeToJson(Tree->RootNode, Ctx, Depth));
	}
	return R;
}

TSharedPtr<FJsonObject> FInspectCommands::HandleGetBlackboard(const TSharedPtr<FJsonObject>& Params)
{
	FString AssetPath;
	if (!Params->TryGetStringField(TEXT("asset_path"), AssetPath))
	{
		return FCommonUtils::CreateErrorResponse(TEXT("Missing 'asset_path' parameter"));
	}
	UBlackboardData* Data = Cast<UBlackboardData>(LoadAnyAsset(AssetPath));
	if (!Data)
	{
		return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("BlackboardData not found: %s"), *AssetPath));
	}

	FInspectContext Ctx;
	Ctx.Root = Data;

	TArray<TSharedPtr<FJsonValue>> Keys;
	for (const FBlackboardEntry& Entry : Data->Keys)
	{
		TSharedPtr<FJsonObject> K = MakeShared<FJsonObject>();
		K->SetStringField(TEXT("name"), Entry.EntryName.ToString());
		if (Entry.KeyType)
		{
			K->SetStringField(TEXT("type"), Entry.KeyType->GetClass()->GetName());
			TSharedPtr<FJsonObject> Props = ObjectToJson(Entry.KeyType, Entry.KeyType->GetClass()->GetDefaultObject(), 2, Ctx, FString());
			if (Props->Values.Num() > 0)
			{
				K->SetObjectField(TEXT("type_properties"), Props);
			}
		}
		Keys.Add(MakeShared<FJsonValueObject>(K));
	}

	TSharedPtr<FJsonObject> R = Ok();
	R->SetStringField(TEXT("asset_path"), Data->GetPathName());
	R->SetStringField(TEXT("parent"), Data->Parent ? Data->Parent->GetPathName() : FString());
	R->SetArrayField(TEXT("keys"), Keys);
	return R;
}


namespace
{
	TSharedPtr<FJsonObject> InputPinsToJson(UEdGraphNode* Node)
	{
		TSharedPtr<FJsonObject> Out = MakeShared<FJsonObject>();
		for (UEdGraphPin* Pin : Node->Pins)
		{
			if (!Pin || Pin->Direction != EGPD_Input || Pin->bHidden || Pin->PinType.PinCategory == TEXT("exec"))
			{
				continue;
			}
			FString Default = Pin->GetDefaultAsString();
			if (Default.IsEmpty() && Pin->LinkedTo.Num() == 0)
			{
				continue;
			}
			// Enum pins default to the internal name ("NewEnumerator2"); add the display name the editor shows.
			if (!Default.IsEmpty())
			{
				if (const UEnum* PinEnum = Cast<UEnum>(Pin->PinType.PinSubCategoryObject.Get()))
				{
					const int64 EnumValue = PinEnum->GetValueByNameString(Default);
					if (EnumValue != INDEX_NONE)
					{
						const FString Display = PinEnum->GetDisplayNameTextByValue(EnumValue).ToString();
						if (!Display.IsEmpty() && Display != Default)
						{
							Default = FString::Printf(TEXT("%s [%s]"), *Display, *Default);
						}
					}
				}
			}
			TSharedPtr<FJsonObject> P = MakeShared<FJsonObject>();
			if (!Default.IsEmpty()) { P->SetStringField(TEXT("default"), Default); }
			if (Pin->LinkedTo.Num() > 0)
			{
				TArray<TSharedPtr<FJsonValue>> Links;
				for (UEdGraphPin* Other : Pin->LinkedTo)
				{
					if (Other && Other->GetOwningNode())
					{
						Links.Add(Str(Other->GetOwningNode()->GetNodeTitle(ENodeTitleType::ListView).ToString() + TEXT(".") + Other->PinName.ToString()));
					}
				}
				P->SetArrayField(TEXT("linked_to"), Links);
			}
			Out->SetObjectField(Pin->PinName.ToString(), P);
		}
		return Out;
	}

	// Collects every string under Value that is an asset path (/Game/... or /Engine/...), keyed by where it was found.
	void CollectAssetRefs(const TSharedPtr<FJsonValue>& Value, const FString& Path, TSharedPtr<FJsonObject>& Out)
	{
		if (!Value.IsValid()) { return; }
		FString S;
		if (Value->TryGetString(S))
		{
			if (S.StartsWith(TEXT("/Game/")) || S.StartsWith(TEXT("/Engine/")))
			{
				Out->SetStringField(Path, S);
			}
			return;
		}
		const TArray<TSharedPtr<FJsonValue>>* Arr = nullptr;
		if (Value->TryGetArray(Arr))
		{
			for (int32 i = 0; i < Arr->Num(); ++i)
			{
				CollectAssetRefs((*Arr)[i], FString::Printf(TEXT("%s[%d]"), *Path, i), Out);
			}
			return;
		}
		const TSharedPtr<FJsonObject>* Obj = nullptr;
		if (Value->TryGetObject(Obj) && Obj)
		{
			for (const TPair<FString, TSharedPtr<FJsonValue>>& Pair : (*Obj)->Values)
			{
				CollectAssetRefs(Pair.Value, Path.IsEmpty() ? Pair.Key : (Path + TEXT(".") + Pair.Key), Out);
			}
		}
	}

	// The values set on a Niagara script's module inputs (rapid iteration parameters), as "name": "value".
	TSharedPtr<FJsonObject> RapidIterationValues(const UNiagaraScript* Script)
	{
		TSharedPtr<FJsonObject> Out = MakeShared<FJsonObject>();
		if (!Script) { return Out; }
		const FNiagaraParameterStore& Store = Script->RapidIterationParameters;
		for (const FNiagaraVariableWithOffset& Var : Store.ReadParameterVariables())
		{
			const FNiagaraTypeDefinition Type = Var.GetType();
			if (Var.Offset == INDEX_NONE || !Type.IsValid() || Type.IsDataInterface() || Type.IsUObject()) { continue; }
			const uint8* Data = Store.GetParameterData(Var.Offset, Type);
			Out->SetStringField(Var.GetName().ToString(), Type.ToString(Data));
		}
		return Out;
	}

	TSharedPtr<FJsonObject> GraphNodesSummary(UEdGraph* Graph)
	{
		TSharedPtr<FJsonObject> Out = MakeShared<FJsonObject>();
		if (!Graph) { return Out; }
		Out->SetStringField(TEXT("graph"), Graph->GetName());
		TArray<TSharedPtr<FJsonValue>> Nodes;
		for (UEdGraphNode* Node : Graph->Nodes)
		{
			if (!Node) { continue; }
			TSharedPtr<FJsonObject> N = MakeShared<FJsonObject>();
			N->SetStringField(TEXT("title"), Node->GetNodeTitle(ENodeTitleType::FullTitle).ToString());
			N->SetStringField(TEXT("class"), Node->GetClass()->GetName());
			N->SetStringField(TEXT("node_id"), Node->NodeGuid.ToString(EGuidFormats::Digits));
			TSharedPtr<FJsonObject> Inputs = InputPinsToJson(Node);
			if (Inputs->Values.Num() > 0) { N->SetObjectField(TEXT("inputs"), Inputs); }
			Nodes.Add(MakeShared<FJsonValueObject>(N));
		}
		Out->SetArrayField(TEXT("nodes"), Nodes);
		return Out;
	}
}

TSharedPtr<FJsonObject> FInspectCommands::HandleGetAnimStateMachines(const TSharedPtr<FJsonObject>& Params)
{
	FString AssetPath;
	if (!Params->TryGetStringField(TEXT("asset_path"), AssetPath))
	{
		return FCommonUtils::CreateErrorResponse(TEXT("Missing 'asset_path' parameter"));
	}
	UAnimBlueprint* AnimBP = Cast<UAnimBlueprint>(LoadAnyAsset(AssetPath));
	if (!AnimBP)
	{
		return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("AnimBlueprint not found: %s"), *AssetPath));
	}
	FString GraphFilter;
	Params->TryGetStringField(TEXT("graph_filter"), GraphFilter);
	bool bIncludeStateContents = true;
	Params->TryGetBoolField(TEXT("include_state_contents"), bIncludeStateContents);

	TArray<TSharedPtr<FJsonValue>> States;
	TArray<TSharedPtr<FJsonValue>> Transitions;
	const UEnum* BlendEnum = StaticEnum<EAlphaBlendOption>();

	for (UEdGraph* Graph : FCommonUtils::GetAllGraphs(AnimBP))
	{
		if (!Graph) { continue; }
		if (!GraphFilter.IsEmpty() && !Graph->GetName().Contains(GraphFilter)) { continue; }
		for (UEdGraphNode* Node : Graph->Nodes)
		{
			if (UAnimStateTransitionNode* T = Cast<UAnimStateTransitionNode>(Node))
			{
				TSharedPtr<FJsonObject> J = MakeShared<FJsonObject>();
				J->SetStringField(TEXT("state_machine_graph"), Graph->GetName());
				UAnimStateNodeBase* From = T->GetPreviousState();
				UAnimStateNodeBase* To = T->GetNextState();
				J->SetStringField(TEXT("from"), From ? From->GetStateName() : FString());
				J->SetStringField(TEXT("to"), To ? To->GetStateName() : FString());
				J->SetNumberField(TEXT("crossfade_duration"), T->CrossfadeDuration);
				J->SetStringField(TEXT("blend_mode"), BlendEnum ? BlendEnum->GetNameStringByValue(static_cast<int64>(T->BlendMode)) : FString());
				J->SetNumberField(TEXT("priority_order"), T->PriorityOrder);
				J->SetBoolField(TEXT("automatic_rule_from_sequence_player"), T->bAutomaticRuleBasedOnSequencePlayerInState);
				if (T->BoundGraph)
				{
					J->SetObjectField(TEXT("rule"), GraphNodesSummary(T->BoundGraph));
				}
				Transitions.Add(MakeShared<FJsonValueObject>(J));
			}
			else if (UAnimStateNodeBase* S = Cast<UAnimStateNodeBase>(Node))
			{
				TSharedPtr<FJsonObject> J = MakeShared<FJsonObject>();
				J->SetStringField(TEXT("state_machine_graph"), Graph->GetName());
				J->SetStringField(TEXT("name"), S->GetStateName());
				J->SetStringField(TEXT("kind"), Cast<UAnimStateConduitNode>(Node) ? TEXT("conduit") : (Cast<UAnimStateNode>(Node) ? TEXT("state") : *Node->GetClass()->GetName()));
				if (bIncludeStateContents && S->GetBoundGraph())
				{
					J->SetObjectField(TEXT("contents"), GraphNodesSummary(S->GetBoundGraph()));
				}
				States.Add(MakeShared<FJsonValueObject>(J));
			}
		}
	}

	TSharedPtr<FJsonObject> R = Ok();
	R->SetStringField(TEXT("asset_path"), AnimBP->GetPathName());
	R->SetArrayField(TEXT("states"), States);
	R->SetArrayField(TEXT("transitions"), Transitions);
	return R;
}

TSharedPtr<FJsonObject> FInspectCommands::HandleGetNiagaraSystem(const TSharedPtr<FJsonObject>& Params)
{
	FString AssetPath;
	if (!Params->TryGetStringField(TEXT("asset_path"), AssetPath))
	{
		return FCommonUtils::CreateErrorResponse(TEXT("Missing 'asset_path' parameter"));
	}
	UNiagaraSystem* System = Cast<UNiagaraSystem>(LoadAnyAsset(AssetPath));
	if (!System)
	{
		return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("NiagaraSystem not found: %s"), *AssetPath));
	}
	const int32 Depth = GetIntParam(Params, TEXT("max_depth"), 3);
	bool bRendererDetail = false;
	Params->TryGetBoolField(TEXT("renderer_detail"), bRendererDetail);

	FInspectContext Ctx;
	Ctx.Root = System;

	TArray<TSharedPtr<FJsonValue>> Emitters;
	for (const FNiagaraEmitterHandle& Handle : System->GetEmitterHandles())
	{
		TSharedPtr<FJsonObject> E = MakeShared<FJsonObject>();
		E->SetStringField(TEXT("name"), Handle.GetName().ToString());
		E->SetBoolField(TEXT("enabled"), Handle.GetIsEnabled());

		FVersionedNiagaraEmitter Versioned = Handle.GetInstance();
		FVersionedNiagaraEmitterData* Data = Versioned.GetEmitterData();
		if (!Data)
		{
			Emitters.Add(MakeShared<FJsonValueObject>(E));
			continue;
		}
		E->SetStringField(TEXT("emitter_asset"), Versioned.Emitter ? Versioned.Emitter->GetPathName() : FString());
		E->SetStringField(TEXT("sim_target"), StaticEnum<ENiagaraSimTarget>()->GetNameStringByValue(static_cast<int64>(Data->SimTarget)));
		E->SetBoolField(TEXT("local_space"), Data->bLocalSpace);

		TArray<TSharedPtr<FJsonValue>> Renderers;
		for (UNiagaraRendererProperties* Renderer : Data->GetRenderers())
		{
			if (!Renderer) { continue; }
			TSharedPtr<FJsonObject> RJ = MakeShared<FJsonObject>();
			RJ->SetStringField(TEXT("class"), Renderer->GetClass()->GetName());
			RJ->SetBoolField(TEXT("enabled"), Renderer->GetIsEnabled());
			TSharedPtr<FJsonObject> Changed = ObjectToJson(Renderer, Renderer->GetClass()->GetDefaultObject(), Depth, Ctx, FString());
			if (bRendererDetail)
			{
				RJ->SetObjectField(TEXT("changed_properties"), Changed);
			}
			else
			{
				// Short form: just the assets the renderer uses (meshes, materials, textures) and where they are set.
				TSharedPtr<FJsonObject> Refs = MakeShared<FJsonObject>();
				CollectAssetRefs(MakeShared<FJsonValueObject>(Changed), FString(), Refs);
				RJ->SetObjectField(TEXT("assets"), Refs);
			}
			Renderers.Add(MakeShared<FJsonValueObject>(RJ));
		}
		E->SetArrayField(TEXT("renderers"), Renderers);

		TArray<TSharedPtr<FJsonValue>> Groups;
		if (UNiagaraScriptSource* Source = Cast<UNiagaraScriptSource>(Data->GraphSource))
		{
			if (UNiagaraGraph* Graph = Source->NodeGraph)
			{
				TArray<UNiagaraNodeOutput*> OutputNodes;
				for (UEdGraphNode* GraphNode : Graph->Nodes)
				{
					if (UNiagaraNodeOutput* OutNode = Cast<UNiagaraNodeOutput>(GraphNode))
					{
						OutputNodes.Add(OutNode);
					}
				}
				for (UNiagaraNodeOutput* Out : OutputNodes)
				{
					TSharedPtr<FJsonObject> G = MakeShared<FJsonObject>();
					G->SetStringField(TEXT("usage"), StaticEnum<ENiagaraScriptUsage>()->GetNameStringByValue(static_cast<int64>(Out->GetUsage())));
					// Walk the parameter-map chain backwards from the output node: Input -> module -> module -> Output.
					TArray<UNiagaraNodeFunctionCall*> Modules;
					{
						UEdGraphNode* Current = Out;
						TSet<UEdGraphNode*> Visited;
						while (Current && !Visited.Contains(Current))
						{
							Visited.Add(Current);
							UEdGraphNode* Previous = nullptr;
							for (UEdGraphPin* Pin : Current->Pins)
							{
								if (!Pin || Pin->Direction != EGPD_Input || Pin->LinkedTo.Num() == 0) { continue; }
								const UObject* SubType = Pin->PinType.PinSubCategoryObject.Get();
								if (SubType && SubType->GetName().Contains(TEXT("ParameterMap")))
								{
									Previous = Pin->LinkedTo[0]->GetOwningNode();
									break;
								}
							}
							if (UNiagaraNodeFunctionCall* Fn = Cast<UNiagaraNodeFunctionCall>(Previous))
							{
								Modules.Add(Fn);
							}
							Current = Previous;
						}
						Algo::Reverse(Modules);
					}
					TArray<TSharedPtr<FJsonValue>> ModuleJson;
					for (UNiagaraNodeFunctionCall* M : Modules)
					{
						if (!M) { continue; }
						TSharedPtr<FJsonObject> MJ = MakeShared<FJsonObject>();
						MJ->SetStringField(TEXT("name"), M->GetFunctionName());
						MJ->SetBoolField(TEXT("enabled"), M->IsNodeEnabled());
						MJ->SetStringField(TEXT("script"), M->FunctionScript ? M->FunctionScript->GetPathName() : FString());
						TSharedPtr<FJsonObject> Inputs = InputPinsToJson(M);
						if (Inputs->Values.Num() > 0) { MJ->SetObjectField(TEXT("inputs"), Inputs); }
						ModuleJson.Add(MakeShared<FJsonValueObject>(MJ));
					}
					G->SetArrayField(TEXT("modules"), ModuleJson);

					// The numbers set on module inputs (spawn rate, lifetime, ...) live in the script's rapid-iteration
					// parameters, not on the module's pins. Names look like Constants.<Emitter>.<Module>.<Input>.
					const UNiagaraScript* GroupScript = nullptr;
					switch (Out->GetUsage())
					{
					case ENiagaraScriptUsage::ParticleSpawnScript: GroupScript = Data->SpawnScriptProps.Script; break;
					case ENiagaraScriptUsage::ParticleUpdateScript: GroupScript = Data->UpdateScriptProps.Script; break;
					case ENiagaraScriptUsage::EmitterSpawnScript: GroupScript = Data->EmitterSpawnScriptProps.Script; break;
					case ENiagaraScriptUsage::EmitterUpdateScript: GroupScript = Data->EmitterUpdateScriptProps.Script; break;
					default: break;
					}
					TSharedPtr<FJsonObject> InputValues = RapidIterationValues(GroupScript);
					if (InputValues->Values.Num() > 0) { G->SetObjectField(TEXT("module_input_values"), InputValues); }
					Groups.Add(MakeShared<FJsonValueObject>(G));
				}
			}
		}
		E->SetArrayField(TEXT("stack"), Groups);
		Emitters.Add(MakeShared<FJsonValueObject>(E));
	}

	TArray<TSharedPtr<FJsonValue>> UserParams;
	TArray<FNiagaraVariable> Vars;
	System->GetExposedParameters().GetParameters(Vars);
	for (const FNiagaraVariable& V : Vars)
	{
		TSharedPtr<FJsonObject> P = MakeShared<FJsonObject>();
		P->SetStringField(TEXT("name"), V.GetName().ToString());
		P->SetStringField(TEXT("type"), V.GetType().GetName());
		UserParams.Add(MakeShared<FJsonValueObject>(P));
	}

	TSharedPtr<FJsonObject> R = Ok();
	R->SetStringField(TEXT("asset_path"), System->GetPathName());
	R->SetNumberField(TEXT("warmup_time"), System->GetWarmupTime());
	R->SetArrayField(TEXT("emitters"), Emitters);
	R->SetArrayField(TEXT("user_parameters"), UserParams);
	return R;
}

namespace
{
	TSharedPtr<FJsonObject> WidgetToJson(UWidget* Widget, bool bDetail, const FInspectContext& Ctx, int32 Depth)
	{
		TSharedPtr<FJsonObject> J = MakeShared<FJsonObject>();
		J->SetStringField(TEXT("name"), Widget->GetName());
		J->SetStringField(TEXT("class"), Widget->GetClass()->GetName());
		J->SetBoolField(TEXT("is_variable"), Widget->bIsVariable != 0);
		J->SetStringField(TEXT("visibility"), StaticEnum<ESlateVisibility>()->GetNameStringByValue(static_cast<int64>(Widget->GetVisibility())));
		if (const UTextBlock* Text = Cast<UTextBlock>(Widget))
		{
			J->SetStringField(TEXT("text"), Text->GetText().ToString());
		}
		if (bDetail)
		{
			J->SetObjectField(TEXT("changed_properties"), ObjectToJson(Widget, Widget->GetClass()->GetDefaultObject(), 2, Ctx, FString()));
			if (Widget->Slot)
			{
				J->SetObjectField(TEXT("slot"), ObjectToJson(Widget->Slot, Widget->Slot->GetClass()->GetDefaultObject(), 2, Ctx, FString()));
			}
		}
		if (const UPanelWidget* Panel = Cast<UPanelWidget>(Widget))
		{
			if (Depth > 0 && Panel->GetChildrenCount() > 0)
			{
				TArray<TSharedPtr<FJsonValue>> Children;
				for (int32 i = 0; i < Panel->GetChildrenCount(); ++i)
				{
					if (UWidget* Child = Panel->GetChildAt(i))
					{
						Children.Add(MakeShared<FJsonValueObject>(WidgetToJson(Child, bDetail, Ctx, Depth - 1)));
					}
				}
				J->SetArrayField(TEXT("children"), Children);
			}
		}
		return J;
	}
}

TSharedPtr<FJsonObject> FInspectCommands::HandleGetWidgetTree(const TSharedPtr<FJsonObject>& Params)
{
	FString AssetPath;
	if (!Params->TryGetStringField(TEXT("asset_path"), AssetPath))
	{
		return FCommonUtils::CreateErrorResponse(TEXT("Missing 'asset_path' parameter"));
	}
	UWidgetBlueprint* WidgetBP = Cast<UWidgetBlueprint>(LoadAnyAsset(AssetPath));
	if (!WidgetBP)
	{
		return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("WidgetBlueprint not found: %s"), *AssetPath));
	}
	bool bDetail = false;
	Params->TryGetBoolField(TEXT("detail"), bDetail);
	const int32 MaxDepth = GetIntParam(Params, TEXT("max_depth"), 20);

	FInspectContext Ctx;
	Ctx.Root = WidgetBP;

	TSharedPtr<FJsonObject> R = Ok();
	R->SetStringField(TEXT("asset_path"), WidgetBP->GetPathName());
	R->SetStringField(TEXT("parent_class"), WidgetBP->ParentClass ? WidgetBP->ParentClass->GetPathName() : FString());
	if (WidgetBP->WidgetTree && WidgetBP->WidgetTree->RootWidget)
	{
		R->SetObjectField(TEXT("root"), WidgetToJson(WidgetBP->WidgetTree->RootWidget, bDetail, Ctx, MaxDepth));
	}

	// Property and event bindings set in the designer (a widget property driven by a function)
	TArray<TSharedPtr<FJsonValue>> Bindings;
	for (const FDelegateEditorBinding& B : WidgetBP->Bindings)
	{
		TSharedPtr<FJsonObject> BJ = MakeShared<FJsonObject>();
		BJ->SetStringField(TEXT("widget"), B.ObjectName);
		BJ->SetStringField(TEXT("property"), B.PropertyName.ToString());
		BJ->SetStringField(TEXT("function"), B.FunctionName.ToString());
		Bindings.Add(MakeShared<FJsonValueObject>(BJ));
	}
	R->SetArrayField(TEXT("bindings"), Bindings);
	return R;
}

namespace
{
	TSharedPtr<FJsonObject> BTGraphNodeToJson(UBehaviorTreeGraphNode* Node, bool bProps, const FInspectContext& Ctx, int32 Depth)
	{
		TSharedPtr<FJsonObject> J = MakeShared<FJsonObject>();
		J->SetStringField(TEXT("node_id"), Node->NodeGuid.ToString(EGuidFormats::Digits));
		const TCHAR* Kind = TEXT("node");
		if (Cast<UBehaviorTreeGraphNode_Root>(Node)) { Kind = TEXT("root"); }
		else if (Cast<UBehaviorTreeGraphNode_Composite>(Node)) { Kind = TEXT("composite"); }
		else if (Cast<UBehaviorTreeGraphNode_Task>(Node)) { Kind = TEXT("task"); }
		else if (Cast<UBehaviorTreeGraphNode_Decorator>(Node)) { Kind = TEXT("decorator"); }
		else if (Cast<UBehaviorTreeGraphNode_Service>(Node)) { Kind = TEXT("service"); }
		J->SetStringField(TEXT("kind"), Kind);
		J->SetStringField(TEXT("title"), Node->GetNodeTitle(ENodeTitleType::ListView).ToString());
		if (Node->NodeInstance)
		{
			J->SetStringField(TEXT("class"), Node->NodeInstance->GetClass()->GetName());
			if (bProps)
			{
				TSharedPtr<FJsonObject> Props = ObjectToJson(Node->NodeInstance, Node->NodeInstance->GetClass()->GetDefaultObject(), 3, Ctx, FString());
				if (Props->Values.Num() > 0) { J->SetObjectField(TEXT("properties"), Props); }
			}
		}
		for (int32 Pass = 0; Pass < 2; ++Pass)
		{
			const TArray<TObjectPtr<UBehaviorTreeGraphNode>>& Subs = Pass == 0 ? Node->Decorators : Node->Services;
			if (Subs.Num() == 0) { continue; }
			TArray<TSharedPtr<FJsonValue>> Arr;
			for (UBehaviorTreeGraphNode* Sub : Subs)
			{
				if (Sub) { Arr.Add(MakeShared<FJsonValueObject>(BTGraphNodeToJson(Sub, bProps, Ctx, Depth - 1))); }
			}
			J->SetArrayField(Pass == 0 ? TEXT("decorators") : TEXT("services"), Arr);
		}
		if (Depth > 0)
		{
			// Children run left to right: the order is the nodes' X position in the graph
			TArray<UBehaviorTreeGraphNode*> Children;
			if (UEdGraphPin* Out = Node->GetOutputPin())
			{
				for (UEdGraphPin* Linked : Out->LinkedTo)
				{
					if (Linked && Linked->GetOwningNode()) { if (UBehaviorTreeGraphNode* C = Cast<UBehaviorTreeGraphNode>(Linked->GetOwningNode())) { Children.Add(C); } }
				}
			}
			Children.Sort([](const UBehaviorTreeGraphNode& A, const UBehaviorTreeGraphNode& B) { return A.NodePosX < B.NodePosX; });
			if (Children.Num() > 0)
			{
				TArray<TSharedPtr<FJsonValue>> Arr;
				for (UBehaviorTreeGraphNode* C : Children) { Arr.Add(MakeShared<FJsonValueObject>(BTGraphNodeToJson(C, bProps, Ctx, Depth - 1))); }
				J->SetArrayField(TEXT("children"), Arr);
			}
		}
		return J;
	}
}

TSharedPtr<FJsonObject> FInspectCommands::HandleGetBehaviorTreeGraph(const TSharedPtr<FJsonObject>& Params)
{
	FString AssetPath;
	if (!Params->TryGetStringField(TEXT("asset_path"), AssetPath))
	{
		return FCommonUtils::CreateErrorResponse(TEXT("Missing 'asset_path' parameter"));
	}
	UBehaviorTree* Tree = Cast<UBehaviorTree>(LoadAnyAsset(AssetPath));
	if (!Tree) { return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("BehaviorTree not found: %s"), *AssetPath)); }
	UBehaviorTreeGraph* Graph = Cast<UBehaviorTreeGraph>(Tree->BTGraph);
	if (!Graph)
	{
		// never opened in the editor: nothing to show yet (the first add_bt_node creates the graph)
		TSharedPtr<FJsonObject> Empty = Ok();
		Empty->SetStringField(TEXT("asset_path"), Tree->GetPathName());
		Empty->SetStringField(TEXT("note"), TEXT("The tree has no editor graph yet (it was never opened in the editor); the first add_bt_node creates it."));
		return Empty;
	}
	bool bProps = true;
	Params->TryGetBoolField(TEXT("properties"), bProps);
	const int32 Depth = GetIntParam(Params, TEXT("max_depth"), 20);

	FInspectContext Ctx;
	Ctx.Root = Tree;
	TSharedPtr<FJsonObject> R = Ok();
	R->SetStringField(TEXT("asset_path"), Tree->GetPathName());
	R->SetStringField(TEXT("blackboard"), Tree->BlackboardAsset ? Tree->BlackboardAsset->GetPathName() : FString());
	for (UEdGraphNode* N : Graph->Nodes)
	{
		if (UBehaviorTreeGraphNode_Root* Root = Cast<UBehaviorTreeGraphNode_Root>(N))
		{
			R->SetObjectField(TEXT("root"), BTGraphNodeToJson(Root, bProps, Ctx, Depth));
			break;
		}
	}
	return R;
}

TSharedPtr<FJsonObject> FInspectCommands::HandleGetAssetReferences(const TSharedPtr<FJsonObject>& Params)
{
	FString AssetPath;
	if (!Params->TryGetStringField(TEXT("asset_path"), AssetPath))
	{
		return FCommonUtils::CreateErrorResponse(TEXT("Missing 'asset_path' parameter"));
	}
	FString Direction = TEXT("both");
	Params->TryGetStringField(TEXT("direction"), Direction);
	bool bIncludeEngine = false;
	Params->TryGetBoolField(TEXT("include_engine"), bIncludeEngine);
	const int32 Limit = GetIntParam(Params, TEXT("limit"), 200);

	const FString PackageName = FPackageName::ObjectPathToPackageName(AssetPath);
	IAssetRegistry& Registry = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry")).Get();

	auto Collect = [&](bool bReferencers) -> TArray<TSharedPtr<FJsonValue>>
	{
		TArray<FAssetDependency> Found;
		if (bReferencers)
		{
			Registry.GetReferencers(FAssetIdentifier(FName(*PackageName)), Found, UE::AssetRegistry::EDependencyCategory::Package);
		}
		else
		{
			Registry.GetDependencies(FAssetIdentifier(FName(*PackageName)), Found, UE::AssetRegistry::EDependencyCategory::Package);
		}
		TArray<TSharedPtr<FJsonValue>> Out;
		TSet<FName> Seen;
		for (const FAssetDependency& Dep : Found)
		{
			const FName Pkg = Dep.AssetId.PackageName;
			if (Pkg.IsNone() || Seen.Contains(Pkg) || Pkg == FName(*PackageName)) { continue; }
			const FString PkgString = Pkg.ToString();
			if (!bIncludeEngine && !PkgString.StartsWith(TEXT("/Game"))) { continue; }
			Seen.Add(Pkg);
			if (Out.Num() >= Limit) { break; }
			TSharedPtr<FJsonObject> J = MakeShared<FJsonObject>();
			J->SetStringField(TEXT("package"), PkgString);
			TArray<FAssetData> Assets;
			Registry.GetAssetsByPackageName(Pkg, Assets);
			if (Assets.Num() > 0) { J->SetStringField(TEXT("class"), Assets[0].AssetClassPath.GetAssetName().ToString()); }
			J->SetBoolField(TEXT("hard"), EnumHasAnyFlags(Dep.Properties, UE::AssetRegistry::EDependencyProperty::Hard));
			Out.Add(MakeShared<FJsonValueObject>(J));
		}
		return Out;
	};

	TSharedPtr<FJsonObject> R = Ok();
	R->SetStringField(TEXT("package"), PackageName);
	if (Direction == TEXT("both") || Direction == TEXT("referencers"))
	{
		R->SetArrayField(TEXT("referenced_by"), Collect(true));
	}
	if (Direction == TEXT("both") || Direction == TEXT("dependencies"))
	{
		R->SetArrayField(TEXT("uses"), Collect(false));
	}
	return R;
}

TSharedPtr<FJsonObject> FInspectCommands::HandleGetAnimAsset(const TSharedPtr<FJsonObject>& Params)
{
	FString AssetPath;
	if (!Params->TryGetStringField(TEXT("asset_path"), AssetPath))
	{
		return FCommonUtils::CreateErrorResponse(TEXT("Missing 'asset_path' parameter"));
	}
	UAnimationAsset* Asset = Cast<UAnimationAsset>(LoadAnyAsset(AssetPath));
	if (!Asset)
	{
		return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("Animation asset not found: %s"), *AssetPath));
	}

	TSharedPtr<FJsonObject> R = Ok();
	R->SetStringField(TEXT("asset_path"), Asset->GetPathName());
	R->SetStringField(TEXT("class"), Asset->GetClass()->GetName());
	if (const USkeleton* Skeleton = Asset->GetSkeleton()) { R->SetStringField(TEXT("skeleton"), Skeleton->GetPathName()); }

	if (const UAnimSequenceBase* Seq = Cast<UAnimSequenceBase>(Asset))
	{
		R->SetNumberField(TEXT("length"), Seq->GetPlayLength());
		R->SetNumberField(TEXT("rate_scale"), Seq->RateScale);
		TArray<TSharedPtr<FJsonValue>> Notifies;
		for (const FAnimNotifyEvent& N : Seq->Notifies)
		{
			TSharedPtr<FJsonObject> J = MakeShared<FJsonObject>();
			J->SetStringField(TEXT("name"), N.NotifyName.ToString());
			J->SetNumberField(TEXT("time"), N.GetTime());
			J->SetNumberField(TEXT("duration"), N.Duration);
			J->SetNumberField(TEXT("track"), N.TrackIndex);
			if (N.Notify) { J->SetStringField(TEXT("notify_class"), N.Notify->GetClass()->GetName()); }
			if (N.NotifyStateClass) { J->SetStringField(TEXT("state_class"), N.NotifyStateClass->GetClass()->GetName()); }
			Notifies.Add(MakeShared<FJsonValueObject>(J));
		}
		R->SetArrayField(TEXT("notifies"), Notifies);
	}

	if (const UAnimMontage* Montage = Cast<UAnimMontage>(Asset))
	{
		R->SetNumberField(TEXT("blend_in"), Montage->BlendIn.GetBlendTime());
		R->SetNumberField(TEXT("blend_out"), Montage->BlendOut.GetBlendTime());
		TArray<TSharedPtr<FJsonValue>> Slots;
		for (const FSlotAnimationTrack& Track : Montage->SlotAnimTracks)
		{
			TSharedPtr<FJsonObject> S = MakeShared<FJsonObject>();
			S->SetStringField(TEXT("slot"), Track.SlotName.ToString());
			TArray<TSharedPtr<FJsonValue>> Segments;
			for (const FAnimSegment& Seg : Track.AnimTrack.AnimSegments)
			{
				TSharedPtr<FJsonObject> G = MakeShared<FJsonObject>();
				G->SetStringField(TEXT("animation"), Seg.GetAnimReference() ? Seg.GetAnimReference()->GetPathName() : FString());
				G->SetNumberField(TEXT("start_pos"), Seg.StartPos);
				G->SetNumberField(TEXT("anim_start"), Seg.AnimStartTime);
				G->SetNumberField(TEXT("anim_end"), Seg.AnimEndTime);
				G->SetNumberField(TEXT("play_rate"), Seg.AnimPlayRate);
				G->SetNumberField(TEXT("loops"), Seg.LoopingCount);
				Segments.Add(MakeShared<FJsonValueObject>(G));
			}
			S->SetArrayField(TEXT("segments"), Segments);
			Slots.Add(MakeShared<FJsonValueObject>(S));
		}
		R->SetArrayField(TEXT("slots"), Slots);
		TArray<TSharedPtr<FJsonValue>> Sections;
		for (const FCompositeSection& Sec : Montage->CompositeSections)
		{
			TSharedPtr<FJsonObject> J = MakeShared<FJsonObject>();
			J->SetStringField(TEXT("name"), Sec.SectionName.ToString());
			J->SetNumberField(TEXT("time"), Sec.GetTime());
			J->SetStringField(TEXT("next"), Sec.NextSectionName.ToString());
			Sections.Add(MakeShared<FJsonValueObject>(J));
		}
		R->SetArrayField(TEXT("sections"), Sections);
	}

	if (const UBlendSpace* Blend = Cast<UBlendSpace>(Asset))
	{
		TArray<TSharedPtr<FJsonValue>> Axes;
		for (int32 i = 0; i < 2; ++i)
		{
			const FBlendParameter& P = Blend->GetBlendParameter(i);
			if (P.DisplayName.IsEmpty() && P.Min == P.Max) { continue; }
			TSharedPtr<FJsonObject> J = MakeShared<FJsonObject>();
			J->SetStringField(TEXT("name"), P.DisplayName);
			J->SetNumberField(TEXT("min"), P.Min);
			J->SetNumberField(TEXT("max"), P.Max);
			J->SetNumberField(TEXT("grid"), P.GridNum);
			Axes.Add(MakeShared<FJsonValueObject>(J));
		}
		R->SetArrayField(TEXT("axes"), Axes);
		TArray<TSharedPtr<FJsonValue>> Samples;
		for (const FBlendSample& S : Blend->GetBlendSamples())
		{
			TSharedPtr<FJsonObject> J = MakeShared<FJsonObject>();
			J->SetStringField(TEXT("animation"), S.Animation ? S.Animation->GetPathName() : FString());
			J->SetNumberField(TEXT("x"), S.SampleValue.X);
			J->SetNumberField(TEXT("y"), S.SampleValue.Y);
			J->SetNumberField(TEXT("rate_scale"), S.RateScale);
			Samples.Add(MakeShared<FJsonValueObject>(J));
		}
		R->SetArrayField(TEXT("samples"), Samples);
	}
	return R;
}
