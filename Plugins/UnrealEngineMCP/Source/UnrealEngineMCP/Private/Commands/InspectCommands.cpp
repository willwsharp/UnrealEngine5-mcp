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
			static const TSet<FName> AlwaysSkip = { FName("ParentNode"), FName("TreeAsset") };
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
			const bool bInline = Depth > 0 && !Obj->IsA<UClass>() && !Obj->IsAsset() && Ctx.Root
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
	return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("Unknown inspect command: %s"), *CommandType));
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
