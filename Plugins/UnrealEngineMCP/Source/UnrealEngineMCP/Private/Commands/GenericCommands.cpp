#include "Commands/GenericCommands.h"
#include "Commands/CommonUtils.h"
#include "Commands/PropertyWriter.h"

#include "AssetToolsModule.h"
#include "Editor.h"
#include "Factories/Factory.h"
#include "IAssetTools.h"
#include "JsonObjectConverter.h"
#include "Misc/PackageName.h"
#include "ScopedTransaction.h"
#include "UObject/Package.h"
#include "UObject/UnrealType.h"
#include "UObject/UObjectGlobals.h"
#include "UObject/UObjectIterator.h"

namespace
{
	UClass* ResolveClass(const FString& Name)
	{
		UClass* Class = nullptr;
		if (Name.StartsWith(TEXT("/")))
		{
			Class = FindObject<UClass>(nullptr, *Name);
			if (!Class) { Class = LoadClass<UObject>(nullptr, *Name); }
		}
		else
		{
			Class = FindFirstObject<UClass>(*Name, EFindFirstObjectOptions::NativeFirst);
			if (!Class) { Class = FindFirstObject<UClass>(*(TEXT("U") + Name), EFindFirstObjectOptions::NativeFirst); }
		}
		return Class;
	}

	// Functions that must go through a dedicated, guarded tool (or not be reachable at all).
	bool IsDenied(const UClass* OwnerClass, const UFunction* Func, FString& OutReason)
	{
		static const TCHAR* DeniedClasses[] = { TEXT("PythonScriptLibrary"), TEXT("EditorLoadingAndSavingUtils"), TEXT("KismetSystemLibrary") };
		for (const TCHAR* C : DeniedClasses)
		{
			if (OwnerClass->GetName().Contains(C)) { OutReason = FString::Printf(TEXT("%s is blocked"), C); return true; }
		}
		static const TCHAR* DeniedPrefixes[] = { TEXT("Save"), TEXT("Delete"), TEXT("Quit"), TEXT("Exit"), TEXT("RequestExit"), TEXT("Shutdown"),
			TEXT("Checkout"), TEXT("Revert"), TEXT("Submit"), TEXT("Execute"), TEXT("Restart"), TEXT("Launch"), TEXT("Open"), TEXT("Exec") };
		const FString Name = Func->GetName();
		for (const TCHAR* P : DeniedPrefixes)
		{
			if (Name.StartsWith(P, ESearchCase::IgnoreCase))
			{
				OutReason = FString::Printf(TEXT("functions starting with '%s' are blocked (saving, deleting, quitting, console and scripting have dedicated guarded tools)"), P);
				return true;
			}
		}
		return false;
	}

	// "/Script/UnrealEd.EditorAssetLibrary" -> its default object (static library functions);
	// "subsystem:/Script/UnrealEd.EditorActorSubsystem" -> the live editor subsystem; anything else -> a loaded object.
	UObject* ResolveTarget(const FString& InTarget, FString& OutError)
	{
		FString Target = InTarget;
		if (Target.StartsWith(TEXT("subsystem:")))
		{
			Target.RightChopInline(10);
			UClass* Class = ResolveClass(Target);
			if (!Class || !GEditor) { OutError = FString::Printf(TEXT("Subsystem class not found: %s"), *Target); return nullptr; }
			UObject* Sub = GEditor->GetEditorSubsystemBase(Class);
			if (!Sub) { OutError = FString::Printf(TEXT("No live editor subsystem of class %s"), *Target); }
			return Sub;
		}
		if (Target.StartsWith(TEXT("/Script/")) && !Target.Contains(TEXT(":")))
		{
			UClass* Class = FindObject<UClass>(nullptr, *Target);
			if (!Class) { OutError = FString::Printf(TEXT("Class not found: %s"), *Target); return nullptr; }
			return Class->GetDefaultObject();
		}
		if (!Target.Contains(TEXT(".")) && Target.StartsWith(TEXT("/")))
		{
			Target += TEXT(".") + FPackageName::GetShortName(Target);
		}
		UObject* Object = StaticLoadObject(UObject::StaticClass(), nullptr, *Target);
		if (!Object) { OutError = FString::Printf(TEXT("Object not found: %s"), *InTarget); }
		return Object;
	}
}

TSharedPtr<FJsonObject> FGenericCommands::HandleCommand(const FString& CommandType, const TSharedPtr<FJsonObject>& Params)
{
	if (CommandType == TEXT("create_asset")) return HandleCreateAsset(Params);
	if (CommandType == TEXT("call_function")) return HandleCallFunction(Params);
	return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("Unknown generic command: %s"), *CommandType));
}

TSharedPtr<FJsonObject> FGenericCommands::HandleCreateAsset(const TSharedPtr<FJsonObject>& Params)
{
	FString AssetPath, ClassName, FactoryName;
	if (!Params->TryGetStringField(TEXT("asset_path"), AssetPath)) { return FCommonUtils::CreateErrorResponse(TEXT("Missing 'asset_path' parameter (e.g. /Game/Folder/MyAsset)")); }
	if (!Params->TryGetStringField(TEXT("asset_class"), ClassName)) { return FCommonUtils::CreateErrorResponse(TEXT("Missing 'asset_class' parameter (e.g. DataTable, WidgetBlueprint, Blueprint)")); }
	Params->TryGetStringField(TEXT("factory_class"), FactoryName);

	if (!AssetPath.StartsWith(TEXT("/Game/"))) { return FCommonUtils::CreateErrorResponse(TEXT("Assets can only be created under /Game")); }
	const FString PackagePath = FPackageName::GetLongPackagePath(AssetPath);
	const FString AssetName = FPackageName::GetShortName(AssetPath);
	if (AssetName.IsEmpty() || PackagePath.IsEmpty()) { return FCommonUtils::CreateErrorResponse(TEXT("asset_path must look like /Game/Folder/AssetName")); }
	if (FPackageName::DoesPackageExist(AssetPath) || FindObject<UObject>(nullptr, *(AssetPath + TEXT(".") + AssetName)))
	{
		return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("An asset already exists at %s"), *AssetPath));
	}

	UClass* AssetClass = ResolveClass(ClassName);
	if (!AssetClass) { return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("Unknown asset class: %s"), *ClassName)); }

	// Pick the factory: the one asked for, or the one that creates this class from the New menu.
	UClass* FactoryClass = nullptr;
	if (!FactoryName.IsEmpty())
	{
		FactoryClass = ResolveClass(FactoryName);
		if (!FactoryClass || !FactoryClass->IsChildOf(UFactory::StaticClass())) { return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("Unknown factory class: %s"), *FactoryName)); }
	}
	else
	{
		TArray<FString> Candidates;
		for (TObjectIterator<UClass> It; It; ++It)
		{
			if (!It->IsChildOf(UFactory::StaticClass()) || It->HasAnyClassFlags(CLASS_Abstract)) { continue; }
			const UFactory* CDO = It->GetDefaultObject<UFactory>();
			if (CDO && CDO->CanCreateNew() && CDO->SupportedClass == AssetClass)
			{
				Candidates.Add(It->GetName());
				if (!FactoryClass) { FactoryClass = *It; }
			}
		}
		if (!FactoryClass)
		{
			return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("No factory creates %s from scratch; pass factory_class explicitly"), *AssetClass->GetName()));
		}
		if (Candidates.Num() > 1)
		{
			UE_LOG(LogTemp, Display, TEXT("create_asset: several factories create %s (%s); using %s"), *AssetClass->GetName(), *FString::Join(Candidates, TEXT(", ")), *FactoryClass->GetName());
		}
	}

	UFactory* Factory = NewObject<UFactory>(GetTransientPackage(), FactoryClass);
	// Factory settings, e.g. {"ParentClass": "/Script/UMG.UserWidget"} or {"Struct": "/Game/Structs/MyRow.MyRow"}
	const TSharedPtr<FJsonObject>* FactoryProps = nullptr;
	if (Params->TryGetObjectField(TEXT("factory_properties"), FactoryProps) && FactoryProps)
	{
		for (const TPair<FString, TSharedPtr<FJsonValue>>& Pair : (*FactoryProps)->Values)
		{
			FProperty* Prop = FactoryClass->FindPropertyByName(FName(*Pair.Key));
			if (!Prop) { return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("%s has no setting '%s'"), *FactoryClass->GetName(), *Pair.Key)); }
			FString Error;
			if (!FPropertyWriter::SetFromJson(Prop, Prop->ContainerPtrToValuePtr<void>(Factory), Factory, Pair.Value, Error))
			{
				return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("Factory setting '%s': %s"), *Pair.Key, *Error));
			}
		}
	}

	IAssetTools& AssetTools = FModuleManager::LoadModuleChecked<FAssetToolsModule>(TEXT("AssetTools")).Get();
	UObject* Created = AssetTools.CreateAsset(AssetName, PackagePath, AssetClass, Factory);
	if (!Created)
	{
		return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("The factory %s could not create the asset (it may need settings in factory_properties)"), *FactoryClass->GetName()));
	}

	TSharedPtr<FJsonObject> R = MakeShared<FJsonObject>();
	R->SetBoolField(TEXT("success"), true);
	R->SetStringField(TEXT("asset"), Created->GetPathName());
	R->SetStringField(TEXT("class"), Created->GetClass()->GetName());
	R->SetStringField(TEXT("factory"), FactoryClass->GetName());
	R->SetStringField(TEXT("note"), TEXT("Created in memory only; it is not saved to disk."));
	return R;
}

TSharedPtr<FJsonObject> FGenericCommands::HandleCallFunction(const TSharedPtr<FJsonObject>& Params)
{
	FString TargetPath, FunctionName;
	if (!Params->TryGetStringField(TEXT("target"), TargetPath)) { return FCommonUtils::CreateErrorResponse(TEXT("Missing 'target' parameter (an object path, a /Script/... class path for static libraries, or subsystem:/Script/...)")); }
	if (!Params->TryGetStringField(TEXT("function_name"), FunctionName)) { return FCommonUtils::CreateErrorResponse(TEXT("Missing 'function_name' parameter")); }
	const TSharedPtr<FJsonObject>* ArgsPtr = nullptr;
	Params->TryGetObjectField(TEXT("args"), ArgsPtr);

	FString Error;
	UObject* Target = ResolveTarget(TargetPath, Error);
	if (!Target) { return FCommonUtils::CreateErrorResponse(Error); }

	UFunction* Func = Target->GetClass()->FindFunctionByName(FName(*FunctionName));
	if (!Func)
	{
		return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("%s has no function '%s' (use get_class_functions to list them)"), *Target->GetClass()->GetName(), *FunctionName));
	}
	FString Reason;
	if (IsDenied(Func->GetOwnerClass(), Func, Reason))
	{
		return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("Blocked: %s"), *Reason));
	}

	// Build the parameter block
	// InitializeStruct and DestroyStruct touch the whole structure (parameters AND Blueprint local variables),
	// which is larger than ParmsSize. A ParmsSize buffer would be overrun and corrupt the heap.
	uint8* Frame = static_cast<uint8*>(FMemory::Malloc(FMath::Max<int32>(Func->GetStructureSize(), 1), FMath::Max<int32>(Func->GetMinAlignment(), 16)));
	Func->InitializeStruct(Frame);
	auto Cleanup = [&]() { Func->DestroyStruct(Frame); FMemory::Free(Frame); };

	TSet<FString> Used;
	for (TFieldIterator<FProperty> It(Func); It && (It->PropertyFlags & CPF_Parm); ++It)
	{
		FProperty* Param = *It;
		if (Param->HasAnyPropertyFlags(CPF_ReturnParm)) { continue; }
		const TSharedPtr<FJsonValue>* Arg = nullptr;
		if (ArgsPtr && ArgsPtr->IsValid())
		{
			for (const TPair<FString, TSharedPtr<FJsonValue>>& Pair : (*ArgsPtr)->Values)
			{
				if (Pair.Key.Equals(Param->GetName(), ESearchCase::IgnoreCase)) { Arg = &Pair.Value; Used.Add(Pair.Key); break; }
			}
		}
		if (!Arg) { continue; }
		FString SetError;
		if (!FPropertyWriter::SetFromJson(Param, Param->ContainerPtrToValuePtr<void>(Frame), Target, *Arg, SetError))
		{
			Cleanup();
			return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("Argument '%s': %s"), *Param->GetName(), *SetError));
		}
	}
	if (ArgsPtr && ArgsPtr->IsValid())
	{
		for (const TPair<FString, TSharedPtr<FJsonValue>>& Pair : (*ArgsPtr)->Values)
		{
			if (!Used.Contains(Pair.Key))
			{
				Cleanup();
				return FCommonUtils::CreateErrorResponse(FString::Printf(TEXT("%s has no parameter '%s'"), *Func->GetName(), *Pair.Key));
			}
		}
	}

	{
		// No undo record during play. Objects that play creates (for example widgets owned by the game instance) would stay
		// in the undo buffer, and the editor asserts in EndPlayMap ("from PIE level still referenced") when play stops.
		TOptional<FScopedTransaction> Transaction;
		if (!GEditor || !GEditor->PlayWorld)
		{
			Transaction.Emplace(FText::FromString(FString::Printf(TEXT("MCP call %s"), *FunctionName)));
		}
		Target->ProcessEvent(Func, Frame);
	}

	// Return value and out parameters
	TSharedPtr<FJsonObject> Outputs = MakeShared<FJsonObject>();
	TSharedPtr<FJsonValue> ReturnValue;
	for (TFieldIterator<FProperty> It(Func); It && (It->PropertyFlags & CPF_Parm); ++It)
	{
		FProperty* Param = *It;
		const bool bReturn = Param->HasAnyPropertyFlags(CPF_ReturnParm);
		const bool bOut = Param->HasAnyPropertyFlags(CPF_OutParm) && !Param->HasAnyPropertyFlags(CPF_ConstParm);
		if (!bReturn && !bOut) { continue; }
		const void* Addr = Param->ContainerPtrToValuePtr<void>(Frame);
		TSharedPtr<FJsonValue> J = FJsonObjectConverter::UPropertyToJsonValue(Param, Addr, 0, 0);
		if (!J.IsValid()) { J = MakeShared<FJsonValueString>(FPropertyWriter::Export(Param, Addr, Target)); }
		if (bReturn) { ReturnValue = J; } else { Outputs->SetField(Param->GetName(), J); }
	}
	Cleanup();

	TSharedPtr<FJsonObject> R = MakeShared<FJsonObject>();
	R->SetBoolField(TEXT("success"), true);
	R->SetStringField(TEXT("function"), Func->GetOwnerClass()->GetName() + TEXT("::") + Func->GetName());
	if (ReturnValue.IsValid()) { R->SetField(TEXT("return_value"), ReturnValue); }
	if (Outputs->Values.Num() > 0) { R->SetObjectField(TEXT("outputs"), Outputs); }
	return R;
}
