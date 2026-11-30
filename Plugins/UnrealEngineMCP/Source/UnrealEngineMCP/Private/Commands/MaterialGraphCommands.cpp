#include "Commands/MaterialGraphCommands.h"
#include "Commands/CommonUtils.h"
#include "Commands/PropertyWriter.h"

#include "Materials/Material.h"
#include "Materials/MaterialExpression.h"
#include "Materials/MaterialExpressionComment.h"
#include "Materials/MaterialInstanceConstant.h"
#include "MaterialTypes.h"
#include "MaterialEditingLibrary.h"
#include "Misc/PackageName.h"
#include "ScopedTransaction.h"
#include "UObject/UnrealType.h"
#include "UObject/UObjectGlobals.h"

namespace
{
	UObject* LoadGameObject(UClass* Class, const FString& InPath, FString& OutError)
	{
		FString Path = InPath;
		if (!Path.StartsWith(TEXT("/Game/"))) { OutError = TEXT("Only /Game assets can be edited"); return nullptr; }
		if (!Path.Contains(TEXT("."))) { Path += TEXT(".") + FPackageName::GetShortName(Path); }
		UObject* Obj = StaticLoadObject(Class, nullptr, *Path);
		if (!Obj) { OutError = FString::Printf(TEXT("%s not found: %s"), *Class->GetName(), *InPath); }
		return Obj;
	}

	UMaterial* LoadMaterial(const TSharedPtr<FJsonObject>& Params, FString& OutError)
	{
		FString Path;
		if (!Params->TryGetStringField(TEXT("asset_path"), Path)) { OutError = TEXT("Missing 'asset_path' parameter"); return nullptr; }
		return Cast<UMaterial>(LoadGameObject(UMaterial::StaticClass(), Path, OutError));
	}

	UMaterialExpression* FindExpression(UMaterial* Material, const FString& Id)
	{
		for (UMaterialExpression* E : Material->GetExpressions())
		{
			if (E && E->GetName() == Id) { return E; }
		}
		return nullptr;
	}

	UClass* ResolveExpressionClass(const FString& Name)
	{
		const TCHAR* Candidates[] = { TEXT(""), TEXT("MaterialExpression") };
		for (const TCHAR* Prefix : Candidates)
		{
			if (UClass* C = FindFirstObject<UClass>(*(FString(Prefix) + Name), EFindFirstObjectOptions::NativeFirst))
			{
				if (C->IsChildOf(UMaterialExpression::StaticClass()) && !C->HasAnyClassFlags(CLASS_Abstract)) { return C; }
			}
		}
		return nullptr;
	}

	bool PropertyFromName(const FString& Name, EMaterialProperty& Out)
	{
		const UEnum* Enum = StaticEnum<EMaterialProperty>();
		FString Full = Name.StartsWith(TEXT("MP_")) ? Name : TEXT("MP_") + Name;
		const int64 V = Enum->GetValueByName(FName(*Full), EGetByNameFlags::None);
		if (V == INDEX_NONE || V == MP_MAX) { return false; }
		Out = (EMaterialProperty)V;
		return true;
	}

	TSharedPtr<FJsonObject> ExpressionJson(UMaterialExpression* E)
	{
		TSharedPtr<FJsonObject> J = MakeShared<FJsonObject>();
		J->SetStringField(TEXT("expression_id"), E->GetName());
		J->SetStringField(TEXT("class"), E->GetClass()->GetName());
		J->SetNumberField(TEXT("x"), E->MaterialExpressionEditorX);
		J->SetNumberField(TEXT("y"), E->MaterialExpressionEditorY);
		const FString Desc = E->GetDescription();
		if (!Desc.IsEmpty()) { J->SetStringField(TEXT("description"), Desc); }

		TArray<TSharedPtr<FJsonValue>> Outputs;
		for (const FExpressionOutput& O : E->GetOutputs()) { Outputs.Add(MakeShared<FJsonValueString>(O.OutputName.ToString())); }
		J->SetArrayField(TEXT("outputs"), Outputs);

		TArray<TSharedPtr<FJsonValue>> Inputs;
		TArrayView<FExpressionInput*> InputView = E->GetInputsView();
		for (int32 i = 0; i < InputView.Num(); ++i)
		{
			FExpressionInput* In = InputView[i];
			TSharedPtr<FJsonObject> IJ = MakeShared<FJsonObject>();
			IJ->SetStringField(TEXT("name"), E->GetInputName(i).ToString());
			if (In && In->Expression)
			{
				IJ->SetStringField(TEXT("from"), In->Expression->GetName());
				TConstArrayView<FExpressionOutput> Outs = In->Expression->GetOutputs();
				IJ->SetStringField(TEXT("from_output"), Outs.IsValidIndex(In->OutputIndex) ? Outs[In->OutputIndex].OutputName.ToString() : FString::FromInt(In->OutputIndex));
			}
			Inputs.Add(MakeShared<FJsonValueObject>(IJ));
		}
		J->SetArrayField(TEXT("inputs"), Inputs);

		// Authored values: every editable property declared on the expression's own class chain below UMaterialExpression
		TSharedPtr<FJsonObject> Props = MakeShared<FJsonObject>();
		for (TFieldIterator<FProperty> It(E->GetClass()); It; ++It)
		{
			FProperty* P = *It;
			if (P->GetOwnerClass() == UMaterialExpression::StaticClass() || P->GetOwnerClass() == UObject::StaticClass()) { continue; }
			if (!P->HasAnyPropertyFlags(CPF_Edit)) { continue; }
			if (CastField<FStructProperty>(P) && CastField<FStructProperty>(P)->Struct->GetFName() == TEXT("ExpressionInput")) { continue; }
			Props->SetStringField(P->GetName(), FPropertyWriter::Export(P, P->ContainerPtrToValuePtr<void>(E), E));
		}
		J->SetObjectField(TEXT("properties"), Props);
		return J;
	}
}

TSharedPtr<FJsonObject> FMaterialGraphCommands::HandleCommand(const FString& CommandType, const TSharedPtr<FJsonObject>& Params)
{
	FString Error;

	if (CommandType == TEXT("set_material_instance_parent"))
	{
		FString Path, ParentPath;
		if (!Params->TryGetStringField(TEXT("asset_path"), Path)) { return FCommonUtils::CreateErrorResponse(TEXT("Missing 'asset_path' parameter")); }
		if (!Params->TryGetStringField(TEXT("parent_path"), ParentPath)) { return FCommonUtils::CreateErrorResponse(TEXT("Missing 'parent_path' parameter")); }
		UMaterialInstanceConstant* Inst = Cast<UMaterialInstanceConstant>(LoadGameObject(UMaterialInstanceConstant::StaticClass(), Path, Error));
		if (!Inst) { return FCommonUtils::CreateErrorResponse(Error); }
		UMaterialInterface* Parent = Cast<UMaterialInterface>(LoadGameObject(UMaterialInterface::StaticClass(), ParentPath, Error));
		if (!Parent) { return FCommonUtils::CreateErrorResponse(Error); }
		const FScopedTransaction Transaction(FText::FromString(TEXT("MCP set material instance parent")));
		Inst->Modify();
		UMaterialEditingLibrary::SetMaterialInstanceParent(Inst, Parent);
		TSharedPtr<FJsonObject> R = MakeShared<FJsonObject>();
		R->SetBoolField(TEXT("success"), true);
		R->SetStringField(TEXT("asset"), Inst->GetPathName());
		R->SetStringField(TEXT("parent"), Parent->GetPathName());
		return R;
	}

	if (CommandType == TEXT("set_material_instance_parameter"))
	{
		FString Path, ParamName, Kind;
		if (!Params->TryGetStringField(TEXT("asset_path"), Path)) { return FCommonUtils::CreateErrorResponse(TEXT("Missing 'asset_path' parameter")); }
		if (!Params->TryGetStringField(TEXT("parameter_name"), ParamName)) { return FCommonUtils::CreateErrorResponse(TEXT("Missing 'parameter_name' parameter")); }
		if (!Params->TryGetStringField(TEXT("kind"), Kind)) { return FCommonUtils::CreateErrorResponse(TEXT("Missing 'kind' parameter (scalar, vector, texture or switch)")); }
		if (!Params->HasField(TEXT("value"))) { return FCommonUtils::CreateErrorResponse(TEXT("Missing 'value' parameter")); }
		UMaterialInstanceConstant* Inst = Cast<UMaterialInstanceConstant>(LoadGameObject(UMaterialInstanceConstant::StaticClass(), Path, Error));
		if (!Inst) { return FCommonUtils::CreateErrorResponse(Error); }
		const FScopedTransaction Transaction(FText::FromString(TEXT("MCP set material instance parameter")));
		Inst->Modify();
		bool bOk = false;
		const TSharedPtr<FJsonValue> V = Params->Values.FindRef(TEXT("value"));
		if (Kind == TEXT("scalar"))
		{
			bOk = UMaterialEditingLibrary::SetMaterialInstanceScalarParameterValue(Inst, FName(*ParamName), (float)V->AsNumber());
		}
		else if (Kind == TEXT("switch"))
		{
			bOk = UMaterialEditingLibrary::SetMaterialInstanceStaticSwitchParameterValue(Inst, FName(*ParamName), V->AsBool());
		}
		else if (Kind == TEXT("vector"))
		{
			// Accepts [r,g,b,a] or {"r":..,"g":..,"b":..,"a":..}
			FLinearColor C(0, 0, 0, 1);
			if (V->Type == EJson::Array)
			{
				const TArray<TSharedPtr<FJsonValue>>& A = V->AsArray();
				if (A.Num() < 3) { return FCommonUtils::CreateErrorResponse(TEXT("vector needs [r,g,b] or [r,g,b,a]")); }
				C = FLinearColor(A[0]->AsNumber(), A[1]->AsNumber(), A[2]->AsNumber(), A.Num() > 3 ? A[3]->AsNumber() : 1.0);
			}
			else if (V->Type == EJson::Object)
			{
				const TSharedPtr<FJsonObject> O = V->AsObject();
				C = FLinearColor(O->GetNumberField(TEXT("r")), O->GetNumberField(TEXT("g")), O->GetNumberField(TEXT("b")), O->HasField(TEXT("a")) ? O->GetNumberField(TEXT("a")) : 1.0);
			}
			else { return FCommonUtils::CreateErrorResponse(TEXT("vector needs [r,g,b,a] or {r,g,b,a}")); }
			bOk = UMaterialEditingLibrary::SetMaterialInstanceVectorParameterValue(Inst, FName(*ParamName), C);
		}
		else if (Kind == TEXT("texture"))
		{
			UTexture* Tex = Cast<UTexture>(LoadGameObject(UTexture::StaticClass(), V->AsString(), Error));
			if (!Tex) { return FCommonUtils::CreateErrorResponse(Error); }
			bOk = UMaterialEditingLibrary::SetMaterialInstanceTextureParameterValue(Inst, FName(*ParamName), Tex);
		}
		else { return FCommonUtils::CreateErrorResponse(TEXT("kind must be scalar, vector, texture or switch")); }
		// The library reports false even when the value was applied, so decide by whether the parent has the parameter.
		if (!bOk)
		{
			const EMaterialParameterType Type = Kind == TEXT("scalar") ? EMaterialParameterType::Scalar : Kind == TEXT("vector") ? EMaterialParameterType::Vector : Kind == TEXT("texture") ? EMaterialParameterType::Texture : EMaterialParameterType::StaticSwitch;
			TMap<FMaterialParameterInfo, FMaterialParameterMetadata> Params2;
			Inst->GetAllParametersOfType(Type, Params2);
			for (const auto& Pair : Params2) { if (Pair.Key.Name == FName(*ParamName)) { bOk = true; break; } }
		}
		if (!bOk) { return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("Could not set '%s'. The parent material may not have a %s parameter with that name."), *ParamName, *Kind)); }
		Inst->MarkPackageDirty();
		TSharedPtr<FJsonObject> R = MakeShared<FJsonObject>();
		R->SetBoolField(TEXT("success"), true);
		R->SetStringField(TEXT("asset"), Inst->GetPathName());
		R->SetStringField(TEXT("parameter"), ParamName);
		return R;
	}

	UMaterial* Material = LoadMaterial(Params, Error);
	if (!Material) { return FCommonUtils::CreateErrorResponse(Error); }

	TSharedPtr<FJsonObject> R = MakeShared<FJsonObject>();
	R->SetBoolField(TEXT("success"), true);
	R->SetStringField(TEXT("asset"), Material->GetPathName());

	if (CommandType == TEXT("get_material_graph"))
	{
		TArray<TSharedPtr<FJsonValue>> Exprs;
		for (UMaterialExpression* E : Material->GetExpressions())
		{
			if (E) { Exprs.Add(MakeShared<FJsonValueObject>(ExpressionJson(E))); }
		}
		R->SetArrayField(TEXT("expressions"), Exprs);

		TSharedPtr<FJsonObject> Props = MakeShared<FJsonObject>();
		const UEnum* Enum = StaticEnum<EMaterialProperty>();
		for (int32 i = 0; i < MP_MAX; ++i)
		{
			FExpressionInput* In = Material->GetExpressionInputForProperty((EMaterialProperty)i);
			if (In && In->Expression)
			{
				TSharedPtr<FJsonObject> PJ = MakeShared<FJsonObject>();
				PJ->SetStringField(TEXT("from"), In->Expression->GetName());
				TConstArrayView<FExpressionOutput> Outs = In->Expression->GetOutputs();
				PJ->SetStringField(TEXT("from_output"), Outs.IsValidIndex(In->OutputIndex) ? Outs[In->OutputIndex].OutputName.ToString() : FString::FromInt(In->OutputIndex));
				Props->SetObjectField(Enum->GetNameStringByIndex(i), PJ);
			}
		}
		R->SetObjectField(TEXT("property_connections"), Props);
		R->SetStringField(TEXT("domain"), StaticEnum<EMaterialDomain>()->GetNameStringByValue(Material->MaterialDomain));
		R->SetStringField(TEXT("blend_mode"), StaticEnum<EBlendMode>()->GetNameStringByValue(Material->BlendMode));
		return R;
	}

	if (CommandType == TEXT("recompile_material"))
	{
		UMaterialEditingLibrary::RecompileMaterial(Material);
		return R;
	}

	if (CommandType == TEXT("add_material_expression"))
	{
		FString ClassName;
		if (!Params->TryGetStringField(TEXT("expression_class"), ClassName)) { return FCommonUtils::CreateErrorResponse(TEXT("Missing 'expression_class' parameter (e.g. Constant, Multiply, ScalarParameter, TextureSample)")); }
		UClass* Class = ResolveExpressionClass(ClassName);
		if (!Class) { return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("Unknown material expression class: %s"), *ClassName)); }
		double X = 0, Y = 0;
		Params->TryGetNumberField(TEXT("x"), X);
		Params->TryGetNumberField(TEXT("y"), Y);
		const FScopedTransaction Transaction(FText::FromString(TEXT("MCP add material expression")));
		Material->Modify();
		UMaterialExpression* E = UMaterialEditingLibrary::CreateMaterialExpression(Material, Class, (int32)X, (int32)Y);
		if (!E) { return FCommonUtils::CreateErrorResponse(TEXT("Could not create the expression")); }
		const TSharedPtr<FJsonObject>* PropsObj = nullptr;
		if (Params->TryGetObjectField(TEXT("properties"), PropsObj))
		{
			for (const auto& Pair : (*PropsObj)->Values)
			{
				FProperty* P = E->GetClass()->FindPropertyByName(FName(*Pair.Key));
				if (!P) { return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("Created %s, but it has no property '%s'"), *E->GetName(), *Pair.Key)); }
				FString SetError;
				E->Modify();
				if (!FPropertyWriter::SetFromJson(P, P->ContainerPtrToValuePtr<void>(E), E, Pair.Value, SetError)) { return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("Created %s, but setting %s failed: %s"), *E->GetName(), *Pair.Key, *SetError)); }
			}
		}
		R->SetStringField(TEXT("expression_id"), E->GetName());
		R->SetObjectField(TEXT("expression"), ExpressionJson(E));
		return R;
	}

	if (CommandType == TEXT("delete_material_expression"))
	{
		FString Id;
		if (!Params->TryGetStringField(TEXT("expression_id"), Id)) { return FCommonUtils::CreateErrorResponse(TEXT("Missing 'expression_id' parameter")); }
		UMaterialExpression* E = FindExpression(Material, Id);
		if (!E) { return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("Expression not found: %s"), *Id)); }
		const FScopedTransaction Transaction(FText::FromString(TEXT("MCP delete material expression")));
		Material->Modify();
		UMaterialEditingLibrary::DeleteMaterialExpression(Material, E);
		R->SetStringField(TEXT("deleted"), Id);
		return R;
	}

	if (CommandType == TEXT("set_material_expression_property"))
	{
		FString Id, PropName;
		if (!Params->TryGetStringField(TEXT("expression_id"), Id)) { return FCommonUtils::CreateErrorResponse(TEXT("Missing 'expression_id' parameter")); }
		if (!Params->TryGetStringField(TEXT("property_name"), PropName)) { return FCommonUtils::CreateErrorResponse(TEXT("Missing 'property_name' parameter")); }
		if (!Params->HasField(TEXT("value"))) { return FCommonUtils::CreateErrorResponse(TEXT("Missing 'value' parameter")); }
		UMaterialExpression* E = FindExpression(Material, Id);
		if (!E) { return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("Expression not found: %s"), *Id)); }
		FProperty* P = E->GetClass()->FindPropertyByName(FName(*PropName));
		if (!P) { return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("%s has no property '%s'"), *E->GetClass()->GetName(), *PropName)); }
		void* Addr = P->ContainerPtrToValuePtr<void>(E);
		const FString Old = FPropertyWriter::Export(P, Addr, E);
		const FScopedTransaction Transaction(FText::FromString(TEXT("MCP set material expression property")));
		Material->Modify();
		E->Modify();
		FString SetError;
		if (!FPropertyWriter::SetFromJson(P, Addr, E, Params->Values.FindRef(TEXT("value")), SetError)) { return FCommonUtils::CreateErrorResponse(SetError); }
		FPropertyChangedEvent Changed(P);
		E->PostEditChangeProperty(Changed);
		Material->MarkPackageDirty();
		R->SetStringField(TEXT("expression_id"), Id);
		R->SetStringField(TEXT("property_name"), PropName);
		R->SetStringField(TEXT("old_value"), Old);
		R->SetStringField(TEXT("new_value"), FPropertyWriter::Export(P, Addr, E));
		return R;
	}

	if (CommandType == TEXT("connect_material_expressions"))
	{
		FString FromId, ToId, FromOut, ToIn;
		if (!Params->TryGetStringField(TEXT("from_id"), FromId) || !Params->TryGetStringField(TEXT("to_id"), ToId)) { return FCommonUtils::CreateErrorResponse(TEXT("Missing 'from_id' or 'to_id' parameter")); }
		Params->TryGetStringField(TEXT("from_output"), FromOut);
		Params->TryGetStringField(TEXT("to_input"), ToIn);
		UMaterialExpression* From = FindExpression(Material, FromId);
		UMaterialExpression* To = FindExpression(Material, ToId);
		if (!From) { return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("Expression not found: %s"), *FromId)); }
		if (!To) { return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("Expression not found: %s"), *ToId)); }
		const FScopedTransaction Transaction(FText::FromString(TEXT("MCP connect material expressions")));
		Material->Modify();
		To->Modify();
		if (!UMaterialEditingLibrary::ConnectMaterialExpressions(From, FromOut, To, ToIn))
		{
			TArray<FString> Ins, Outs;
			TArrayView<FExpressionInput*> InputView = To->GetInputsView();
			for (int32 i = 0; i < InputView.Num(); ++i) { Ins.Add(To->GetInputName(i).ToString()); }
			for (const FExpressionOutput& O : From->GetOutputs()) { Outs.Add(O.OutputName.ToString()); }
			return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("Could not connect. %s has inputs [%s]; %s has outputs [%s]. (An empty name means the first.)"), *ToId, *FString::Join(Ins, TEXT(", ")), *FromId, *FString::Join(Outs, TEXT(", "))));
		}
		return R;
	}

	if (CommandType == TEXT("connect_material_property"))
	{
		FString FromId, FromOut, PropName;
		if (!Params->TryGetStringField(TEXT("property"), PropName)) { return FCommonUtils::CreateErrorResponse(TEXT("Missing 'property' parameter (BaseColor, Metallic, Roughness, EmissiveColor, Normal, Opacity, ...)")); }
		Params->TryGetStringField(TEXT("from_id"), FromId);
		Params->TryGetStringField(TEXT("from_output"), FromOut);
		EMaterialProperty Prop;
		if (!PropertyFromName(PropName, Prop)) { return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("Unknown material property: %s"), *PropName)); }
		const FScopedTransaction Transaction(FText::FromString(TEXT("MCP connect material property")));
		Material->Modify();
		if (FromId.IsEmpty())
		{
			FExpressionInput* In = Material->GetExpressionInputForProperty(Prop);
			if (!In) { return FCommonUtils::CreateErrorResponse(TEXT("That property has no input")); }
			In->Expression = nullptr;
			Material->MarkPackageDirty();
			R->SetStringField(TEXT("cleared"), PropName);
			return R;
		}
		UMaterialExpression* From = FindExpression(Material, FromId);
		if (!From) { return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("Expression not found: %s"), *FromId)); }
		if (!UMaterialEditingLibrary::ConnectMaterialProperty(From, FromOut, Prop)) { return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("Could not connect %s to %s (check the output name)"), *FromId, *PropName)); }
		return R;
	}

	return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("Unknown material command: %s"), *CommandType));
}
