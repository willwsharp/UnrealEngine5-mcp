#include "Commands/GraphStructCommands.h"
#include "Commands/CommonUtils.h"

#include "AssetRegistry/AssetRegistryModule.h"
#include "EdGraph/EdGraph.h"
#include "EdGraphSchema_K2.h"
#include "Engine/Blueprint.h"
#include "Engine/UserDefinedEnum.h"
#include "GameplayTagContainer.h"
#include "K2Node_EditablePinBase.h"
#include "K2Node_FunctionEntry.h"
#include "K2Node_FunctionResult.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/EnumEditorUtils.h"
#include "UObject/Package.h"

namespace
{
	// "/Game/A/B" -> "/Game/A/B.B"; leaves "/Game/A/B.B" alone.
	FString ToObjectPath(const FString& In)
	{
		if (In.Contains(TEXT("."))) { return In; }
		FString Name;
		In.Split(TEXT("/"), nullptr, &Name, ESearchCase::IgnoreCase, ESearchDir::FromEnd);
		return In + TEXT(".") + Name;
	}

	UClass* ResolveClass(const FString& Name)
	{
		if (Name.StartsWith(TEXT("/")))
		{
			const FString ObjPath = ToObjectPath(Name);
			if (UBlueprint* BP = LoadObject<UBlueprint>(nullptr, *ObjPath)) { return BP->GeneratedClass; }
			if (UClass* C = LoadObject<UClass>(nullptr, *ObjPath)) { return C; }
			return nullptr;
		}
		return FCommonUtils::FindClassByName(Name);
	}

	bool ParsePinType(const FString& Type, const FString& Sub, bool bArray, FEdGraphPinType& Out, FString& Err, UBlueprint* Self = nullptr)
	{
		Out = FEdGraphPinType();
		if (Type == TEXT("Boolean") || Type == TEXT("Bool")) { Out.PinCategory = UEdGraphSchema_K2::PC_Boolean; }
		else if (Type == TEXT("Integer") || Type == TEXT("Int")) { Out.PinCategory = UEdGraphSchema_K2::PC_Int; }
		else if (Type == TEXT("Float") || Type == TEXT("Double"))
		{
			Out.PinCategory = UEdGraphSchema_K2::PC_Real;
			Out.PinSubCategory = Type == TEXT("Double") ? TEXT("double") : TEXT("float");
		}
		else if (Type == TEXT("String")) { Out.PinCategory = UEdGraphSchema_K2::PC_String; }
		else if (Type == TEXT("Name")) { Out.PinCategory = UEdGraphSchema_K2::PC_Name; }
		else if (Type == TEXT("Text")) { Out.PinCategory = UEdGraphSchema_K2::PC_Text; }
		else if (Type == TEXT("GameplayTag"))
		{
			Out.PinCategory = UEdGraphSchema_K2::PC_Struct;
			Out.PinSubCategoryObject = FGameplayTag::StaticStruct();
		}
		else if (Type == TEXT("Object") || Type == TEXT("Class"))
		{
			Out.PinCategory = Type == TEXT("Object") ? UEdGraphSchema_K2::PC_Object : UEdGraphSchema_K2::PC_Class;
			if (Sub.IsEmpty()) { Out.PinSubCategoryObject = UObject::StaticClass(); }
			else
			{
				// The Blueprint being edited can name its own class (e.g. WBP_X_C) before it has been compiled.
				UClass* C = (Self && Self->GeneratedClass && (Sub == Self->GeneratedClass->GetName() || Sub == Self->GetName()))
					? static_cast<UClass*>(Self->GeneratedClass) : ResolveClass(Sub);
				if (!C) { Err = FString::Printf(TEXT("Class not found: %s"), *Sub); return false; }
				Out.PinSubCategoryObject = C;
			}
		}
		else if (Type == TEXT("Enum"))
		{
			if (Sub.IsEmpty()) { Err = TEXT("Enum type needs sub_type (the enum asset path)"); return false; }
			UEnum* E = Sub.StartsWith(TEXT("/")) ? LoadObject<UEnum>(nullptr, *ToObjectPath(Sub))
			                                     : FindFirstObject<UEnum>(*Sub, EFindFirstObjectOptions::None);
			if (!E) { Err = FString::Printf(TEXT("Enum not found: %s"), *Sub); return false; }
			Out.PinCategory = UEdGraphSchema_K2::PC_Byte;
			Out.PinSubCategoryObject = E;
		}
		else if (Type == TEXT("Struct"))
		{
			UScriptStruct* S = Sub.IsEmpty() ? nullptr : FindFirstObject<UScriptStruct>(*Sub, EFindFirstObjectOptions::None);
			if (!S && Sub.StartsWith(TEXT("/"))) { S = LoadObject<UScriptStruct>(nullptr, *ToObjectPath(Sub)); }
			if (!S) { Err = FString::Printf(TEXT("Struct not found: %s"), *Sub); return false; }
			Out.PinCategory = UEdGraphSchema_K2::PC_Struct;
			Out.PinSubCategoryObject = S;
		}
		else { Err = FString::Printf(TEXT("Unsupported type: %s"), *Type); return false; }
		if (bArray) { Out.ContainerType = EPinContainerType::Array; }
		return true;
	}

	UK2Node_FunctionEntry* FindEntry(UEdGraph* Graph)
	{
		for (UEdGraphNode* N : Graph->Nodes)
		{
			if (UK2Node_FunctionEntry* E = Cast<UK2Node_FunctionEntry>(N)) { return E; }
		}
		return nullptr;
	}

	// Adds one pin described by a JSON object {name,type,sub_type,is_array}. Returns an error string or empty.
	FString AddPinFromJson(UBlueprint* BP, UK2Node_FunctionEntry* Entry, bool bOutput, const TSharedPtr<FJsonObject>& Def)
	{
		FString Name, Type, Sub;
		bool bArray = false;
		if (!Def->TryGetStringField(TEXT("name"), Name) || !Def->TryGetStringField(TEXT("type"), Type))
		{
			return TEXT("Each pin needs 'name' and 'type'");
		}
		Def->TryGetStringField(TEXT("sub_type"), Sub);
		Def->TryGetBoolField(TEXT("is_array"), bArray);
		FEdGraphPinType PinType;
		FString Err;
		if (!ParsePinType(Type, Sub, bArray, PinType, Err, BP)) { return Err; }

		UK2Node_EditablePinBase* Target = Entry;
		EEdGraphPinDirection Dir = EGPD_Output; // entry node outputs are the function's inputs
		if (bOutput)
		{
			Target = FBlueprintEditorUtils::FindOrCreateFunctionResultNode(Entry);
			Dir = EGPD_Input; // result node inputs are the function's outputs
		}
		if (!Target) { return TEXT("Could not get the function entry/result node"); }
		if (!Target->CreateUserDefinedPin(FName(*Name), PinType, Dir)) { return FString::Printf(TEXT("Could not create pin '%s'"), *Name); }
		return FString();
	}

	TSharedPtr<FJsonValue> EnumEntries(UUserDefinedEnum* E)
	{
		TArray<TSharedPtr<FJsonValue>> A;
		for (int32 i = 0; i < E->NumEnums() - 1; ++i)
		{
			TSharedPtr<FJsonObject> O = MakeShared<FJsonObject>();
			O->SetNumberField(TEXT("index"), i);
			O->SetStringField(TEXT("name"), E->GetNameStringByIndex(i));
			O->SetStringField(TEXT("display_name"), E->GetDisplayNameTextByIndex(i).ToString());
			A.Add(MakeShared<FJsonValueObject>(O));
		}
		return MakeShared<FJsonValueArray>(A);
	}

	// Appends an entry to a user enum and gives it a display name. Returns the new index or -1.
	int32 AppendEntry(UUserDefinedEnum* E, const FString& DisplayName)
	{
		FEnumEditorUtils::AddNewEnumeratorForUserDefinedEnum(E);
		const int32 Index = E->NumEnums() - 2;
		if (Index < 0) { return -1; }
		if (!DisplayName.IsEmpty()) { FEnumEditorUtils::SetEnumeratorDisplayName(E, Index, FText::FromString(DisplayName)); }
		return Index;
	}
}

TSharedPtr<FJsonObject> FGraphStructCommands::HandleCommand(const FString& CommandType, const TSharedPtr<FJsonObject>& Params)
{
	TSharedPtr<FJsonObject> R = MakeShared<FJsonObject>();
	R->SetBoolField(TEXT("success"), true);

	if (CommandType == TEXT("add_function_graph") || CommandType == TEXT("add_function_pin"))
	{
		FString BPName, BPPath = TEXT("/Game/Blueprints/");
		if (!Params->TryGetStringField(TEXT("blueprint_name"), BPName)) { return FCommonUtils::CreateErrorResponse(TEXT("Missing 'blueprint_name'")); }
		Params->TryGetStringField(TEXT("blueprint_path"), BPPath);
		UBlueprint* BP = FCommonUtils::FindBlueprint(BPName, BPPath);
		if (!BP) { return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("Blueprint not found: %s in %s"), *BPName, *BPPath)); }

		if (CommandType == TEXT("add_function_graph"))
		{
			FString FuncName;
			if (!Params->TryGetStringField(TEXT("function_name"), FuncName) || FuncName.IsEmpty()) { return FCommonUtils::CreateErrorResponse(TEXT("Missing 'function_name'")); }
			for (UEdGraph* G : BP->FunctionGraphs)
			{
				if (G && G->GetFName() == FName(*FuncName)) { return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("A function named %s already exists"), *FuncName)); }
			}
			UEdGraph* Graph = FBlueprintEditorUtils::CreateNewGraph(BP, FName(*FuncName), UEdGraph::StaticClass(), UEdGraphSchema_K2::StaticClass());
			if (!Graph) { return FCommonUtils::CreateErrorResponse(TEXT("Could not create graph")); }
			FBlueprintEditorUtils::AddFunctionGraph<UClass>(BP, Graph, /*bIsUserCreated*/ true, nullptr);
			UK2Node_FunctionEntry* Entry = FindEntry(Graph);
			if (!Entry) { return FCommonUtils::CreateErrorResponse(TEXT("New function has no entry node")); }

			const TArray<TSharedPtr<FJsonValue>>* Arr = nullptr;
			for (int32 Pass = 0; Pass < 2; ++Pass)
			{
				if (Params->TryGetArrayField(Pass == 0 ? TEXT("inputs") : TEXT("outputs"), Arr) && Arr)
				{
					for (const TSharedPtr<FJsonValue>& V : *Arr)
					{
						const TSharedPtr<FJsonObject>* O = nullptr;
						if (!V->TryGetObject(O) || !O) { return FCommonUtils::CreateErrorResponse(TEXT("inputs/outputs must be objects")); }
						const FString Err = AddPinFromJson(BP, Entry, Pass == 1, *O);
						if (!Err.IsEmpty()) { return FCommonUtils::CreateErrorResponse(Err); }
					}
				}
			}
			FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(BP);
			R->SetStringField(TEXT("graph_name"), Graph->GetName());
			R->SetStringField(TEXT("entry_node_id"), Entry->NodeGuid.ToString());
			if (Params->TryGetArrayField(TEXT("outputs"), Arr) && Arr && Arr->Num() > 0)
			{
				if (UK2Node_FunctionResult* Res = FBlueprintEditorUtils::FindOrCreateFunctionResultNode(Entry))
				{
					R->SetStringField(TEXT("result_node_id"), Res->NodeGuid.ToString());
				}
			}
			return R;
		}

		// add_function_pin
		FString GraphName, Direction;
		if (!Params->TryGetStringField(TEXT("graph_name"), GraphName)) { return FCommonUtils::CreateErrorResponse(TEXT("Missing 'graph_name'")); }
		Params->TryGetStringField(TEXT("direction"), Direction);
		const bool bOutput = Direction.Equals(TEXT("output"), ESearchCase::IgnoreCase);
		if (!bOutput && !Direction.Equals(TEXT("input"), ESearchCase::IgnoreCase)) { return FCommonUtils::CreateErrorResponse(TEXT("'direction' must be input or output")); }
		UEdGraph* Graph = FCommonUtils::FindGraphByName(BP, GraphName);
		if (!Graph) { return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("Graph not found: %s"), *GraphName)); }
		UK2Node_FunctionEntry* Entry = FindEntry(Graph);
		if (!Entry) { return FCommonUtils::CreateErrorResponse(TEXT("Graph is not a function graph")); }
		TSharedPtr<FJsonObject> Def = MakeShared<FJsonObject>();
		for (const TCHAR* Key : { TEXT("pin_name"), TEXT("pin_type"), TEXT("sub_type") })
		{
			FString V;
			if (Params->TryGetStringField(Key, V))
			{
				Def->SetStringField(FString(Key) == TEXT("pin_name") ? TEXT("name") : FString(Key) == TEXT("pin_type") ? TEXT("type") : TEXT("sub_type"), V);
			}
		}
		bool bArray = false;
		Params->TryGetBoolField(TEXT("is_array"), bArray);
		Def->SetBoolField(TEXT("is_array"), bArray);
		const FString Err = AddPinFromJson(BP, Entry, bOutput, Def);
		if (!Err.IsEmpty()) { return FCommonUtils::CreateErrorResponse(Err); }
		FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(BP);
		R->SetStringField(TEXT("graph_name"), Graph->GetName());
		R->SetStringField(TEXT("entry_node_id"), Entry->NodeGuid.ToString());
		if (bOutput)
		{
			if (UK2Node_FunctionResult* Res = FBlueprintEditorUtils::FindOrCreateFunctionResultNode(Entry)) { R->SetStringField(TEXT("result_node_id"), Res->NodeGuid.ToString()); }
		}
		return R;
	}

	if (CommandType == TEXT("delete_function_graph"))
	{
		FString BPName, BPPath = TEXT("/Game/Blueprints/"), GraphName;
		if (!Params->TryGetStringField(TEXT("blueprint_name"), BPName)) { return FCommonUtils::CreateErrorResponse(TEXT("Missing 'blueprint_name'")); }
		Params->TryGetStringField(TEXT("blueprint_path"), BPPath);
		if (!Params->TryGetStringField(TEXT("graph_name"), GraphName) || GraphName.IsEmpty()) { return FCommonUtils::CreateErrorResponse(TEXT("Missing 'graph_name'")); }
		UBlueprint* BP = FCommonUtils::FindBlueprint(BPName, BPPath);
		if (!BP) { return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("Blueprint not found: %s in %s"), *BPName, *BPPath)); }

		const FName GraphFName(*GraphName);
		for (const UEdGraph* G : BP->UbergraphPages)
		{
			if (G && G->GetFName() == GraphFName) { return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("Refusing to delete %s: it is an event graph (ubergraph), not a function"), *GraphName)); }
		}
		for (const UEdGraph* G : BP->MacroGraphs)
		{
			if (G && G->GetFName() == GraphFName) { return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("Refusing to delete %s: it is a macro graph, not a function"), *GraphName)); }
		}
		for (const UEdGraph* G : BP->DelegateSignatureGraphs)
		{
			if (G && G->GetFName() == GraphFName) { return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("Refusing to delete %s: it is an event dispatcher signature graph, not a function"), *GraphName)); }
		}
		UEdGraph* Target = nullptr;
		for (UEdGraph* G : BP->FunctionGraphs)
		{
			if (G && G->GetFName() == GraphFName) { Target = G; break; }
		}
		if (!Target) { return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("Function graph not found: %s in %s"), *GraphName, *BPName)); }

		FBlueprintEditorUtils::RemoveGraph(BP, Target);
		FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(BP);
		R->SetStringField(TEXT("deleted_graph"), GraphName);
		R->SetStringField(TEXT("blueprint_name"), BPName);
		R->SetStringField(TEXT("note"), TEXT("Removed in memory only; the asset is not saved."));
		return R;
	}

	if (CommandType == TEXT("rename_function_graph"))
	{
		FString BPName, BPPath = TEXT("/Game/Blueprints/"), GraphName, NewName;
		if (!Params->TryGetStringField(TEXT("blueprint_name"), BPName)) { return FCommonUtils::CreateErrorResponse(TEXT("Missing 'blueprint_name'")); }
		Params->TryGetStringField(TEXT("blueprint_path"), BPPath);
		if (!Params->TryGetStringField(TEXT("graph_name"), GraphName) || GraphName.IsEmpty()) { return FCommonUtils::CreateErrorResponse(TEXT("Missing 'graph_name'")); }
		if (!Params->TryGetStringField(TEXT("new_name"), NewName) || NewName.IsEmpty()) { return FCommonUtils::CreateErrorResponse(TEXT("Missing 'new_name'")); }
		UBlueprint* BP = FCommonUtils::FindBlueprint(BPName, BPPath);
		if (!BP) { return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("Blueprint not found: %s in %s"), *BPName, *BPPath)); }

		UEdGraph* Target = nullptr;
		for (UEdGraph* G : BP->FunctionGraphs)
		{
			if (G && G->GetFName() == FName(*GraphName)) { Target = G; break; }
		}
		if (!Target) { return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("Function graph not found: %s in %s"), *GraphName, *BPName)); }
		if (!FindEntry(Target)) { return FCommonUtils::CreateErrorResponse(TEXT("Graph is not a user function (no entry node)")); }
		TArray<UEdGraph*> All;
		BP->GetAllGraphs(All);
		for (const UEdGraph* G : All)
		{
			if (G && G->GetFName() == FName(*NewName)) { return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("A graph named %s already exists"), *NewName)); }
		}

		FBlueprintEditorUtils::RenameGraph(Target, NewName);
		FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(BP);
		R->SetStringField(TEXT("old_name"), GraphName);
		R->SetStringField(TEXT("graph_name"), Target->GetName());
		R->SetStringField(TEXT("note"), TEXT("Renamed in memory only; the asset is not saved. Compile and check callers."));
		return R;
	}

	if (CommandType == TEXT("add_event_dispatcher"))
	{
		FString BPName, BPPath = TEXT("/Game/Blueprints/"), DispatcherName;
		if (!Params->TryGetStringField(TEXT("blueprint_name"), BPName)) { return FCommonUtils::CreateErrorResponse(TEXT("Missing 'blueprint_name'")); }
		Params->TryGetStringField(TEXT("blueprint_path"), BPPath);
		if (!Params->TryGetStringField(TEXT("dispatcher_name"), DispatcherName) || DispatcherName.IsEmpty()) { return FCommonUtils::CreateErrorResponse(TEXT("Missing 'dispatcher_name'")); }
		UBlueprint* BP = FCommonUtils::FindBlueprint(BPName, BPPath);
		if (!BP) { return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("Blueprint not found: %s in %s"), *BPName, *BPPath)); }

		const FName DispatcherFName(*DispatcherName);
		for (const FBPVariableDescription& Var : BP->NewVariables)
		{
			if (Var.VarName == DispatcherFName) { return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("A variable or dispatcher named %s already exists"), *DispatcherName)); }
		}
		for (const UEdGraph* G : BP->DelegateSignatureGraphs)
		{
			if (G && G->GetFName() == DispatcherFName) { return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("A dispatcher named %s already exists"), *DispatcherName)); }
		}

		// Check every input type first so a bad one leaves nothing behind.
		const TArray<TSharedPtr<FJsonValue>>* Inputs = nullptr;
		Params->TryGetArrayField(TEXT("inputs"), Inputs);
		if (Inputs)
		{
			for (const TSharedPtr<FJsonValue>& V : *Inputs)
			{
				const TSharedPtr<FJsonObject>* O = nullptr;
				if (!V->TryGetObject(O) || !O) { return FCommonUtils::CreateErrorResponse(TEXT("inputs must be objects")); }
				FString N, T, Sub;
				bool bArr = false;
				if (!(*O)->TryGetStringField(TEXT("name"), N) || !(*O)->TryGetStringField(TEXT("type"), T)) { return FCommonUtils::CreateErrorResponse(TEXT("Each input needs 'name' and 'type'")); }
				(*O)->TryGetStringField(TEXT("sub_type"), Sub);
				(*O)->TryGetBoolField(TEXT("is_array"), bArr);
				FEdGraphPinType Tmp;
				FString TypeErr;
				if (!ParsePinType(T, Sub, bArr, Tmp, TypeErr, BP)) { return FCommonUtils::CreateErrorResponse(TypeErr); }
			}
		}

		// Same steps as the Blueprint editor's "Add Event Dispatcher": a multicast delegate variable plus a signature graph.
		FEdGraphPinType DelegateType;
		DelegateType.PinCategory = UEdGraphSchema_K2::PC_MCDelegate;
		if (!FBlueprintEditorUtils::AddMemberVariable(BP, DispatcherFName, DelegateType))
		{
			return FCommonUtils::CreateErrorResponse(TEXT("Could not create the dispatcher variable"));
		}
		UEdGraph* Graph = FBlueprintEditorUtils::CreateNewGraph(BP, DispatcherFName, UEdGraph::StaticClass(), UEdGraphSchema_K2::StaticClass());
		if (!Graph) { return FCommonUtils::CreateErrorResponse(TEXT("Could not create the signature graph")); }
		Graph->bEditable = false;
		const UEdGraphSchema_K2* K2Schema = GetDefault<UEdGraphSchema_K2>();
		K2Schema->CreateDefaultNodesForGraph(*Graph);
		K2Schema->CreateFunctionGraphTerminators(*Graph, (UClass*)nullptr);
		K2Schema->AddExtraFunctionFlags(Graph, (FUNC_BlueprintCallable | FUNC_BlueprintEvent | FUNC_Public));
		K2Schema->MarkFunctionEntryAsEditable(Graph, true);
		BP->DelegateSignatureGraphs.Add(Graph);

		UK2Node_FunctionEntry* Entry = FindEntry(Graph);
		if (!Entry) { return FCommonUtils::CreateErrorResponse(TEXT("The signature graph has no entry node")); }
		if (Inputs)
		{
			for (const TSharedPtr<FJsonValue>& V : *Inputs)
			{
				const FString Err = AddPinFromJson(BP, Entry, false, V->AsObject());
				if (!Err.IsEmpty()) { return FCommonUtils::CreateErrorResponse(Err); }
			}
		}
		FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(BP);
		R->SetStringField(TEXT("dispatcher_name"), DispatcherName);
		R->SetStringField(TEXT("graph_name"), Graph->GetName());
		R->SetStringField(TEXT("entry_node_id"), Entry->NodeGuid.ToString());
		return R;
	}

	if (CommandType == TEXT("create_user_enum"))
	{
		FString Path;
		if (!Params->TryGetStringField(TEXT("asset_path"), Path) || !Path.StartsWith(TEXT("/Game/"))) { return FCommonUtils::CreateErrorResponse(TEXT("'asset_path' must be /Game/Folder/Name")); }
		if (Path.Contains(TEXT("."))) { Path = Path.Left(Path.Find(TEXT("."))); }
		FString AssetName;
		Path.Split(TEXT("/"), nullptr, &AssetName, ESearchCase::IgnoreCase, ESearchDir::FromEnd);
		if (LoadObject<UEnum>(nullptr, *ToObjectPath(Path), nullptr, LOAD_NoWarn | LOAD_Quiet)) { return FCommonUtils::CreateErrorResponse(TEXT("An enum already exists at that path")); }
		UPackage* Package = CreatePackage(*Path);
		UEnum* NewEnum = FEnumEditorUtils::CreateUserDefinedEnum(Package, FName(*AssetName), RF_Public | RF_Standalone | RF_Transactional);
		UUserDefinedEnum* E = Cast<UUserDefinedEnum>(NewEnum);
		if (!E) { return FCommonUtils::CreateErrorResponse(TEXT("Could not create enum")); }
		FAssetRegistryModule::AssetCreated(E);
		Package->MarkPackageDirty();

		TArray<FString> Names;
		const TArray<TSharedPtr<FJsonValue>>* Arr = nullptr;
		if (Params->TryGetArrayField(TEXT("entries"), Arr) && Arr)
		{
			for (const TSharedPtr<FJsonValue>& V : *Arr) { FString S; if (V->TryGetString(S)) { Names.Add(S); } }
		}
		for (int32 i = 0; i < Names.Num(); ++i)
		{
			if (i < E->NumEnums() - 1) { FEnumEditorUtils::SetEnumeratorDisplayName(E, i, FText::FromString(Names[i])); }
			else { AppendEntry(E, Names[i]); }
		}
		R->SetStringField(TEXT("asset_path"), Path);
		R->SetField(TEXT("entries"), EnumEntries(E));
		return R;
	}

	if (CommandType == TEXT("add_enum_entry"))
	{
		FString Path, Display;
		if (!Params->TryGetStringField(TEXT("asset_path"), Path)) { return FCommonUtils::CreateErrorResponse(TEXT("Missing 'asset_path'")); }
		Params->TryGetStringField(TEXT("display_name"), Display);
		UUserDefinedEnum* E = LoadObject<UUserDefinedEnum>(nullptr, *ToObjectPath(Path));
		if (!E) { return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("User-defined enum not found: %s"), *Path)); }
		const int32 Before = E->NumEnums() - 1;
		const int32 Index = AppendEntry(E, Display);
		if (Index != Before) { return FCommonUtils::CreateErrorResponse(TEXT("Entry was not appended as expected")); }
		E->MarkPackageDirty();
		R->SetNumberField(TEXT("new_index"), Index);
		R->SetField(TEXT("entries"), EnumEntries(E));
		return R;
	}

	return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("Unknown command: %s"), *CommandType));
}
