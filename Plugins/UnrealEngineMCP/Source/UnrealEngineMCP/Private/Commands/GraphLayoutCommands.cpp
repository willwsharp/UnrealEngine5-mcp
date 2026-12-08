// Graph measurement and auto-layout for Blueprint graphs.
//
// measure_graph_nodes: builds an offscreen SGraphPanel for the graph so every node gets its real
// editor widget, runs a Slate prepass and reads each node's size and pin positions. Works in a
// headless (-NullRHI) editor; results match the windowed editor.
//
// arrange_graph: lays nodes out left to right using those sizes.
//  - Exec chains: each event/entry starts a band. A node's first exec output continues on the same
//    row, with the next node's exec input pin aligned to the output pin. Other outputs start new rows
//    below everything placed so far in that subtree (tree packing, so subtrees never overlap).
//  - Pure nodes: placed as a tree to the left of the node they feed, in pin order, each aligned to
//    the input pin it feeds when there is room. A pure node feeding several nodes goes with the first.
//  - Comment boxes are never moved. With node_ids, only those nodes (and pure nodes that feed only
//    them) move, and the block is pushed down until it clears every other node.

#include "Commands/BlueprintCommands.h"
#include "Commands/CommonUtils.h"
#include "Dom/JsonObject.h"
#include "Engine/Blueprint.h"
#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphNode.h"
#include "EdGraph/EdGraphPin.h"
#include "EdGraphNode_Comment.h"
#include "EdGraphSchema_K2.h"
#include "ScopedTransaction.h"
#include "SGraphPanel.h"
#include "SGraphNode.h"
#include "SGraphPin.h"
#include "Layout/ArrangedWidget.h"
#include "Layout/ArrangedChildren.h"

#define LOCTEXT_NAMESPACE "UnrealEngineMCPGraphLayout"

namespace GraphLayout
{
	struct FNodeMetrics
	{
		FVector2D Size = FVector2D(200.0, 100.0);
		TMap<const UEdGraphPin*, double> PinCenterY; // relative to node top
		bool bMeasured = false;
	};

	using FMetricsMap = TMap<const UEdGraphNode*, FNodeMetrics>;

	void FindWidgetGeometries(const TSharedRef<const SWidget>& Widget, const FGeometry& Geometry,
		const TSet<TSharedRef<SWidget>>& ToFind, TMap<TSharedRef<SWidget>, FArrangedWidget>& Out)
	{
		FArrangedChildren Children(EVisibility::Visible);
		Widget->ArrangeChildren(Geometry, Children);
		for (int32 i = 0; i < Children.Num() && Out.Num() < ToFind.Num(); ++i)
		{
			const FArrangedWidget& Child = Children[i];
			if (ToFind.Contains(Child.Widget))
			{
				Out.Add(Child.Widget, Child);
			}
			FindWidgetGeometries(Child.Widget, Child.Geometry, ToFind, Out);
		}
	}

	// Orphaned pins (shown red after a signature change) are still drawn and wired, so they count.
	bool IsVisiblePin(const UEdGraphPin* Pin)
	{
		return Pin && !Pin->bHidden;
	}

	bool IsExecPin(const UEdGraphPin* Pin)
	{
		return Pin && Pin->PinType.PinCategory == UEdGraphSchema_K2::PC_Exec;
	}

	bool IsComment(const UEdGraphNode* Node)
	{
		return Node && Node->IsA<UEdGraphNode_Comment>();
	}

	bool HasExecPins(const UEdGraphNode* Node)
	{
		for (const UEdGraphPin* Pin : Node->Pins)
		{
			if (IsVisiblePin(Pin) && IsExecPin(Pin))
			{
				return true;
			}
		}
		return false;
	}

	// Rough size when no widget is available: title width plus one row per pin.
	FNodeMetrics EstimateMetrics(const UEdGraphNode* Node)
	{
		FNodeMetrics M;
		const FString Title = Node->GetNodeTitle(ENodeTitleType::FullTitle).ToString();
		int32 Inputs = 0, Outputs = 0;
		int32 LongestIn = 0, LongestOut = 0;
		for (const UEdGraphPin* Pin : Node->Pins)
		{
			if (!IsVisiblePin(Pin))
			{
				continue;
			}
			const double RowY = 40.0 + 26.0 * (Pin->Direction == EGPD_Input ? Inputs : Outputs) + 13.0;
			M.PinCenterY.Add(Pin, RowY);
			if (Pin->Direction == EGPD_Input) { ++Inputs; LongestIn = FMath::Max(LongestIn, Pin->GetDisplayName().ToString().Len()); }
			else { ++Outputs; LongestOut = FMath::Max(LongestOut, Pin->GetDisplayName().ToString().Len()); }
		}
		M.Size.X = FMath::Max(120.0, FMath::Max(7.5 * Title.Len() + 60.0, 7.5 * (LongestIn + LongestOut) + 80.0));
		M.Size.Y = 40.0 + 26.0 * FMath::Max(1, FMath::Max(Inputs, Outputs)) + 8.0;
		return M;
	}

	// Measures every node of the graph. Nodes whose widget cannot be built get an estimate.
	void MeasureGraph(UEdGraph* Graph, FMetricsMap& Out, int32& OutMeasured, int32& OutEstimated)
	{
		OutMeasured = 0;
		OutEstimated = 0;
		TSharedPtr<SGraphPanel> Panel;
		if (FSlateApplication::IsInitialized())
		{
			Panel = SNew(SGraphPanel)
				.GraphObj(Graph)
				.IsEditable(false)
				.ShowGraphStateOverlay(false);
			Panel->Update();
		}

		for (UEdGraphNode* Node : Graph->Nodes)
		{
			if (!Node)
			{
				continue;
			}
			TSharedPtr<SGraphNode> Widget = Panel.IsValid() ? Panel->GetNodeWidgetFromGuid(Node->NodeGuid) : nullptr;
			if (!Widget.IsValid())
			{
				FNodeMetrics M = EstimateMetrics(Node);
				if (IsComment(Node))
				{
					M.Size = FVector2D(Node->NodeWidth, Node->NodeHeight);
				}
				Out.Add(Node, M);
				++OutEstimated;
				continue;
			}

			Widget->SlatePrepass(1.0f);
			FNodeMetrics M;
			M.Size = Widget->GetDesiredSize();
			if (IsComment(Node))
			{
				M.Size = FVector2D(Node->NodeWidth, Node->NodeHeight);
			}
			M.bMeasured = true;

			TArray<TSharedRef<SWidget>> PinWidgets;
			Widget->GetPins(PinWidgets);
			TSet<TSharedRef<SWidget>> PinSet(PinWidgets);
			TMap<TSharedRef<SWidget>, FArrangedWidget> Arranged;
			const FGeometry Root = FGeometry::MakeRoot(M.Size, FSlateLayoutTransform());
			FindWidgetGeometries(Widget.ToSharedRef(), Root, PinSet, Arranged);
			for (const TSharedRef<SWidget>& PinWidget : PinWidgets)
			{
				const FArrangedWidget* Found = Arranged.Find(PinWidget);
				UEdGraphPin* PinObj = StaticCastSharedRef<SGraphPin>(PinWidget)->GetPinObj();
				if (Found && PinObj)
				{
					const double Top = Found->Geometry.AbsolutePosition.Y - Root.AbsolutePosition.Y;
					M.PinCenterY.Add(PinObj, Top + Found->Geometry.GetLocalSize().Y * 0.5);
				}
			}
			Out.Add(Node, M);
			++OutMeasured;
		}
	}

	void MeasureNodeSizes(UEdGraph* Graph, TMap<const UEdGraphNode*, FVector2D>& OutSizes)
	{
		FMetricsMap Metrics;
		int32 Measured = 0, Estimated = 0;
		MeasureGraph(Graph, Metrics, Measured, Estimated);
		for (const TPair<const UEdGraphNode*, FNodeMetrics>& Pair : Metrics)
		{
			OutSizes.Add(Pair.Key, Pair.Value.Size);
		}
	}

	struct FRect
	{
		double L, T, R, B;
		bool Intersects(const FRect& O, double Pad = 0.0) const
		{
			return L < O.R + Pad && O.L < R + Pad && T < O.B + Pad && O.T < B + Pad;
		}
	};

	struct FPureTree
	{
		UEdGraphNode* Node = nullptr;
		const UEdGraphPin* OutPin = nullptr;      // pin on Node
		const UEdGraphPin* ConsumerPin = nullptr; // pin on the node it feeds
		TArray<FPureTree> Children;
		double Width = 0.0;                       // Node plus everything to its left
	};

	class FLayout
	{
	public:
		FLayout(const FMetricsMap& InMetrics, const TSet<UEdGraphNode*>& InMovable, double Spacing)
			: Metrics(InMetrics), Movable(InMovable)
		{
			HGap = 80.0 * Spacing;      // between exec columns
			PureGap = 48.0 * Spacing;   // between a pure node and what it feeds
			VGap = 32.0 * Spacing;      // between stacked rows / pure nodes
			BandGap = 128.0 * Spacing;  // between event chains
		}

		TMap<UEdGraphNode*, FVector2D> Positions;
		double HGap, PureGap, VGap, BandGap;
		TSet<const UEdGraphNode*> Commented;   // nodes inside a comment box
		double CommentRowExtra = 96.0;         // comment bottom padding + title bar
		double WireClearance = 16.0;           // gap between an exec wire and a pure node below it

		const FNodeMetrics& M(const UEdGraphNode* Node) const
		{
			static const FNodeMetrics Default;
			const FNodeMetrics* Found = Metrics.Find(Node);
			return Found ? *Found : Default;
		}

		double PinY(const UEdGraphNode* Node, const UEdGraphPin* Pin) const
		{
			const FNodeMetrics& Met = M(Node);
			const double* Y = Met.PinCenterY.Find(Pin);
			return Y ? *Y : Met.Size.Y * 0.5;
		}

		bool CanPlace(UEdGraphNode* Node) const
		{
			return Node && Movable.Contains(Node) && !Claimed.Contains(Node) && !IsComment(Node);
		}

		// Claims the pure nodes that feed Consumer (recursively) and returns them as trees.
		TArray<FPureTree> BuildPureForest(UEdGraphNode* Consumer)
		{
			TArray<FPureTree> Forest;
			for (UEdGraphPin* Pin : Consumer->Pins)
			{
				if (!IsVisiblePin(Pin) || Pin->Direction != EGPD_Input || IsExecPin(Pin))
				{
					continue;
				}
				for (UEdGraphPin* Linked : Pin->LinkedTo)
				{
					UEdGraphNode* Source = Linked ? Linked->GetOwningNode() : nullptr;
					if (!CanPlace(Source) || HasExecPins(Source))
					{
						continue;
					}
					Claimed.Add(Source);
					FPureTree Tree;
					Tree.Node = Source;
					Tree.OutPin = Linked;
					Tree.ConsumerPin = Pin;
					Tree.Children = BuildPureForest(Source);
					const double ChildWidth = ForestWidth(Tree.Children);
					Tree.Width = M(Source).Size.X + (ChildWidth > 0.0 ? PureGap + ChildWidth : 0.0);
					Forest.Add(MoveTemp(Tree));
				}
			}
			return Forest;
		}

		static double ForestWidth(const TArray<FPureTree>& Forest)
		{
			double W = 0.0;
			for (const FPureTree& T : Forest)
			{
				W = FMath::Max(W, T.Width);
			}
			return W;
		}

		// Exec input pin of a node, if it has one (the wire coming into it runs at this pin's height).
		const UEdGraphPin* ExecInput(const UEdGraphNode* Node) const
		{
			for (const UEdGraphPin* Pin : Node->Pins)
			{
				if (IsVisiblePin(Pin) && Pin->Direction == EGPD_Input && IsExecPin(Pin)) return Pin;
			}
			return nullptr;
		}

		// Places a forest to the left of a consumer at (CX, CY). Floor keeps the forest below the exec
		// wire that runs into the exec node at the root of the forest. Returns the lowest bottom edge.
		double PlaceForest(const TArray<FPureTree>& Forest, const UEdGraphNode* Consumer, double CX, double CY, double Floor = -1.0e9)
		{
			if (Floor <= -1.0e9)
			{
				if (const UEdGraphPin* In = ExecInput(Consumer))
				{
					Floor = CY + PinY(Consumer, In) + WireClearance;
				}
			}
			const double Right = CX - PureGap;
			double Cursor = FMath::Max(CY, Floor);
			double Bottom = CY;
			for (const FPureTree& T : Forest)
			{
				const FNodeMetrics& Met = M(T.Node);
				const double Desired = CY + PinY(Consumer, T.ConsumerPin) - PinY(T.Node, T.OutPin);
				const double Y = FMath::Max(Cursor, Desired);
				const double X = Right - Met.Size.X;
				Positions.Add(T.Node, FVector2D(X, Y));
				const double ChildBottom = PlaceForest(T.Children, T.Node, X, Y, Floor);
				const double TreeBottom = FMath::Max(Y + Met.Size.Y, ChildBottom);
				Cursor = TreeBottom + VGap;
				Bottom = FMath::Max(Bottom, TreeBottom);
			}
			return Bottom;
		}

		// Walks the chain of first exec outputs that would stay on Start's row and returns the lowest
		// top edge of those nodes relative to Start's top, when every exec pin pair is aligned.
		double SpineMinOffset(UEdGraphNode* Start) const
		{
			double Offset = 0.0, MinOffset = 0.0;
			TSet<UEdGraphNode*> Seen;
			UEdGraphNode* Node = Start;
			for (int32 Step = 0; Step < 256 && Node; ++Step)
			{
				Seen.Add(Node);
				UEdGraphNode* Next = nullptr;
				for (UEdGraphPin* Out : Node->Pins)
				{
					if (!IsVisiblePin(Out) || Out->Direction != EGPD_Output || !IsExecPin(Out)) continue;
					for (UEdGraphPin* Linked : Out->LinkedTo)
					{
						UEdGraphNode* Candidate = Linked ? Linked->GetOwningNode() : nullptr;
						if (Candidate && Candidate != Start && !Seen.Contains(Candidate) && CanPlace(Candidate))
						{
							Offset += PinY(Node, Out) - PinY(Candidate, Linked);
							MinOffset = FMath::Min(MinOffset, Offset);
							Next = Candidate;
						}
						break; // only the first link of the first output stays on the row
					}
					break;
				}
				Node = Next;
			}
			return MinOffset;
		}

		// Places an exec node and everything after it. Left is where its pure inputs may start.
		// Returns the lowest bottom edge of the subtree.
		double PlaceExec(UEdGraphNode* Node, double Left, double DesiredY, double MinY)
		{
			if (!CanPlace(Node))
			{
				return MinY;
			}
			Claimed.Add(Node);

			TArray<FPureTree> Forest = BuildPureForest(Node);
			const double FW = ForestWidth(Forest);
			const FNodeMetrics& Met = M(Node);
			const double X = Left + (FW > 0.0 ? FW + PureGap : 0.0);
			// Lower the node enough that every node along its first-output chain can keep its exec
			// pin aligned without going above MinY (otherwise a later node gets clamped and the wire bends).
			const double Y = FMath::Max(DesiredY, MinY - FMath::Min(0.0, SpineMinOffset(Node)));
			Positions.Add(Node, FVector2D(X, Y));

			double Bottom = FMath::Max(Y + Met.Size.Y, PlaceForest(Forest, Node, X, Y));
			// Children sit to the right of this node, so later rows only need to clear earlier rows,
			// not this node itself (a tall Sequence would otherwise push every row far down).
			double ChildrenBottom = Y;

			bool bFirst = true;
			const UEdGraphNode* PrevChild = nullptr;
			for (UEdGraphPin* Out : Node->Pins)
			{
				if (!IsVisiblePin(Out) || Out->Direction != EGPD_Output || !IsExecPin(Out))
				{
					continue;
				}
				for (UEdGraphPin* Linked : Out->LinkedTo)
				{
					UEdGraphNode* Next = Linked ? Linked->GetOwningNode() : nullptr;
					if (!CanPlace(Next))
					{
						continue;
					}
					// A new row next to a commented row needs room for the comment's padding and title.
					const bool bNearComment = Commented.Contains(Next) || (PrevChild && Commented.Contains(PrevChild));
					const double ChildMin = bFirst ? MinY : ChildrenBottom + VGap + (bNearComment ? CommentRowExtra : 0.0);
					PrevChild = Next;
					const double Desired = Y + PinY(Node, Out) - PinY(Next, Linked);
					const double ChildBottom = PlaceExec(Next, X + Met.Size.X + HGap, Desired, ChildMin);
					ChildrenBottom = FMath::Max(ChildrenBottom, ChildBottom);
					Bottom = FMath::Max(Bottom, ChildBottom);
					bFirst = false;
				}
			}
			return Bottom;
		}

		// Places nodes nothing else placed: one row, left to right.
		double PlaceLeftovers(const TArray<UEdGraphNode*>& Nodes, double Left, double Top)
		{
			double X = Left;
			double Bottom = Top;
			for (UEdGraphNode* Node : Nodes)
			{
				if (!CanPlace(Node))
				{
					continue;
				}
				Claimed.Add(Node);
				TArray<FPureTree> Forest = BuildPureForest(Node);
				const double FW = ForestWidth(Forest);
				const double NX = X + (FW > 0.0 ? FW + PureGap : 0.0);
				Positions.Add(Node, FVector2D(NX, Top));
				Bottom = FMath::Max(Bottom, FMath::Max(Top + M(Node).Size.Y, PlaceForest(Forest, Node, NX, Top)));
				X = NX + M(Node).Size.X + HGap;
			}
			return Bottom;
		}

	private:
		const FMetricsMap& Metrics;
		const TSet<UEdGraphNode*>& Movable;
		TSet<UEdGraphNode*> Claimed;
	};

	FRect RectAt(const FNodeMetrics& Met, double X, double Y)
	{
		return FRect{ X, Y, X + Met.Size.X, Y + Met.Size.Y };
	}

	TSharedPtr<FJsonObject> NodeJson(const UEdGraphNode* Node)
	{
		TSharedPtr<FJsonObject> Obj = MakeShared<FJsonObject>();
		Obj->SetStringField(TEXT("node_id"), Node->NodeGuid.ToString());
		Obj->SetStringField(TEXT("node_title"), Node->GetNodeTitle(ENodeTitleType::ListView).ToString());
		return Obj;
	}

	bool ResolveGraph(const TSharedPtr<FJsonObject>& Params, UBlueprint*& OutBlueprint, UEdGraph*& OutGraph, FString& OutError)
	{
		FString BlueprintName;
		if (!Params->TryGetStringField(TEXT("blueprint_name"), BlueprintName))
		{
			OutError = TEXT("Missing 'blueprint_name' parameter");
			return false;
		}
		FString BlueprintPath = TEXT("/Game/Blueprints/");
		Params->TryGetStringField(TEXT("blueprint_path"), BlueprintPath);
		FString GraphName;
		Params->TryGetStringField(TEXT("graph_name"), GraphName);

		OutBlueprint = FCommonUtils::FindBlueprint(BlueprintName, BlueprintPath);
		if (!OutBlueprint)
		{
			OutError = FString::Printf(TEXT("Blueprint not found: %s in path %s"), *BlueprintName, *BlueprintPath);
			return false;
		}
		OutGraph = GraphName.IsEmpty() ? FCommonUtils::FindOrCreateEventGraph(OutBlueprint) : FCommonUtils::FindGraphByName(OutBlueprint, GraphName);
		if (!OutGraph)
		{
			OutError = FString::Printf(TEXT("Graph not found: %s"), *GraphName);
			return false;
		}
		return true;
	}

	// Pairs of non-comment nodes whose rectangles overlap, using Override positions where given.
	// With Only set, a pair is reported only if at least one of its nodes is in Only.
	TArray<TSharedPtr<FJsonValue>> FindOverlaps(UEdGraph* Graph, const FMetricsMap& Metrics, const TMap<UEdGraphNode*, FVector2D>& Override,
		const TSet<UEdGraphNode*>* Only = nullptr)
	{
		TArray<TPair<UEdGraphNode*, FRect>> Rects;
		for (UEdGraphNode* Node : Graph->Nodes)
		{
			if (!Node || IsComment(Node))
			{
				continue;
			}
			const FVector2D* P = Override.Find(Node);
			const double X = P ? P->X : Node->NodePosX;
			const double Y = P ? P->Y : Node->NodePosY;
			const FNodeMetrics* Met = Metrics.Find(Node);
			Rects.Add({ Node, RectAt(Met ? *Met : FNodeMetrics(), X, Y) });
		}
		TArray<TSharedPtr<FJsonValue>> Out;
		for (int32 i = 0; i < Rects.Num(); ++i)
		{
			for (int32 j = i + 1; j < Rects.Num(); ++j)
			{
				if (Only && !Only->Contains(Rects[i].Key) && !Only->Contains(Rects[j].Key))
				{
					continue;
				}
				if (Rects[i].Value.Intersects(Rects[j].Value))
				{
					TSharedPtr<FJsonObject> Pair = MakeShared<FJsonObject>();
					Pair->SetObjectField(TEXT("a"), NodeJson(Rects[i].Key));
					Pair->SetObjectField(TEXT("b"), NodeJson(Rects[j].Key));
					Out.Add(MakeShared<FJsonValueObject>(Pair));
				}
			}
		}
		return Out;
	}
}

using namespace GraphLayout;

TSharedPtr<FJsonObject> FBlueprintCommands::HandleMeasureGraphNodes(const TSharedPtr<FJsonObject>& Params)
{
	UBlueprint* Blueprint = nullptr;
	UEdGraph* Graph = nullptr;
	FString Error;
	if (!ResolveGraph(Params, Blueprint, Graph, Error))
	{
		return FCommonUtils::CreateErrorResponse(Error);
	}
	bool bIncludePins = true;
	Params->TryGetBoolField(TEXT("include_pins"), bIncludePins);

	const double StartTime = FPlatformTime::Seconds();
	FMetricsMap Metrics;
	int32 Measured = 0, Estimated = 0;
	MeasureGraph(Graph, Metrics, Measured, Estimated);

	TArray<TSharedPtr<FJsonValue>> NodesJson;
	for (UEdGraphNode* Node : Graph->Nodes)
	{
		const FNodeMetrics* Met = Node ? Metrics.Find(Node) : nullptr;
		if (!Met)
		{
			continue;
		}
		TSharedPtr<FJsonObject> Obj = NodeJson(Node);
		Obj->SetStringField(TEXT("node_class"), Node->GetClass()->GetName());
		Obj->SetNumberField(TEXT("pos_x"), Node->NodePosX);
		Obj->SetNumberField(TEXT("pos_y"), Node->NodePosY);
		Obj->SetNumberField(TEXT("width"), Met->Size.X);
		Obj->SetNumberField(TEXT("height"), Met->Size.Y);
		Obj->SetBoolField(TEXT("measured"), Met->bMeasured);
		if (bIncludePins)
		{
			TArray<TSharedPtr<FJsonValue>> PinsJson;
			for (const UEdGraphPin* Pin : Node->Pins)
			{
				const double* Y = Met->PinCenterY.Find(Pin);
				if (!Y)
				{
					continue; // hidden or not drawn
				}
				TSharedPtr<FJsonObject> PinObj = MakeShared<FJsonObject>();
				PinObj->SetStringField(TEXT("name"), Pin->PinName.ToString());
				PinObj->SetStringField(TEXT("direction"), Pin->Direction == EGPD_Input ? TEXT("input") : TEXT("output"));
				PinObj->SetNumberField(TEXT("center_y"), *Y);
				PinsJson.Add(MakeShared<FJsonValueObject>(PinObj));
			}
			Obj->SetArrayField(TEXT("pins"), PinsJson);
		}
		NodesJson.Add(MakeShared<FJsonValueObject>(Obj));
	}

	TSharedPtr<FJsonObject> Result = MakeShared<FJsonObject>();
	Result->SetBoolField(TEXT("success"), true);
	Result->SetStringField(TEXT("graph"), Graph->GetName());
	Result->SetNumberField(TEXT("measured"), Measured);
	Result->SetNumberField(TEXT("estimated"), Estimated);
	Result->SetNumberField(TEXT("elapsed_ms"), (FPlatformTime::Seconds() - StartTime) * 1000.0);
	Result->SetArrayField(TEXT("nodes"), NodesJson);
	return Result;
}

TSharedPtr<FJsonObject> FBlueprintCommands::HandleArrangeGraph(const TSharedPtr<FJsonObject>& Params)
{
	UBlueprint* Blueprint = nullptr;
	UEdGraph* Graph = nullptr;
	FString Error;
	if (!ResolveGraph(Params, Blueprint, Graph, Error))
	{
		return FCommonUtils::CreateErrorResponse(Error);
	}
	double Spacing = 1.0;
	Params->TryGetNumberField(TEXT("spacing"), Spacing);
	Spacing = FMath::Clamp(Spacing, 0.5, 3.0);
	bool bDryRun = false;
	Params->TryGetBoolField(TEXT("dry_run"), bDryRun);

	// Which nodes may move.
	TSet<UEdGraphNode*> Movable;
	const TArray<TSharedPtr<FJsonValue>>* Ids = nullptr;
	const bool bSubset = Params->TryGetArrayField(TEXT("node_ids"), Ids) && Ids && Ids->Num() > 0;
	TArray<FString> Unknown;
	if (bSubset)
	{
		for (const TSharedPtr<FJsonValue>& Value : *Ids)
		{
			FGuid Guid;
			UEdGraphNode* Found = nullptr;
			if (FGuid::Parse(Value->AsString(), Guid))
			{
				for (UEdGraphNode* Node : Graph->Nodes)
				{
					if (Node && Node->NodeGuid == Guid) { Found = Node; break; }
				}
			}
			if (Found && !IsComment(Found)) { Movable.Add(Found); }
			else { Unknown.Add(Value->AsString()); }
		}
		// Pull in pure nodes that feed only movable nodes, so they travel with their consumer.
		bool bChanged = true;
		while (bChanged)
		{
			bChanged = false;
			for (UEdGraphNode* Node : Graph->Nodes)
			{
				if (!Node || Movable.Contains(Node) || IsComment(Node) || HasExecPins(Node))
				{
					continue;
				}
				bool bFeedsMovable = false, bFeedsOther = false;
				for (const UEdGraphPin* Pin : Node->Pins)
				{
					if (!Pin || Pin->Direction != EGPD_Output) continue;
					for (const UEdGraphPin* Linked : Pin->LinkedTo)
					{
						if (!Linked) continue;
						if (Movable.Contains(Linked->GetOwningNode())) bFeedsMovable = true;
						else bFeedsOther = true;
					}
				}
				if (bFeedsMovable && !bFeedsOther)
				{
					Movable.Add(Node);
					bChanged = true;
				}
			}
		}
	}
	else
	{
		for (UEdGraphNode* Node : Graph->Nodes)
		{
			if (Node && !IsComment(Node)) { Movable.Add(Node); }
		}
	}
	if (Movable.Num() == 0)
	{
		return FCommonUtils::CreateErrorResponse(TEXT("No movable nodes (check node_ids)"));
	}

	FMetricsMap Metrics;
	int32 Measured = 0, Estimated = 0;
	MeasureGraph(Graph, Metrics, Measured, Estimated);

	// Comment membership from the current positions: a node belongs to a comment if it lies fully inside.
	struct FCommentFit
	{
		UEdGraphNode* Comment = nullptr;
		FRect OldRect{};
		TArray<UEdGraphNode*> Members;
	};
	TArray<FCommentFit> CommentFits;
	TArray<TPair<UEdGraphNode*, UEdGraphNode*>> EmptyCommentAnchors; // comment, node it labels
	for (UEdGraphNode* C : Graph->Nodes)
	{
		if (!IsComment(C)) continue;
		FCommentFit Fit;
		Fit.Comment = C;
		Fit.OldRect = FRect{ (double)C->NodePosX, (double)C->NodePosY, (double)C->NodePosX + C->NodeWidth, (double)C->NodePosY + C->NodeHeight };
		for (UEdGraphNode* Node : Graph->Nodes)
		{
			if (!Node || IsComment(Node)) continue;
			const FNodeMetrics* Met = Metrics.Find(Node);
			const FRect R = RectAt(Met ? *Met : FNodeMetrics(), Node->NodePosX, Node->NodePosY);
			// Member if at least 70% of the node lies inside (nodes often poke a few units past the edge).
			const double IW = FMath::Min(R.R, Fit.OldRect.R) - FMath::Max(R.L, Fit.OldRect.L);
			const double IH = FMath::Min(R.B, Fit.OldRect.B) - FMath::Max(R.T, Fit.OldRect.T);
			const double Area = FMath::Max(1.0, (R.R - R.L) * (R.B - R.T));
			if (IW > 0.0 && IH > 0.0 && IW * IH >= 0.7 * Area)
			{
				Fit.Members.Add(Node);
			}
		}
		if (Fit.Members.Num() > 0)
		{
			CommentFits.Add(MoveTemp(Fit));
			continue;
		}
		// An empty comment usually labels the node just below it: follow that node.
		UEdGraphNode* Anchor = nullptr;
		double Best = 600.0;
		for (UEdGraphNode* Node : Graph->Nodes)
		{
			if (!Node || IsComment(Node)) continue;
			const FNodeMetrics* Met = Metrics.Find(Node);
			const FRect R = RectAt(Met ? *Met : FNodeMetrics(), Node->NodePosX, Node->NodePosY);
			const bool bOverlapsX = R.L < Fit.OldRect.R && Fit.OldRect.L < R.R;
			const double Gap = R.T - Fit.OldRect.B;
			if (bOverlapsX && Gap >= -16.0 && Gap < Best) { Best = Gap; Anchor = Node; }
		}
		if (Anchor)
		{
			EmptyCommentAnchors.Add({ C, Anchor });
		}
	}

	// Origin: keep the block where it was.
	double OriginX = TNumericLimits<double>::Max(), OriginY = TNumericLimits<double>::Max();
	for (UEdGraphNode* Node : Movable)
	{
		OriginX = FMath::Min(OriginX, (double)Node->NodePosX);
		OriginY = FMath::Min(OriginY, (double)Node->NodePosY);
	}

	// Roots: movable exec nodes with no exec input coming from another movable node.
	TArray<UEdGraphNode*> Roots;
	TArray<UEdGraphNode*> Rest;
	for (UEdGraphNode* Node : Graph->Nodes)
	{
		if (!Node || !Movable.Contains(Node))
		{
			continue;
		}
		if (!HasExecPins(Node))
		{
			Rest.Add(Node);
			continue;
		}
		bool bHasMovableParent = false;
		for (const UEdGraphPin* Pin : Node->Pins)
		{
			if (!IsVisiblePin(Pin) || Pin->Direction != EGPD_Input || !IsExecPin(Pin)) continue;
			for (const UEdGraphPin* Linked : Pin->LinkedTo)
			{
				if (Linked && Linked->GetOwningNode() != Node && Movable.Contains(Linked->GetOwningNode()))
				{
					bHasMovableParent = true;
				}
			}
		}
		(bHasMovableParent ? Rest : Roots).Add(Node);
	}
	auto ByPosition = [](const UEdGraphNode& A, const UEdGraphNode& B)
	{
		return A.NodePosY != B.NodePosY ? A.NodePosY < B.NodePosY : A.NodePosX < B.NodePosX;
	};
	// Events and function entries first (top to bottom as the author had them), then chains whose
	// exec input is simply unconnected.
	auto IsEntry = [](const UEdGraphNode* Node)
	{
		for (const UEdGraphPin* Pin : Node->Pins)
		{
			if (IsVisiblePin(Pin) && Pin->Direction == EGPD_Input && IsExecPin(Pin)) return false;
		}
		return true;
	};
	Roots.Sort([&](const UEdGraphNode& A, const UEdGraphNode& B)
	{
		const bool EA = IsEntry(&A), EB = IsEntry(&B);
		return EA != EB ? EA : ByPosition(A, B);
	});
	Rest.Sort(ByPosition);

	FLayout Layout(Metrics, Movable, Spacing);
	for (const FCommentFit& Fit : CommentFits)
	{
		for (UEdGraphNode* Member : Fit.Members) { Layout.Commented.Add(Member); }
	}
	double BandTop = OriginY;
	bool bAnyPlaced = false;
	for (UEdGraphNode* Root : Roots)
	{
		// Subset mode: a root fed by a node that stays put continues that node's row, to its right.
		const UEdGraphPin* ParentOut = nullptr;
		const UEdGraphPin* RootIn = nullptr;
		if (bSubset)
		{
			for (const UEdGraphPin* Pin : Root->Pins)
			{
				if (ParentOut || !IsVisiblePin(Pin) || Pin->Direction != EGPD_Input || !IsExecPin(Pin)) continue;
				for (const UEdGraphPin* Linked : Pin->LinkedTo)
				{
					if (Linked && !Movable.Contains(Linked->GetOwningNode()))
					{
						ParentOut = Linked;
						RootIn = Pin;
						break;
					}
				}
			}
		}
		double Bottom;
		if (ParentOut)
		{
			const UEdGraphNode* Parent = ParentOut->GetOwningNode();
			const double Left = Parent->NodePosX + Layout.M(Parent).Size.X + Layout.HGap;
			const double Desired = Parent->NodePosY + Layout.PinY(Parent, ParentOut) - Layout.PinY(Root, RootIn);
			const double MinY = bAnyPlaced ? BandTop : -1.0e9;
			Bottom = Layout.PlaceExec(Root, Left, Desired, MinY);
		}
		else
		{
			Bottom = Layout.PlaceExec(Root, OriginX, BandTop, BandTop);
		}
		BandTop = FMath::Max(BandTop, Bottom + Layout.BandGap);
		bAnyPlaced = true;
	}
	// Exec nodes only reachable through cycles, then anything still unplaced.
	for (UEdGraphNode* Node : Rest)
	{
		if (!Layout.Positions.Contains(Node) && HasExecPins(Node))
		{
			const double Bottom = Layout.PlaceExec(Node, OriginX, BandTop, BandTop);
			BandTop = Bottom + Layout.BandGap;
		}
	}
	// Pure nodes nothing placed consumes (dead ends, e.g. a reroute that feeds nothing): put each just
	// right of a placed node that feeds it, in the first free spot going down.
	auto Collides = [&](UEdGraphNode* Self, const FRect& R)
	{
		for (const TPair<UEdGraphNode*, FVector2D>& Pair : Layout.Positions)
		{
			if (Pair.Key != Self && R.Intersects(RectAt(Layout.M(Pair.Key), Pair.Value.X, Pair.Value.Y), Layout.VGap * 0.5)) return true;
		}
		return false;
	};
	TArray<UEdGraphNode*> Orphans;
	for (UEdGraphNode* Node : Rest)
	{
		if (Layout.Positions.Contains(Node)) continue;
		const UEdGraphNode* Source = nullptr;
		for (const UEdGraphPin* Pin : Node->Pins)
		{
			if (Source || !Pin || Pin->Direction != EGPD_Input) continue;
			for (const UEdGraphPin* Linked : Pin->LinkedTo)
			{
				if (Linked && Layout.Positions.Contains(Linked->GetOwningNode())) { Source = Linked->GetOwningNode(); break; }
			}
		}
		bool bPlaced = false;
		if (Source && !HasExecPins(Node))
		{
			const FVector2D SP = Layout.Positions[const_cast<UEdGraphNode*>(Source)];
			const double X = SP.X + Layout.M(Source).Size.X + Layout.PureGap;
			for (int32 Step = 0; Step < 400 && !bPlaced; ++Step)
			{
				const double Y = SP.Y + Step * 16.0;
				if (!Collides(Node, RectAt(Layout.M(Node), X, Y)))
				{
					Layout.Positions.Add(Node, FVector2D(X, Y));
					bPlaced = true;
				}
			}
		}
		if (!bPlaced) { Orphans.Add(Node); }
	}
	if (Orphans.Num() > 0)
	{
		Layout.PlaceLeftovers(Orphans, OriginX, BandTop);
	}

	// Snap X to the editor grid; keep Y unsnapped so aligned exec pins stay straight.
	const double Grid = 16.0;
	for (TPair<UEdGraphNode*, FVector2D>& Pair : Layout.Positions)
	{
		Pair.Value.X = FMath::RoundToDouble(Pair.Value.X / Grid) * Grid;
		Pair.Value.Y = FMath::RoundToDouble(Pair.Value.Y);
	}

	// In subset mode, push the block down until it clears every node that is not moving.
	int32 PushedDown = 0;
	if (bSubset)
	{
		TArray<FRect> Fixed;
		for (UEdGraphNode* Node : Graph->Nodes)
		{
			if (Node && !IsComment(Node) && !Movable.Contains(Node))
			{
				const FNodeMetrics* Met = Metrics.Find(Node);
				Fixed.Add(RectAt(Met ? *Met : FNodeMetrics(), Node->NodePosX, Node->NodePosY));
			}
		}
		for (int32 Iter = 0; Iter < 64; ++Iter)
		{
			double Shift = 0.0;
			for (const TPair<UEdGraphNode*, FVector2D>& Pair : Layout.Positions)
			{
				const FNodeMetrics* Met = Metrics.Find(Pair.Key);
				const FRect R = RectAt(Met ? *Met : FNodeMetrics(), Pair.Value.X, Pair.Value.Y);
				for (const FRect& F : Fixed)
				{
					if (R.Intersects(F, Layout.VGap))
					{
						Shift = FMath::Max(Shift, F.B + Layout.VGap - R.T);
					}
				}
			}
			if (Shift <= 0.0)
			{
				break;
			}
			const double Step = FMath::CeilToDouble(Shift / Grid) * Grid;
			for (TPair<UEdGraphNode*, FVector2D>& Pair : Layout.Positions)
			{
				Pair.Value.Y += Step;
			}
			PushedDown += (int32)Step;
		}
	}

	// Refit each comment around its members when all of them moved; otherwise leave it and report
	// members that ended up outside it.
	struct FCommentUpdate { UEdGraphNode* Comment; FRect Rect; };
	TArray<FCommentUpdate> CommentUpdates;
	TArray<TSharedPtr<FJsonValue>> CommentsJson;
	const double CommentPad = 32.0, CommentTitlePad = 64.0;
	auto FitRect = [&](const FCommentFit& Fit, FRect& Out) -> bool
	{
		FRect Box{ TNumericLimits<double>::Max(), TNumericLimits<double>::Max(), TNumericLimits<double>::Lowest(), TNumericLimits<double>::Lowest() };
		for (UEdGraphNode* Member : Fit.Members)
		{
			const FVector2D* P = Layout.Positions.Find(Member);
			if (!P) return false;
			const FRect R = RectAt(Layout.M(Member), P->X, P->Y);
			Box = FRect{ FMath::Min(Box.L, R.L), FMath::Min(Box.T, R.T), FMath::Max(Box.R, R.R), FMath::Max(Box.B, R.B) };
		}
		Out = FRect{ Box.L - CommentPad, Box.T - CommentTitlePad, Box.R + CommentPad, Box.B + CommentPad };
		return true;
	};
	TArray<FRect> RefitRects;
	for (const TPair<UEdGraphNode*, UEdGraphNode*>& Pair : EmptyCommentAnchors)
	{
		const FVector2D* P = Layout.Positions.Find(Pair.Value);
		if (!P) continue;
		UEdGraphNode* C = Pair.Key;
		const double DX = P->X - Pair.Value->NodePosX, DY = P->Y - Pair.Value->NodePosY;
		const FRect R{ C->NodePosX + DX, C->NodePosY + DY, C->NodePosX + DX + C->NodeWidth, C->NodePosY + DY + C->NodeHeight };
		CommentUpdates.Add({ C, R });
		TSharedPtr<FJsonObject> Obj = NodeJson(C);
		Obj->SetNumberField(TEXT("members"), 0);
		Obj->SetStringField(TEXT("action"), TEXT("followed_node_below"));
		CommentsJson.Add(MakeShared<FJsonValueObject>(Obj));
	}
	for (const FCommentFit& Fit : CommentFits)
	{
		bool bAllPlaced = true;
		FRect Box{ TNumericLimits<double>::Max(), TNumericLimits<double>::Max(), TNumericLimits<double>::Lowest(), TNumericLimits<double>::Lowest() };
		int32 LeftBox = 0;
		for (UEdGraphNode* Member : Fit.Members)
		{
			const FVector2D* P = Layout.Positions.Find(Member);
			if (!P) { bAllPlaced = false; continue; }
			const FRect R = RectAt(Layout.M(Member), P->X, P->Y);
			Box = FRect{ FMath::Min(Box.L, R.L), FMath::Min(Box.T, R.T), FMath::Max(Box.R, R.R), FMath::Max(Box.B, R.B) };
			if (!(R.L >= Fit.OldRect.L && R.T >= Fit.OldRect.T && R.R <= Fit.OldRect.R && R.B <= Fit.OldRect.B)) { ++LeftBox; }
		}
		TSharedPtr<FJsonObject> Obj = NodeJson(Fit.Comment);
		Obj->SetNumberField(TEXT("members"), Fit.Members.Num());
		FRect NewRect;
		if (bAllPlaced && FitRect(Fit, NewRect))
		{
			CommentUpdates.Add({ Fit.Comment, NewRect });
			RefitRects.Add(NewRect);
			// Other nodes the refit box now covers (the layout does not keep groups apart).
			int32 Covered = 0;
			for (UEdGraphNode* Node : Graph->Nodes)
			{
				if (!Node || IsComment(Node) || Fit.Members.Contains(Node)) continue;
				const FVector2D* P = Layout.Positions.Find(Node);
				const FRect R = RectAt(Layout.M(Node), P ? P->X : Node->NodePosX, P ? P->Y : Node->NodePosY);
				if (R.Intersects(NewRect)) { ++Covered; }
			}
			Obj->SetStringField(TEXT("action"), TEXT("refit"));
			Obj->SetNumberField(TEXT("covers_other_nodes"), Covered);
		}
		else
		{
			Obj->SetStringField(TEXT("action"), TEXT("unchanged"));
			Obj->SetNumberField(TEXT("members_moved_out"), LeftBox);
		}
		CommentsJson.Add(MakeShared<FJsonValueObject>(Obj));
	}

	// Result and apply.
	TArray<TSharedPtr<FJsonValue>> MovedJson;
	int32 MovedCount = 0;
	TOptional<FScopedTransaction> Transaction;
	if (!bDryRun)
	{
		Transaction.Emplace(LOCTEXT("ArrangeGraph", "Arrange Graph (MCP)"));
		Graph->Modify();
	}
	for (const TPair<UEdGraphNode*, FVector2D>& Pair : Layout.Positions)
	{
		UEdGraphNode* Node = Pair.Key;
		const int32 NewX = (int32)Pair.Value.X;
		const int32 NewY = (int32)Pair.Value.Y;
		if (NewX == Node->NodePosX && NewY == Node->NodePosY)
		{
			continue;
		}
		TSharedPtr<FJsonObject> Obj = NodeJson(Node);
		Obj->SetNumberField(TEXT("old_x"), Node->NodePosX);
		Obj->SetNumberField(TEXT("old_y"), Node->NodePosY);
		Obj->SetNumberField(TEXT("new_x"), NewX);
		Obj->SetNumberField(TEXT("new_y"), NewY);
		MovedJson.Add(MakeShared<FJsonValueObject>(Obj));
		++MovedCount;
		if (!bDryRun)
		{
			Node->Modify();
			Node->NodePosX = NewX;
			Node->NodePosY = NewY;
		}
	}
	if (!bDryRun)
	{
		for (const FCommentUpdate& U : CommentUpdates)
		{
			U.Comment->Modify();
			U.Comment->NodePosX = (int32)U.Rect.L;
			U.Comment->NodePosY = (int32)U.Rect.T;
			U.Comment->NodeWidth = (int32)(U.Rect.R - U.Rect.L);
			U.Comment->NodeHeight = (int32)(U.Rect.B - U.Rect.T);
		}
	}
	const TMap<UEdGraphNode*, FVector2D> NoOverride;
	TArray<TSharedPtr<FJsonValue>> Overlaps = FindOverlaps(Graph, Metrics, bDryRun ? Layout.Positions : NoOverride, &Movable);
	if (!bDryRun && (MovedCount > 0 || CommentUpdates.Num() > 0))
	{
		Graph->NotifyGraphChanged();
		Blueprint->MarkPackageDirty();
	}

	TSharedPtr<FJsonObject> Result = MakeShared<FJsonObject>();
	Result->SetBoolField(TEXT("success"), true);
	Result->SetBoolField(TEXT("dry_run"), bDryRun);
	Result->SetStringField(TEXT("graph"), Graph->GetName());
	Result->SetNumberField(TEXT("movable"), Movable.Num());
	Result->SetNumberField(TEXT("moved"), MovedCount);
	Result->SetNumberField(TEXT("measured"), Measured);
	Result->SetNumberField(TEXT("estimated"), Estimated);
	Result->SetNumberField(TEXT("pushed_down"), PushedDown);
	Result->SetNumberField(TEXT("overlaps_after"), Overlaps.Num());
	Result->SetArrayField(TEXT("overlapping_pairs"), Overlaps);
	TArray<TSharedPtr<FJsonValue>> UnknownJson;
	for (const FString& Id : Unknown) { UnknownJson.Add(MakeShared<FJsonValueString>(Id)); }
	Result->SetArrayField(TEXT("unknown_node_ids"), UnknownJson);
	Result->SetArrayField(TEXT("comments"), CommentsJson);
	int32 CommentOverlaps = 0;
	for (int32 i = 0; i < RefitRects.Num(); ++i)
	{
		for (int32 j = i + 1; j < RefitRects.Num(); ++j)
		{
			if (RefitRects[i].Intersects(RefitRects[j])) ++CommentOverlaps;
		}
	}
	Result->SetNumberField(TEXT("comment_overlaps"), CommentOverlaps);
	Result->SetArrayField(TEXT("nodes"), MovedJson);
	return Result;
}

#undef LOCTEXT_NAMESPACE
