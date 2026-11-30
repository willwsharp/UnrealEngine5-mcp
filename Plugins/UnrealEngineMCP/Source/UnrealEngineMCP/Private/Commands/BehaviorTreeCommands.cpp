#include "Commands/BehaviorTreeCommands.h"
#include "Commands/CommonUtils.h"
#include "Commands/PropertyWriter.h"

#include "AIGraphNode.h"
#include "AIGraphTypes.h"
#include "BehaviorTree/BTCompositeNode.h"
#include "BehaviorTree/BTDecorator.h"
#include "BehaviorTree/BTService.h"
#include "BehaviorTree/BTTaskNode.h"
#include "BehaviorTree/Composites/BTComposite_SimpleParallel.h"
#include "BehaviorTree/BehaviorTree.h"
#include "BehaviorTreeGraph.h"
#include "BehaviorTreeGraphNode.h"
#include "BehaviorTreeGraphNode_Composite.h"
#include "BehaviorTreeGraphNode_Decorator.h"
#include "BehaviorTreeGraphNode_Root.h"
#include "BehaviorTreeGraphNode_Service.h"
#include "BehaviorTreeGraphNode_SimpleParallel.h"
#include "BehaviorTreeGraphNode_Task.h"
#include "EdGraph/EdGraphSchema.h"
#include "EdGraphSchema_BehaviorTree.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Misc/PackageName.h"
#include "ScopedTransaction.h"
#include "UObject/UnrealType.h"
#include "UObject/UObjectGlobals.h"

namespace
{
	// A tree that has never been opened in the editor has no editor graph yet. bCreateGraph builds it the way the
	// behavior tree editor does when it first opens the asset (a graph with its root node).
	UBehaviorTree* LoadTree(const TSharedPtr<FJsonObject>& Params, UBehaviorTreeGraph*& OutGraph, FString& OutError, bool bCreateGraph = false)
	{
		FString Path;
		if (!Params->TryGetStringField(TEXT("asset_path"), Path)) { OutError = TEXT("Missing 'asset_path' parameter"); return nullptr; }
		if (!Path.StartsWith(TEXT("/Game/"))) { OutError = TEXT("Only /Game assets can be edited"); return nullptr; }
		if (!Path.Contains(TEXT("."))) { Path += TEXT(".") + FPackageName::GetShortName(Path); }
		UBehaviorTree* Tree = Cast<UBehaviorTree>(StaticLoadObject(UBehaviorTree::StaticClass(), nullptr, *Path));
		if (!Tree) { OutError = FString::Printf(TEXT("BehaviorTree not found: %s"), *Path); return nullptr; }
		OutGraph = Cast<UBehaviorTreeGraph>(Tree->BTGraph);
		if (!OutGraph && bCreateGraph)
		{
			Tree->Modify();
			Tree->BTGraph = FBlueprintEditorUtils::CreateNewGraph(Tree, TEXT("Behavior Tree"), UBehaviorTreeGraph::StaticClass(), UEdGraphSchema_BehaviorTree::StaticClass());
			Tree->BTGraph->GetSchema()->CreateDefaultNodesForGraph(*Tree->BTGraph);
			OutGraph = Cast<UBehaviorTreeGraph>(Tree->BTGraph);
			if (OutGraph) { OutGraph->OnCreated(); }
		}
		if (!OutGraph) { OutError = TEXT("The tree has no editor graph yet (adding a node creates it)"); return nullptr; }
		return Tree;
	}

	UBehaviorTreeGraphNode* FindNode(UBehaviorTreeGraph* Graph, const FString& NodeId)
	{
		FGuid Guid;
		if (!FGuid::Parse(NodeId, Guid)) { return nullptr; }
		for (UEdGraphNode* N : Graph->Nodes)
		{
			if (UBehaviorTreeGraphNode* BT = Cast<UBehaviorTreeGraphNode>(N))
			{
				if (BT->NodeGuid == Guid) { return BT; }
				for (int32 Pass = 0; Pass < 2; ++Pass)
				{
					for (UBehaviorTreeGraphNode* Sub : (Pass == 0 ? BT->Decorators : BT->Services))
					{
						if (Sub && Sub->NodeGuid == Guid) { return Sub; }
					}
				}
			}
		}
		return nullptr;
	}

	UClass* ResolveNodeClass(const FString& Name)
	{
		UClass* Class = nullptr;
		if (Name.StartsWith(TEXT("/"))) { Class = LoadClass<UObject>(nullptr, *Name); }
		else { Class = FindFirstObject<UClass>(*Name, EFindFirstObjectOptions::NativeFirst); }
		return Class;
	}

	// Children are ordered by the nodes' X position; give a parent's children evenly spaced positions in the wanted order.
	void LayoutChildren(UBehaviorTreeGraphNode* Parent, TArray<UBehaviorTreeGraphNode*>& Ordered)
	{
		for (int32 i = 0; i < Ordered.Num(); ++i)
		{
			Ordered[i]->NodePosX = Parent->NodePosX + i * 350;
			Ordered[i]->NodePosY = Parent->NodePosY + 200;
		}
	}

	TArray<UBehaviorTreeGraphNode*> SortedChildren(UBehaviorTreeGraphNode* Parent)
	{
		TArray<UBehaviorTreeGraphNode*> Children;
		if (UEdGraphPin* Out = Parent->GetOutputPin())
		{
			for (UEdGraphPin* Linked : Out->LinkedTo)
			{
				if (Linked && Linked->GetOwningNode()) { if (UBehaviorTreeGraphNode* C = Cast<UBehaviorTreeGraphNode>(Linked->GetOwningNode())) { Children.Add(C); } }
			}
		}
		Children.Sort([](const UBehaviorTreeGraphNode& A, const UBehaviorTreeGraphNode& B) { return A.NodePosX < B.NodePosX; });
		return Children;
	}
}

TSharedPtr<FJsonObject> FBehaviorTreeCommands::HandleCommand(const FString& CommandType, const TSharedPtr<FJsonObject>& Params)
{
	if (CommandType == TEXT("set_bt_node_property")) return HandleSetNodeProperty(Params);
	if (CommandType == TEXT("add_bt_node")) return HandleAddNode(Params);
	if (CommandType == TEXT("remove_bt_node")) return HandleRemoveNode(Params);
	return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("Unknown behavior tree command: %s"), *CommandType));
}

TSharedPtr<FJsonObject> FBehaviorTreeCommands::HandleSetNodeProperty(const TSharedPtr<FJsonObject>& Params)
{
	FString Error, NodeId, PropertyPath;
	UBehaviorTreeGraph* Graph = nullptr;
	UBehaviorTree* Tree = LoadTree(Params, Graph, Error);
	if (!Tree) { return FCommonUtils::CreateErrorResponse(Error); }
	if (!Params->TryGetStringField(TEXT("node_id"), NodeId)) { return FCommonUtils::CreateErrorResponse(TEXT("Missing 'node_id' parameter (from get_behavior_tree_graph)")); }
	if (!Params->TryGetStringField(TEXT("property_name"), PropertyPath)) { return FCommonUtils::CreateErrorResponse(TEXT("Missing 'property_name' parameter")); }
	if (!Params->HasField(TEXT("value"))) { return FCommonUtils::CreateErrorResponse(TEXT("Missing 'value' parameter")); }

	UBehaviorTreeGraphNode* Node = FindNode(Graph, NodeId);
	if (!Node) { return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("Node not found: %s"), *NodeId)); }
	UObject* Instance = Node->NodeInstance;
	if (!Instance) { return FCommonUtils::CreateErrorResponse(TEXT("The node has no instance (the root has nothing to edit)")); }

	// Walk a dotted path through struct fields
	TArray<FString> Tokens;
	PropertyPath.ParseIntoArray(Tokens, TEXT("."), true);
	const UStruct* CurrentStruct = Instance->GetClass();
	void* CurrentData = Instance;
	FProperty* Prop = nullptr;
	void* Addr = nullptr;
	for (int32 t = 0; t < Tokens.Num(); ++t)
	{
		Prop = CurrentStruct->FindPropertyByName(FName(*Tokens[t]));
		if (!Prop) { return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("%s has no property '%s'"), *CurrentStruct->GetName(), *Tokens[t])); }
		Addr = Prop->ContainerPtrToValuePtr<void>(CurrentData);
		if (t < Tokens.Num() - 1)
		{
			FStructProperty* StructProp = CastField<FStructProperty>(Prop);
			if (!StructProp) { return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("'%s' is not a struct, so the path cannot continue"), *Tokens[t])); }
			CurrentStruct = StructProp->Struct;
			CurrentData = Addr;
		}
	}
	if (!Prop) { return FCommonUtils::CreateErrorResponse(TEXT("Empty property name")); }

	const FString Old = FPropertyWriter::Export(Prop, Addr, Instance);
	const FScopedTransaction Transaction(FText::FromString(TEXT("MCP set behavior tree node property")));
	Tree->Modify();
	Instance->Modify();
	FString SetError;
	if (!FPropertyWriter::SetFromJson(Prop, Addr, Instance, Params->Values.FindRef(TEXT("value")), SetError)) { return FCommonUtils::CreateErrorResponse(SetError); }
	Graph->UpdateAsset();
	Tree->MarkPackageDirty();

	TSharedPtr<FJsonObject> R = MakeShared<FJsonObject>();
	R->SetBoolField(TEXT("success"), true);
	R->SetStringField(TEXT("node_id"), NodeId);
	R->SetStringField(TEXT("class"), Instance->GetClass()->GetName());
	R->SetStringField(TEXT("property"), PropertyPath);
	R->SetStringField(TEXT("old_value"), Old);
	R->SetStringField(TEXT("new_value"), FPropertyWriter::Export(Prop, Addr, Instance));
	return R;
}

TSharedPtr<FJsonObject> FBehaviorTreeCommands::HandleAddNode(const TSharedPtr<FJsonObject>& Params)
{
	FString Error, ClassName, ParentId;
	UBehaviorTreeGraph* Graph = nullptr;
	UBehaviorTree* Tree = LoadTree(Params, Graph, Error, /*bCreateGraph*/ true);
	if (!Tree) { return FCommonUtils::CreateErrorResponse(Error); }
	if (!Params->TryGetStringField(TEXT("node_class"), ClassName)) { return FCommonUtils::CreateErrorResponse(TEXT("Missing 'node_class' parameter (e.g. BTComposite_Sequence, BTTask_Wait, BTDecorator_Loop, or a /Game/... Blueprint class path ending _C)")); }
	Params->TryGetStringField(TEXT("parent_id"), ParentId);
	double IndexD = -1;
	Params->TryGetNumberField(TEXT("index"), IndexD);
	const int32 Index = static_cast<int32>(IndexD);

	UClass* NodeClass = ResolveNodeClass(ClassName);
	if (!NodeClass || !NodeClass->IsChildOf(UBTNode::StaticClass()) || NodeClass->HasAnyClassFlags(CLASS_Abstract))
	{
		return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("Not a usable behavior tree node class: %s"), *ClassName));
	}
	const bool bIsComposite = NodeClass->IsChildOf(UBTCompositeNode::StaticClass());
	const bool bIsTask = NodeClass->IsChildOf(UBTTaskNode::StaticClass());
	const bool bIsDecorator = NodeClass->IsChildOf(UBTDecorator::StaticClass());
	const bool bIsService = NodeClass->IsChildOf(UBTService::StaticClass());
	if (!bIsComposite && !bIsTask && !bIsDecorator && !bIsService) { return FCommonUtils::CreateErrorResponse(TEXT("The class is not a composite, task, decorator or service")); }

	// Where it goes
	UBehaviorTreeGraphNode* Parent = nullptr;
	if (ParentId.IsEmpty())
	{
		if (bIsDecorator || bIsService) { return FCommonUtils::CreateErrorResponse(TEXT("'parent_id' is required: a decorator or service attaches to a node")); }
		for (UEdGraphNode* N : Graph->Nodes) { if (UBehaviorTreeGraphNode_Root* Root = Cast<UBehaviorTreeGraphNode_Root>(N)) { Parent = Root; break; } }
		if (!Parent) { return FCommonUtils::CreateErrorResponse(TEXT("The tree has no root node")); }
		if (SortedChildren(Parent).Num() > 0) { return FCommonUtils::CreateErrorResponse(TEXT("'parent_id' is required: the root already has a child")); }
	}
	else
	{
		Parent = FindNode(Graph, ParentId);
		if (!Parent) { return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("Parent node not found: %s"), *ParentId)); }
	}

	const FScopedTransaction Transaction(FText::FromString(TEXT("MCP add behavior tree node")));
	Graph->Modify();
	Tree->Modify();
	Parent->Modify();

	UBehaviorTreeGraphNode* NewNode = nullptr;
	if (bIsDecorator || bIsService)
	{
		if (Cast<UBehaviorTreeGraphNode_Root>(Parent) && bIsService) { return FCommonUtils::CreateErrorResponse(TEXT("Services cannot be added to the root")); }
		UBehaviorTreeGraphNode* Sub = bIsDecorator
			? static_cast<UBehaviorTreeGraphNode*>(NewObject<UBehaviorTreeGraphNode_Decorator>(Graph, NAME_None, RF_Transactional))
			: static_cast<UBehaviorTreeGraphNode*>(NewObject<UBehaviorTreeGraphNode_Service>(Graph, NAME_None, RF_Transactional));
		Sub->ClassData = FGraphNodeClassData(NodeClass, FString());
		Parent->AddSubNode(Sub, Graph);
		NewNode = Sub;
	}
	else
	{
		if (Parent->GetOutputPin() == nullptr) { return FCommonUtils::CreateErrorResponse(TEXT("That node cannot have children (it is a task)")); }
		UBehaviorTreeGraphNode* Node = nullptr;
		if (bIsComposite)
		{
			Node = NodeClass->IsChildOf(UBTComposite_SimpleParallel::StaticClass())
				? static_cast<UBehaviorTreeGraphNode*>(NewObject<UBehaviorTreeGraphNode_SimpleParallel>(Graph, NAME_None, RF_Transactional))
				: static_cast<UBehaviorTreeGraphNode*>(NewObject<UBehaviorTreeGraphNode_Composite>(Graph, NAME_None, RF_Transactional));
		}
		else
		{
			Node = NewObject<UBehaviorTreeGraphNode_Task>(Graph, NAME_None, RF_Transactional);
		}
		Node->ClassData = FGraphNodeClassData(NodeClass, FString());
		Node->CreateNewGuid();
		Node->PostPlacedNewNode();
		Node->AllocateDefaultPins();
		Graph->AddNode(Node, false, false);

		TArray<UBehaviorTreeGraphNode*> Ordered = SortedChildren(Parent);
		if (!Graph->GetSchema()->TryCreateConnection(Parent->GetOutputPin(), Node->GetInputPin()))
		{
			Graph->RemoveNode(Node);
			return FCommonUtils::CreateErrorResponse(TEXT("The graph refused the connection (that parent cannot take this child)"));
		}
		const int32 At = (Index >= 0 && Index <= Ordered.Num()) ? Index : Ordered.Num();
		Ordered.Insert(Node, At);
		LayoutChildren(Parent, Ordered);
		NewNode = Node;
	}

	Graph->UpdateAsset();
	Tree->MarkPackageDirty();

	TSharedPtr<FJsonObject> R = MakeShared<FJsonObject>();
	R->SetBoolField(TEXT("success"), true);
	R->SetStringField(TEXT("node_id"), NewNode->NodeGuid.ToString(EGuidFormats::Digits));
	R->SetStringField(TEXT("class"), NodeClass->GetName());
	R->SetStringField(TEXT("parent_id"), Parent->NodeGuid.ToString(EGuidFormats::Digits));
	return R;
}

TSharedPtr<FJsonObject> FBehaviorTreeCommands::HandleRemoveNode(const TSharedPtr<FJsonObject>& Params)
{
	FString Error, NodeId;
	UBehaviorTreeGraph* Graph = nullptr;
	UBehaviorTree* Tree = LoadTree(Params, Graph, Error);
	if (!Tree) { return FCommonUtils::CreateErrorResponse(Error); }
	if (!Params->TryGetStringField(TEXT("node_id"), NodeId)) { return FCommonUtils::CreateErrorResponse(TEXT("Missing 'node_id' parameter")); }

	UBehaviorTreeGraphNode* Node = FindNode(Graph, NodeId);
	if (!Node) { return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("Node not found: %s"), *NodeId)); }
	if (Cast<UBehaviorTreeGraphNode_Root>(Node)) { return FCommonUtils::CreateErrorResponse(TEXT("Refusing to remove the root node")); }
	const FString ClassName = Node->NodeInstance ? Node->NodeInstance->GetClass()->GetName() : FString();

	const FScopedTransaction Transaction(FText::FromString(TEXT("MCP remove behavior tree node")));
	Graph->Modify();
	Tree->Modify();
	if (Node->ParentNode)
	{
		// a decorator or service on another node
		UAIGraphNode* Owner = Node->ParentNode;
		Owner->Modify();
		Owner->RemoveSubNode(Node);
		Node->DestroyNode();
	}
	else
	{
		if (SortedChildren(Node).Num() > 0) { return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("%s still has children; remove them first"), *ClassName)); }
		Node->Modify();
		Node->BreakAllNodeLinks();
		Node->DestroyNode();
	}
	Graph->UpdateAsset();
	Tree->MarkPackageDirty();

	TSharedPtr<FJsonObject> R = MakeShared<FJsonObject>();
	R->SetBoolField(TEXT("success"), true);
	R->SetStringField(TEXT("removed"), NodeId);
	R->SetStringField(TEXT("class"), ClassName);
	return R;
}
