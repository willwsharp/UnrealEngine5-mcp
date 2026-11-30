#include "Commands/PropertyWriter.h"

#include "GameplayTagContainer.h"
#include "Dom/JsonObject.h"
#include "JsonObjectConverter.h"
#include "UObject/EnumProperty.h"
#include "UObject/Package.h"
#include "UObject/SoftObjectPtr.h"
#include "UObject/TextProperty.h"
#include "UObject/UnrealType.h"
#include "UObject/UObjectGlobals.h"

namespace
{
	bool JsonToInt64(const TSharedPtr<FJsonValue>& Value, int64& Out)
	{
		double D = 0;
		if (Value.IsValid() && Value->TryGetNumber(D)) { Out = static_cast<int64>(D); return true; }
		FString S;
		if (Value.IsValid() && Value->TryGetString(S) && S.IsNumeric()) { Out = FCString::Atoi64(*S); return true; }
		return false;
	}

	// Accepts the internal name ("NewEnumerator2"), the display name ("UsingAbility"), or a number.
	bool ResolveEnumValue(const UEnum* Enum, const TSharedPtr<FJsonValue>& Value, int64& Out, FString& OutError)
	{
		if (!Enum) { OutError = TEXT("Enum is missing"); return false; }
		FString S;
		if (Value.IsValid() && Value->TryGetString(S) && !S.IsNumeric())
		{
			int64 V = Enum->GetValueByNameString(S);
			if (V != INDEX_NONE) { Out = V; return true; }
			for (int32 i = 0; i < Enum->NumEnums(); ++i)
			{
				if (Enum->GetDisplayNameTextByIndex(i).ToString().Equals(S, ESearchCase::IgnoreCase))
				{
					Out = Enum->GetValueByIndex(i);
					return true;
				}
			}
			OutError = FString::Printf(TEXT("'%s' is not a value of %s"), *S, *Enum->GetName());
			return false;
		}
		int64 N = 0;
		if (JsonToInt64(Value, N) && Enum->IsValidEnumValue(N)) { Out = N; return true; }
		OutError = FString::Printf(TEXT("Expected a name or valid number for %s"), *Enum->GetName());
		return false;
	}
}

bool FPropertyWriter::SetFromJson(FProperty* Prop, void* ValuePtr, UObject* Owner, const TSharedPtr<FJsonValue>& Value, FString& OutError)
{
	if (!Prop || !ValuePtr || !Value.IsValid())
	{
		OutError = TEXT("Invalid property or value");
		return false;
	}

	if (FBoolProperty* BoolProp = CastField<FBoolProperty>(Prop))
	{
		bool B = false;
		FString S;
		if (Value->TryGetBool(B)) {}
		else if (Value->TryGetString(S) && (S.Equals(TEXT("true"), ESearchCase::IgnoreCase) || S.Equals(TEXT("false"), ESearchCase::IgnoreCase))) { B = S.Equals(TEXT("true"), ESearchCase::IgnoreCase); }
		else { OutError = TEXT("Expected true or false"); return false; }
		BoolProp->SetPropertyValue(ValuePtr, B);
		return true;
	}
	if (FEnumProperty* EnumProp = CastField<FEnumProperty>(Prop))
	{
		int64 V = 0;
		if (!ResolveEnumValue(EnumProp->GetEnum(), Value, V, OutError)) { return false; }
		EnumProp->GetUnderlyingProperty()->SetIntPropertyValue(ValuePtr, V);
		return true;
	}
	if (FByteProperty* ByteProp = CastField<FByteProperty>(Prop))
	{
		int64 V = 0;
		if (ByteProp->Enum)
		{
			if (!ResolveEnumValue(ByteProp->Enum, Value, V, OutError)) { return false; }
		}
		else if (!JsonToInt64(Value, V)) { OutError = TEXT("Expected a number"); return false; }
		ByteProp->SetIntPropertyValue(ValuePtr, V);
		return true;
	}
	if (FNumericProperty* NumProp = CastField<FNumericProperty>(Prop))
	{
		if (NumProp->IsFloatingPoint())
		{
			double D = 0;
			FString S;
			if (Value->TryGetNumber(D)) {}
			else if (Value->TryGetString(S) && S.IsNumeric()) { D = FCString::Atod(*S); }
			else { OutError = TEXT("Expected a number"); return false; }
			NumProp->SetFloatingPointPropertyValue(ValuePtr, D);
			return true;
		}
		int64 V = 0;
		if (!JsonToInt64(Value, V)) { OutError = TEXT("Expected an integer"); return false; }
		NumProp->SetIntPropertyValue(ValuePtr, V);
		return true;
	}
	if (FStrProperty* StrProp = CastField<FStrProperty>(Prop))
	{
		FString S;
		if (!Value->TryGetString(S)) { OutError = TEXT("Expected a string"); return false; }
		StrProp->SetPropertyValue(ValuePtr, S);
		return true;
	}
	if (FNameProperty* NameProp = CastField<FNameProperty>(Prop))
	{
		FString S;
		if (!Value->TryGetString(S)) { OutError = TEXT("Expected a string"); return false; }
		NameProp->SetPropertyValue(ValuePtr, FName(*S));
		return true;
	}
	if (FTextProperty* TextProp = CastField<FTextProperty>(Prop))
	{
		FString S;
		if (!Value->TryGetString(S)) { OutError = TEXT("A text property needs a JSON string"); return false; }
		TextProp->SetPropertyValue(ValuePtr, FText::FromString(S));
		return true;
	}
	if (FStructProperty* StructProp = CastField<FStructProperty>(Prop))
	{
		if (StructProp->Struct == TBaseStructure<FGameplayTag>::Get())
		{
			FString S;
			if (!Value->TryGetString(S)) { OutError = TEXT("A gameplay tag needs a JSON string"); return false; }
			if (S.IsEmpty() || S == TEXT("None")) { *static_cast<FGameplayTag*>(ValuePtr) = FGameplayTag(); return true; }
			const FGameplayTag Tag = FGameplayTag::RequestGameplayTag(FName(*S), false);
			if (!Tag.IsValid()) { OutError = FString::Printf(TEXT("'%s' is not a registered gameplay tag"), *S); return false; }
			*static_cast<FGameplayTag*>(ValuePtr) = Tag;
			return true;
		}
		if (StructProp->Struct == TBaseStructure<FGameplayTagContainer>::Get())
		{
			TArray<FString> Names;
			FString S;
			const TArray<TSharedPtr<FJsonValue>>* Arr = nullptr;
			if (Value->TryGetArray(Arr) && Arr) { for (const TSharedPtr<FJsonValue>& E : *Arr) { if (E->TryGetString(S)) { Names.Add(S); } } }
			else if (Value->TryGetString(S) && !S.IsEmpty()) { Names.Add(S); }
			FGameplayTagContainer Container;
			for (const FString& N : Names)
			{
				const FGameplayTag Tag = FGameplayTag::RequestGameplayTag(FName(*N), false);
				if (!Tag.IsValid()) { OutError = FString::Printf(TEXT("'%s' is not a registered gameplay tag"), *N); return false; }
				Container.AddTag(Tag);
			}
			*static_cast<FGameplayTagContainer*>(ValuePtr) = Container;
			return true;
		}
		// "Value or blackboard key" structs (FValueOrBBKey_Float, _Bool, _Name, ...) hold the literal in DefaultValue:
		// a plain number, bool or word sets that, so {"WaitTime": 3.5} works without spelling the struct out.
		if (FProperty* DefaultProp = StructProp->Struct->FindPropertyByName(TEXT("DefaultValue")))
		{
			FString AsText;
			const bool bPlainLiteral = Value->Type == EJson::Number || Value->Type == EJson::Boolean
				|| (Value->Type == EJson::String && Value->TryGetString(AsText) && !AsText.StartsWith(TEXT("(")));
			if (bPlainLiteral)
			{
				return SetFromJson(DefaultProp, DefaultProp->ContainerPtrToValuePtr<void>(ValuePtr), Owner, Value, OutError);
			}
		}
		const TSharedPtr<FJsonObject>* Obj = nullptr;
		if (Value->TryGetObject(Obj) && Obj && Obj->IsValid())
		{
			if (!FJsonObjectConverter::JsonObjectToUStruct(Obj->ToSharedRef(), StructProp->Struct, ValuePtr, 0, 0))
			{
				OutError = FString::Printf(TEXT("Could not read the JSON object as %s"), *StructProp->Struct->GetName());
				return false;
			}
			return true;
		}
		FString S;
		if (Value->TryGetString(S))
		{
			if (!StructProp->ImportText_Direct(*S, ValuePtr, Owner, PPF_None))
			{
				OutError = FString::Printf(TEXT("Could not read '%s' as %s"), *S, *StructProp->Struct->GetName());
				return false;
			}
			return true;
		}
		OutError = FString::Printf(TEXT("%s needs a JSON object or a text form like (X=1,Y=2)"), *StructProp->Struct->GetName());
		return false;
	}
	if (FClassProperty* ClassProp = CastField<FClassProperty>(Prop))
	{
		FString S;
		if (Value->IsNull() || (Value->TryGetString(S) && (S.IsEmpty() || S == TEXT("None")))) { ClassProp->SetObjectPropertyValue(ValuePtr, nullptr); return true; }
		if (!Value->TryGetString(S)) { OutError = TEXT("A class needs a path string"); return false; }
		UClass* Loaded = LoadClass<UObject>(nullptr, *S);
		if (!Loaded || !Loaded->IsChildOf(ClassProp->MetaClass)) { OutError = FString::Printf(TEXT("'%s' is not a %s class"), *S, *ClassProp->MetaClass->GetName()); return false; }
		ClassProp->SetObjectPropertyValue(ValuePtr, Loaded);
		return true;
	}
	if (FSoftClassProperty* SoftClassProp = CastField<FSoftClassProperty>(Prop))
	{
		FString S;
		if (Value->IsNull() || (Value->TryGetString(S) && (S.IsEmpty() || S == TEXT("None")))) { SoftClassProp->SetPropertyValue(ValuePtr, FSoftObjectPtr()); return true; }
		if (!Value->TryGetString(S)) { OutError = TEXT("A soft class needs a path string"); return false; }
		SoftClassProp->SetPropertyValue(ValuePtr, FSoftObjectPtr(FSoftObjectPath(S)));
		return true;
	}
	if (FSoftObjectProperty* SoftObjProp = CastField<FSoftObjectProperty>(Prop))
	{
		FString S;
		if (Value->IsNull() || (Value->TryGetString(S) && (S.IsEmpty() || S == TEXT("None")))) { SoftObjProp->SetPropertyValue(ValuePtr, FSoftObjectPtr()); return true; }
		if (!Value->TryGetString(S)) { OutError = TEXT("A soft object reference needs a path string"); return false; }
		SoftObjProp->SetPropertyValue(ValuePtr, FSoftObjectPtr(FSoftObjectPath(S)));
		return true;
	}
	if (FObjectProperty* ObjProp = CastField<FObjectProperty>(Prop))
	{
		FString S;
		if (Value->IsNull() || (Value->TryGetString(S) && (S.IsEmpty() || S == TEXT("None")))) { ObjProp->SetObjectPropertyValue(ValuePtr, nullptr); return true; }
		if (!Value->TryGetString(S)) { OutError = TEXT("An object reference needs a path string"); return false; }
		UObject* Loaded = StaticLoadObject(ObjProp->PropertyClass, nullptr, *S);
		if (!Loaded) { OutError = FString::Printf(TEXT("Could not load %s '%s'"), *ObjProp->PropertyClass->GetName(), *S); return false; }
		ObjProp->SetObjectPropertyValue(ValuePtr, Loaded);
		return true;
	}
	if (FArrayProperty* ArrProp = CastField<FArrayProperty>(Prop))
	{
		const TArray<TSharedPtr<FJsonValue>>* Arr = nullptr;
		if (!Value->TryGetArray(Arr) || !Arr) { OutError = TEXT("An array property needs a JSON array"); return false; }
		FScriptArrayHelper Helper(ArrProp, ValuePtr);
		Helper.Resize(Arr->Num());
		for (int32 i = 0; i < Arr->Num(); ++i)
		{
			FString ElemError;
			if (!SetFromJson(ArrProp->Inner, Helper.GetRawPtr(i), Owner, (*Arr)[i], ElemError))
			{
				OutError = FString::Printf(TEXT("Element %d: %s"), i, *ElemError);
				return false;
			}
		}
		return true;
	}
	OutError = FString::Printf(TEXT("Unsupported property type %s"), *Prop->GetClass()->GetName());
	return false;
}

FString FPropertyWriter::Export(const FProperty* Prop, const void* ValuePtr, const UObject* Owner)
{
	FString Text;
	if (Prop && ValuePtr)
	{
		Prop->ExportText_Direct(Text, ValuePtr, ValuePtr, const_cast<UObject*>(Owner), PPF_None);
	}
	return Text;
}
