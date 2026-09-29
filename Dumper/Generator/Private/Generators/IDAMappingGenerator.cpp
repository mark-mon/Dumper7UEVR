#include "Generators/IDAMappingGenerator.h"
#include "SharedPredefinedMembers.h"

#include "Managers/PackageManager.h"
#include "OffsetFinder/Offsets.h"
#include "Platform.h"

#include <algorithm>
#include <fstream>
#include <sstream>
#include <unordered_map>

/* For function definition generation. */
#include "Generators/CppGenerator.h"

class CppGeneratorAccessor
{
public:
	static std::string GetStructPrefixedName(const StructWrapper& Struct)
	{
		return CppGenerator::GetStructPrefixedName(Struct);
	}

	static std::string GetMemberTypeString(const PropertyWrapper& Property)
	{
		return CppGenerator::GetMemberTypeString(Property);
	}
};

namespace
{
	bool IsCurrentIDAObject(UEObject Object)
	{
		const auto* Address = static_cast<const uint8*>(Object.GetAddress());
		if (Address == nullptr ||
			Platform::IsBadReadPtr(Address + Off::UObject::Index) ||
			Platform::IsBadReadPtr(Address + Off::UObject::Index + sizeof(int32) - 1) ||
			Platform::IsBadReadPtr(Address + Off::UObject::Class) ||
			Platform::IsBadReadPtr(Address + Off::UObject::Class + sizeof(void*) - 1))
		{
			return false;
		}

		const int32 Index = Object.GetIndex();
		if (Index < 0 || Index >= ObjectArray::Num() ||
			ObjectArray::GetByIndex(Index).GetAddress() != Object.GetAddress())
		{
			return false;
		}

		const auto* Class = *reinterpret_cast<uint8* const*>(Address + Off::UObject::Class);
		return Class != nullptr && !Platform::IsBadReadPtr(Class);
	}

	bool TryGetCurrentIDAObjectCastFlags(UEObject Object, EClassCastFlags& OutCastFlags)
	{
		OutCastFlags = EClassCastFlags::None;
		if (!IsCurrentIDAObject(Object))
			return false;

		const auto* Address = static_cast<const uint8*>(Object.GetAddress());
		const auto* Class = *reinterpret_cast<uint8* const*>(Address + Off::UObject::Class);
		if (Platform::IsBadReadPtr(Class + Off::UClass::CastFlags) ||
			Platform::IsBadReadPtr(Class + Off::UClass::CastFlags + sizeof(EClassCastFlags) - 1))
		{
			return false;
		}

		OutCastFlags = *reinterpret_cast<const EClassCastFlags*>(Class + Off::UClass::CastFlags);
		return true;
	}

	bool TryGetCurrentIDAObjectVft(UEObject Object, void*& OutVft)
	{
		OutVft = nullptr;
		if (!IsCurrentIDAObject(Object))
			return false;

		const auto* Address = static_cast<const uint8*>(Object.GetAddress());
		if (Platform::IsBadReadPtr(Address) ||
			Platform::IsBadReadPtr(Address + sizeof(void*) - 1))
		{
			return false;
		}

		OutVft = *reinterpret_cast<void* const*>(Address);
		return OutVft != nullptr && !Platform::IsBadReadPtr(OutVft);
	}

	bool TryGetCurrentFunctionExec(UEFunction Function, void*& OutExecFunction)
	{
		OutExecFunction = nullptr;
		if (!IsCurrentIDAObject(Function))
			return false;

		const auto* Address = static_cast<const uint8*>(Function.GetAddress());
		const auto* ExecFunctionAddress = Address + Off::UFunction::ExecFunction;
		if (Platform::IsBadReadPtr(ExecFunctionAddress) ||
			Platform::IsBadReadPtr(ExecFunctionAddress + sizeof(void*) - 1))
		{
			return false;
		}

		OutExecFunction = *reinterpret_cast<void* const*>(ExecFunctionAddress);
		return OutExecFunction != nullptr && !Platform::IsBadReadPtr(OutExecFunction);
	}

	bool TryGetCurrentClassDefaultObject(UEClass Class, UEObject& OutDefaultObject)
	{
		OutDefaultObject = nullptr;
		if (!IsCurrentIDAObject(Class) || Off::UClass::ClassDefaultObject < 0)
			return false;

		const auto* Address = static_cast<const uint8*>(Class.GetAddress());
		const auto* DefaultObjectAddress = Address + Off::UClass::ClassDefaultObject;
		if (Platform::IsBadReadPtr(DefaultObjectAddress) ||
			Platform::IsBadReadPtr(DefaultObjectAddress + sizeof(void*) - 1))
		{
			return false;
		}

		OutDefaultObject = UEObject(*reinterpret_cast<void* const*>(DefaultObjectAddress));
		return IsCurrentIDAObject(OutDefaultObject);
	}
}

std::string GenerateFunctionDeclarationForIDA(const StructWrapper& OwnerClass, const FunctionWrapper& Func)
{
	if (Func.IsPredefined())
		return {};

	MemberManager FuncParams = Func.GetMembers();

	std::string RetType = "void";
	std::string FuncNameWithParams = Func.GetName() + "(";

	const bool bIsConst = Func.IsConst();

	bool bHasThisPtr = false;

	if (!Func.IsStatic())
	{
		bHasThisPtr = true;

		if (bIsConst)
			FuncNameWithParams += "const ";

		FuncNameWithParams += CppGeneratorAccessor::GetStructPrefixedName(OwnerClass) + "* This";
	}

	bool bIsFirstParam = !bHasThisPtr;

	for (const PropertyWrapper& Param : FuncParams.IterateMembers())
	{
		if (!Param.HasPropertyFlags(EPropertyFlags::Parm))
			continue;

		std::string Type = CppGeneratorAccessor::GetMemberTypeString(Param);

		const bool bIsConst = Param.HasPropertyFlags(EPropertyFlags::ConstParm);

		const bool bIsRef = Param.HasPropertyFlags(EPropertyFlags::ReferenceParm);
		const bool bIsOut = bIsRef || Param.HasPropertyFlags(EPropertyFlags::OutParm);
		const bool bIsRet = Param.IsReturnParam();

		if (bIsConst && (!bIsOut || bIsRef || bIsRet))
			Type = "const " + Type;

		if (Param.IsReturnParam())
		{
			RetType = Type;
			continue;
		}

		if (!bIsFirstParam)
			FuncNameWithParams += ", ";
		else
			bIsFirstParam = false;

		if (bIsOut)
			Type += bIsRef ? '&' : '*';

		FuncNameWithParams += Type + " " + Param.GetName();
	}

	FuncNameWithParams += ")";

	return RetType + ' ' + FuncNameWithParams;
}

void IDAMappingGenerator::WriteMemberToStream(std::stringstream& MemberStream, const IDAMappingsLayouts::Member& Member)
{
	WriteToStream(MemberStream, Member);
}

void IDAMappingGenerator::WriteNamedVar(std::stringstream& MemberStream, const IDAMappingsLayouts::NamedVariable& Variable)
{
	WriteToStream(MemberStream, Variable);
}

void IDAMappingGenerator::WriteExecFunctionToStream(std::stringstream& ExecFuncStream, const IDAMappingsLayouts::ExecFunc& ExecFunc)
{
	WriteToStream(ExecFuncStream, ExecFunc);
}

void IDAMappingGenerator::WriteEnumToStream(std::stringstream& EnumStream, const IDAMappingsLayouts::Enum& Enum)
{
	WriteToStream(EnumStream, Enum.Name);
	WriteToStream(EnumStream, Enum.UnderlyingTypeSizeBytes);
	WriteToStream(EnumStream, Enum.NumValues);
	// Make sure last member isn't written (done by calling func)
}

void IDAMappingGenerator::WriteStructToStream(std::stringstream& StructStream, const IDAMappingsLayouts::Struct& Struct)
{
	WriteToStream(StructStream, Struct.Name);
	WriteToStream(StructStream, Struct.SuperName);
	WriteToStream(StructStream, Struct.Size);
	WriteToStream(StructStream, Struct.Alignment);
	WriteToStream(StructStream, Struct.NumMembers);
	// Make sure last member isn't written (done by calling func)
}

void IDAMappingGenerator::WriteNamedVTableToStream(std::stringstream& NamedVarStream, const IDAMappingsLayouts::NamedVTable& NamedVar)
{
	WriteToStream(NamedVarStream, NamedVar);
}


std::string IDAMappingGenerator::MangleFunctionName(const std::string& ClassName, const std::string& FunctionName)
{
	return "_ZN" + std::to_string(ClassName.length()) + ClassName + std::to_string(FunctionName.length()) + FunctionName + "Ev";
}

std::string IDAMappingGenerator::MangleUFunctionName(const std::string& ClassName, const std::string& FunctionName)
{
	return MangleFunctionName(ClassName, "exec" + FunctionName);
}

IDAMappingsLayouts::StringOffset IDAMappingGenerator::AddNameToData(std::stringstream& NameTable, const std::string& Name)
{
	if constexpr (Settings::MappingGenerator::bShouldCheckForDuplicatedNames)
	{
		static std::unordered_map<std::string, IDAMappingsLayouts::StringOffset> NameMap;

		const IDAMappingsLayouts::StringOffset CurrentOffset = static_cast<IDAMappingsLayouts::StringOffset>(NameTable.tellp());

		auto [It, bInserted] = NameMap.insert({ Name, CurrentOffset });

		if (bInserted)
		{
			WriteToStream(NameTable, static_cast<uint16>(Name.length()));
			NameTable.write(Name.c_str(), Name.length());
			return CurrentOffset;
		}

		return It->second;
	}

	const IDAMappingsLayouts::StringOffset CurrentOffset = static_cast<IDAMappingsLayouts::StringOffset>(NameTable.tellp());
	WriteToStream(NameTable, static_cast<uint16>(Name.length()));
	NameTable.write(Name.c_str(), Name.length());

	return CurrentOffset;
}

static std::string GetIDATypeFromSize(uint8 Size)
{
	switch (Size)
	{
	case 1:
		return "unsigned __int8";
	case 2:
		return "unsigned __int16";
	case 4:
		return "unsigned int";
	case 8:
		return "unsigned __int64";
	default:
		return "unsigned __int8";
	}
}

std::string IDAMappingGenerator::GetStructPrefixedName(const StructWrapper& Struct)
{
	if (Struct.IsFunction())
		return Struct.GetUnrealStruct().GetOuter().GetValidName() + "_" + Struct.GetName();

	auto [ValidName, bIsUnique] = Struct.GetUniqueName();

	if (bIsUnique) [[likely]]
		return ValidName;

	return PackageManager::GetName(Struct.GetUnrealStruct().GetPackageIndex()) + "_" + ValidName;
}

std::string IDAMappingGenerator::GetEnumPrefixedName(const EnumWrapper& Enum)
{
	auto [ValidName, bIsUnique] = Enum.GetUniqueName();

	if (bIsUnique) [[likely]]
		return ValidName;

	return PackageManager::GetName(Enum.GetUnrealEnum().GetPackageIndex()) + "_" + ValidName;
}

static std::string ConvertPredefinedTypeForIDA(std::string Type, bool& OutIsPtr)
{
	OutIsPtr = false;

	// Strip trailing pointer
	if (!Type.empty() && Type.back() == '*')
	{
		Type.pop_back();

		while (!Type.empty() && Type.back() == ' ')
			Type.pop_back();

		OutIsPtr = true;
	}

	// Replace "class " with "struct "
	if (Type.starts_with("class "))
		Type.replace(0, 6, "struct ");

	// Strip template arguments since IDA can't parse angle bracket syntax (or im just retarded?)
	auto AngleBracket = Type.find('<');
	if (AngleBracket != std::string::npos)
	{
		Type = Type.substr(0, AngleBracket);

		while (!Type.empty() && Type.back() == ' ')
			Type.pop_back();
	}

	if (Type == "uint8")
		return "unsigned __int8";
	if (Type == "int8")	
		return "__int8";
	if (Type == "uint16")
		return "unsigned __int16";
	if (Type == "int16")
		return "__int16";
	if (Type == "int32")
		return "int";
	if (Type == "uint32")
		return "unsigned int";
	if (Type == "int64")
		return "__int64";
	if (Type == "uint64")
		return "unsigned __int64";

	// Strip "enum class " prefix
	if (Type.starts_with("enum class "))
		Type = Type.substr(11);

	// If it's not a basic type and has no struct/enum prefix, add struct prefix (but not for known enum types)
	if (!Type.starts_with("struct ") && !Type.starts_with("enum ") &&
		Type != "void" && Type != "float" && Type != "double" && Type != "bool" &&
		Type != "char" && Type != "wchar_t" &&
		Type != "EObjectFlags" && Type != "EClassCastFlags" && Type != "EFunctionFlags")
	{
		// Types like "TMap", "TArray" etc. after template stripping
		Type = "struct " + Type;
	}

	return Type;
}

std::string IDAMappingGenerator::GetIDACppType(const PropertyWrapper& Member, bool& OutIsPtr)
{
	if (!Member.IsUnrealProperty())
		return ConvertPredefinedTypeForIDA(Member.GetType(), OutIsPtr);

	return GetIDACppTypeForProperty(Member.GetUnrealProperty(), OutIsPtr);
}

std::string IDAMappingGenerator::GetIDACppTypeForProperty(UEProperty Property, bool& OutIsPtr)
{
	OutIsPtr = false;

	auto [Class, FieldClass] = Property.GetClass();
	EClassCastFlags Flags = Class ? Class.GetCastFlags() : FieldClass.GetCastFlags();

	if (Flags & EClassCastFlags::ByteProperty)
	{
		if (UEEnum Enum = Property.Cast<UEByteProperty>().GetEnum())
			return GetEnumPrefixedName(Enum);

		return "unsigned __int8";
	}
	else if (Flags & EClassCastFlags::UInt16Property)
	{
		return "unsigned __int16";
	}
	else if (Flags & EClassCastFlags::UInt32Property)
	{
		return "unsigned int";
	}
	else if (Flags & EClassCastFlags::UInt64Property)
	{
		return "unsigned __int64";
	}
	else if (Flags & EClassCastFlags::Int8Property)
	{
		return "__int8";
	}
	else if (Flags & EClassCastFlags::Int16Property)
	{
		return "__int16";
	}
	else if (Flags & EClassCastFlags::IntProperty)
	{
		return "int";
	}
	else if (Flags & EClassCastFlags::Int64Property)
	{
		return "__int64";
	}
	else if (Flags & EClassCastFlags::FloatProperty)
	{
		return "float";
	}
	else if (Flags & EClassCastFlags::DoubleProperty)
	{
		return "double";
	}
	else if (Flags & EClassCastFlags::ClassProperty)
	{
		OutIsPtr = true;
		return "struct UClass";
	}
	else if (Flags & EClassCastFlags::NameProperty)
	{
		return "struct FName";
	}
	else if (Flags & EClassCastFlags::StrProperty)
	{
		return "struct FString";
	}
	else if (Flags & EClassCastFlags::TextProperty)
	{
		return "struct FText";
	}
	else if (Flags & EClassCastFlags::BoolProperty)
	{
		return Property.Cast<UEBoolProperty>().IsNativeBool() ? "bool" : GetIDATypeFromSize(Property.GetSize());
	}
	else if (Flags & EClassCastFlags::StructProperty)
	{
		const StructWrapper& UnderlayingStruct = Property.Cast<UEStructProperty>().GetUnderlayingStruct();
		return std::format("struct {}", GetStructPrefixedName(UnderlayingStruct));
	}
	else if (Flags & EClassCastFlags::ArrayProperty)
	{
		return "struct TArray";
	}
	else if (Flags & EClassCastFlags::WeakObjectProperty)
	{
		return "struct TWeakObjectPtr";
	}
	else if (Flags & EClassCastFlags::LazyObjectProperty)
	{
		return "struct TLazyObjectPtr";
	}
	else if (Flags & EClassCastFlags::SoftClassProperty)
	{
		return "struct TSoftClassPtr";
	}
	else if (Flags & EClassCastFlags::SoftObjectProperty)
	{
		return "struct TSoftObjectPtr";
	}
	else if (Flags & EClassCastFlags::ObjectProperty)
	{
		OutIsPtr = true;

		if (UEClass PropertyClass = Property.Cast<UEObjectProperty>().GetPropertyClass())
			return std::format("struct {}", GetStructPrefixedName(PropertyClass));

		return "struct UObject";
	}
	else if (Settings::EngineCore::bEnableEncryptedObjectPropertySupport && (Flags & EClassCastFlags::ObjectPropertyBase))
	{
		return "struct TEncryptedObjPtr";
	}
	else if (Flags & EClassCastFlags::MapProperty)
	{
		return "struct TMap";
	}
	else if (Flags & EClassCastFlags::SetProperty)
	{
		return "struct TSet";
	}
	else if (Flags & EClassCastFlags::EnumProperty)
	{
		if (UEEnum Enum = Property.Cast<UEEnumProperty>().GetEnum())
			return GetEnumPrefixedName(Enum);

		// Fallback: use underlying property's integer type
		bool bInnerIsPtr = false;
		return GetIDACppTypeForProperty(Property.Cast<UEEnumProperty>().GetUnderlayingProperty(), bInnerIsPtr);
	}
	else if (Flags & EClassCastFlags::InterfaceProperty)
	{
		return "struct TScriptInterface";
	}
	else if (Flags & EClassCastFlags::DelegateProperty)
	{
		return "struct FScriptDelegate";
	}
	else if (Flags & EClassCastFlags::MulticastInlineDelegateProperty)
	{
		return "struct FMulticastInlineDelegate";
	}
	else if (Flags & EClassCastFlags::FieldPathProperty)
	{
		if (Settings::Internal::bIsObjPtrInsteadOfFieldPathProperty)
		{
			OutIsPtr = true;

			if (UEClass PropertyClass = Property.Cast<UEObjectProperty>().GetPropertyClass())
				return std::format("struct {}", GetStructPrefixedName(PropertyClass));

			return "struct UObject";
		}

		return "struct TFieldPath";
	}
	else if (Flags & EClassCastFlags::OptionalProperty)
	{
		return "struct TOptional";
	}
	else if (Flags & EClassCastFlags::Utf8StrProperty)
	{
		return "struct FUtf8String";
	}
	else if (Flags & EClassCastFlags::AnsiStrProperty)
	{
		return "struct FUtf8String";
	}
	else
	{
		return GetIDATypeFromSize(Property.GetSize());
	}
}

void IDAMappingGenerator::InitPredefinedMembers()
{
	InitCorePredefinedMembers(PredefinedMembers);

	for (auto& [Index, Predefs] : PredefinedMembers)
		std::sort(Predefs.Members.begin(), Predefs.Members.end(), ComparePredefinedMembers);
}

#define IDA_MEMBER_AT(IdaType, NameStr, OffsetExpr, SizeExpr, AlignExpr) \
	PredefinedMember{ \
		.Type = IdaType, .Name = NameStr, \
		.Offset = static_cast<int32>(OffsetExpr), \
		.Size = static_cast<int32>(SizeExpr), \
		.ArrayDim = 1, \
		.Alignment = static_cast<int32>(AlignExpr), \
		.bIsStatic = false, .bIsZeroSizeMember = false, .bIsBitField = false, .BitIndex = 0xFF \
	}

uint32 IDAMappingGenerator::GeneratePredefinedTypes(std::stringstream& StructData, std::stringstream& NameData)
{
	const int32 PtrSize = sizeof(void*);
	const int32 FNameSize = Off::InSDK::Name::FNameSize;
	const int32 FWeakObjectPtrSize = 0x08; // always two int32s

	std::vector<PredefinedStruct> Types;
	Types.reserve(32);

	auto AddPredef = [&](const char* Name, int32 Size, int32 Align) -> PredefinedStruct&
	{
		return Types.emplace_back(PredefinedStruct{
			.UniqueName = Name, .Size = Size, .Alignment = Align,
			.bUseExplictAlignment = false, .bIsFinal = true, .bIsClass = false, .bIsUnion = false, .Super = nullptr
		});
	};

	// TArray<T>: { T* Data; int32 NumElements; int32 MaxElements; }
	{
		PredefinedStruct& T = AddPredef("TArray", sizeof(TArray<int>), alignof(TArray<int>));
		T.Properties = {
			IDA_MEMBER_AT("void*", "Data",        0,                              PtrSize,       alignof(void*)),
			IDA_MEMBER_AT("int32", "NumElements", PtrSize,                        sizeof(int32), alignof(int32)),
			IDA_MEMBER_AT("int32", "MaxElements", PtrSize + (int32)sizeof(int32), sizeof(int32), alignof(int32)),
		};
	}

	// FString = TArray<wchar_t>
	{
		PredefinedStruct& T = AddPredef("FString", sizeof(TArray<int>), alignof(TArray<int>));
		T.Properties = {
			IDA_MEMBER_AT("wchar_t*", "Data",        0,                              PtrSize,       alignof(void*)),
			IDA_MEMBER_AT("int32",    "NumElements", PtrSize,                        sizeof(int32), alignof(int32)),
			IDA_MEMBER_AT("int32",    "MaxElements", PtrSize + (int32)sizeof(int32), sizeof(int32), alignof(int32)),
		};
	}

	// FUtf8String = TArray<char>
	{
		PredefinedStruct& T = AddPredef("FUtf8String", sizeof(TArray<int>), alignof(TArray<int>));
		T.Properties = {
			IDA_MEMBER_AT("char*", "Data",        0,                              PtrSize,       alignof(void*)),
			IDA_MEMBER_AT("int32", "NumElements", PtrSize,                        sizeof(int32), alignof(int32)),
			IDA_MEMBER_AT("int32", "MaxElements", PtrSize + (int32)sizeof(int32), sizeof(int32), alignof(int32)),
		};
	}

	// FName: layout depends on FNameSize (runtime)
	{
		PredefinedStruct& T = AddPredef("FName", FNameSize, alignof(int32));
		T.Properties.push_back(IDA_MEMBER_AT("int32", "ComparisonIndex", 0, sizeof(int32), alignof(int32)));

		if (FNameSize >= sizeof(int32) * 2)
			T.Properties.push_back(IDA_MEMBER_AT("int32", "Number", sizeof(int32), sizeof(int32), alignof(int32)));

		if (FNameSize >= sizeof(int32) * 3)
			T.Properties.push_back(IDA_MEMBER_AT("int32", "DisplayIndex", sizeof(int32) * 2, sizeof(int32), alignof(int32)));
	}

	// TWeakObjectPtr: { int32 ObjectIndex; int32 ObjectSerialNumber; }
	{
		PredefinedStruct& T = AddPredef("TWeakObjectPtr", FWeakObjectPtrSize, alignof(int32));
		T.Properties = {
			IDA_MEMBER_AT("int32", "ObjectIndex",        0,             sizeof(int32), alignof(int32)),
			IDA_MEMBER_AT("int32", "ObjectSerialNumber", sizeof(int32), sizeof(int32), alignof(int32)),
		};
	}

	// FScriptDelegate: { FWeakObjectPtr Object; FName FunctionName; } runtime FNameSize
	{
		PredefinedStruct& T = AddPredef("FScriptDelegate", PropertySizes::DelegateProperty, alignof(int32));
		T.Properties = {
			IDA_MEMBER_AT("struct TWeakObjectPtr", "Object",       0,                  FWeakObjectPtrSize, alignof(int32)),
			IDA_MEMBER_AT("struct FName",          "FunctionName", FWeakObjectPtrSize, FNameSize,          alignof(int32)),
		};
	}

	// FMulticastInlineDelegate: { TArray<FScriptDelegate> InvocationList; }
	{
		PredefinedStruct& T = AddPredef("FMulticastInlineDelegate", PropertySizes::MulticastInlineDelegateProperty, alignof(TArray<int>));
		T.Properties = {
			IDA_MEMBER_AT("struct TArray", "InvocationList", 0, sizeof(TArray<int>), alignof(TArray<int>)),
		};
	}

	// TScriptInterface: { UObject* ObjectPointer; void* InterfacePointer; }
	{
		PredefinedStruct& T = AddPredef("TScriptInterface", PtrSize * 2, alignof(void*));
		T.Properties = {
			IDA_MEMBER_AT("void*", "ObjectPointer",    0,       PtrSize, alignof(void*)),
			IDA_MEMBER_AT("void*", "InterfacePointer", PtrSize, PtrSize, alignof(void*)),
		};
	}

	// FGuid: { uint32 A, B, C, D; }
	{
		PredefinedStruct& T = AddPredef("FGuid", static_cast<int32>(sizeof(uint32) * 4), alignof(uint32));
		T.Properties = {
			IDA_MEMBER_AT("uint32", "A", sizeof(uint32) * 0, sizeof(uint32), alignof(uint32)),
			IDA_MEMBER_AT("uint32", "B", sizeof(uint32) * 1, sizeof(uint32), alignof(uint32)),
			IDA_MEMBER_AT("uint32", "C", sizeof(uint32) * 2, sizeof(uint32), alignof(uint32)),
			IDA_MEMBER_AT("uint32", "D", sizeof(uint32) * 3, sizeof(uint32), alignof(uint32)),
		};
	}

	// too lazy to properly impl TMap & TSet (TODO: do that pls?)
	AddPredef("TMap", sizeof(TMap<int, int>), alignof(TMap<int, int>));
	AddPredef("TSet", sizeof(TSet<int>),      alignof(TSet<int>));

	// TFieldPath: { FField* ResolvedField; TWeakObjectPtr<UStruct> ResolvedOwner; TArray<FName> Path; }
	{
		PredefinedStruct& T = AddPredef("TFieldPath", PropertySizes::FieldPathProperty, alignof(void*));
		T.Properties = {
			IDA_MEMBER_AT("struct FField*",        "ResolvedField", 0,                            PtrSize,             alignof(void*)),
			IDA_MEMBER_AT("struct TWeakObjectPtr", "ResolvedOwner", PtrSize,                      FWeakObjectPtrSize,  alignof(int32)),
			IDA_MEMBER_AT("struct TArray",         "Path",          PtrSize + FWeakObjectPtrSize, sizeof(TArray<int>), alignof(TArray<int>)),
		};
	}

	// FUObjectItem: { UObject* Object; ... padding to FUObjectItemSize } runtime offsets
	{
		PredefinedStruct& T = AddPredef("FUObjectItem", Off::InSDK::ObjArray::FUObjectItemSize, PtrSize);
		T.Properties = {
			IDA_MEMBER_AT("void*", "Object", Off::InSDK::ObjArray::FUObjectItemInitialOffset, PtrSize, alignof(void*)),
		};
	}

	// TUObjectArray: chunked vs fixed layout
	if (Off::InSDK::ObjArray::ChunkSize > 0)
	{
		const auto& Layout = Off::FUObjectArray::ChunkedFixedLayout;
		const int32 ObjectArraySize = (std::max)({ Layout.ObjectsOffset + PtrSize, Layout.MaxElementsOffset + (int32)sizeof(int32), Layout.NumElementsOffset + (int32)sizeof(int32), Layout.MaxChunksOffset + (int32)sizeof(int32), Layout.NumChunksOffset + (int32)sizeof(int32) });

		PredefinedStruct& T = AddPredef("TUObjectArray", ObjectArraySize, PtrSize);
		T.Properties = {
			IDA_MEMBER_AT("struct FUObjectItem**", "Objects",     Layout.ObjectsOffset,     PtrSize,       alignof(void*)),
			IDA_MEMBER_AT("int32",                 "MaxElements", Layout.MaxElementsOffset, sizeof(int32), alignof(int32)),
			IDA_MEMBER_AT("int32",                 "NumElements", Layout.NumElementsOffset, sizeof(int32), alignof(int32)),
			IDA_MEMBER_AT("int32",                 "MaxChunks",   Layout.MaxChunksOffset,   sizeof(int32), alignof(int32)),
			IDA_MEMBER_AT("int32",                 "NumChunks",   Layout.NumChunksOffset,   sizeof(int32), alignof(int32)),
		};
	}
	else
	{
		const auto& Layout = Off::FUObjectArray::FixedLayout;
		const int32 ObjectArraySize = (std::max)({ Layout.ObjectsOffset + PtrSize, Layout.MaxObjectsOffset + (int32)sizeof(int32), Layout.NumObjectsOffset + (int32)sizeof(int32) });

		PredefinedStruct& T = AddPredef("TUObjectArray", ObjectArraySize, PtrSize);
		T.Properties = {
			IDA_MEMBER_AT("struct FUObjectItem*", "Objects",     Layout.ObjectsOffset,    PtrSize,       alignof(void*)),
			IDA_MEMBER_AT("int32",                "MaxElements", Layout.MaxObjectsOffset, sizeof(int32), alignof(int32)),
			IDA_MEMBER_AT("int32",                "NumElements", Layout.NumObjectsOffset, sizeof(int32), alignof(int32)),
		};
	}

	// TNameEntryArray: only when not using FNamePool
	if (Off::InSDK::Name::AppendNameToString == 0x0 && !Settings::Internal::bUseNamePool)
	{
		const int32 ChunkTableSize = Off::NameArray::NumElements / PtrSize;
		const int32 ChunkTableSizeBytes = ChunkTableSize * PtrSize;
		const int32 NameArraySize = ChunkTableSizeBytes + PtrSize;

		PredefinedStruct& T = AddPredef("TNameEntryArray", NameArraySize, PtrSize);
		T.Properties = {
			IDA_MEMBER_AT("void*", "Chunks",      0,                                            ChunkTableSizeBytes, alignof(void*)),
			IDA_MEMBER_AT("int32", "NumElements", ChunkTableSizeBytes,                          sizeof(int32),       alignof(int32)),
			IDA_MEMBER_AT("int32", "NumChunks",   ChunkTableSizeBytes + (int32)sizeof(int32),   sizeof(int32),       alignof(int32)),
		};
	}

	// FStructBaseChain: void** (1 ptr) + int32 slot (uint32 + trailing pad)
	if (Off::UStruct::StructBaseChain != -1)
	{
		PredefinedStruct& T = AddPredef("FStructBaseChain", PtrSize * 2, alignof(void*));
		T.Properties = {
			IDA_MEMBER_AT("void**", "StructBaseChainArray",          0,       PtrSize,       alignof(void*)),
			IDA_MEMBER_AT("int32",  "NumStructBasesInChainMinusOne", PtrSize, sizeof(int32), alignof(int32)),
		};
	}

	// FField: { void* VTable; FFieldClass* ClassPrivate; FFieldVariant Owner; FField* Next; FName Name; int32 ObjFlags; }
	if (Settings::Internal::bUseFProperty)
	{
		PredefinedStruct& T = AddPredef("FField", PtrSize * 4 + FNameSize + (int32)sizeof(int32), PtrSize);
		T.Properties = {
			IDA_MEMBER_AT("void*",          "VTable",       0,                       PtrSize,       alignof(void*)),
			IDA_MEMBER_AT("void*",          "ClassPrivate", PtrSize,                 PtrSize,       alignof(void*)),
			IDA_MEMBER_AT("void*",          "Owner",        PtrSize * 2,             PtrSize,       alignof(void*)),
			IDA_MEMBER_AT("struct FField*", "Next",         PtrSize * 3,             PtrSize,       alignof(void*)),
			IDA_MEMBER_AT("struct FName",   "Name",         PtrSize * 4,             FNameSize,     alignof(int32)),
			IDA_MEMBER_AT("int32",          "ObjFlags",     PtrSize * 4 + FNameSize, sizeof(int32), alignof(int32)),
		};
	}

	// FText
	AddPredef("FText", Off::InSDK::Text::TextSize, alignof(void*));

	for (const PredefinedStruct& Predef : Types)
		GenerateSingleStruct(StructWrapper(&Predef), StructData, NameData);

	return static_cast<uint32_t>(Types.size());
}

#undef IDA_MEMBER_AT

void IDAMappingGenerator::GenerateSingleMember(const PropertyWrapper& Member, std::stringstream& StructData, std::stringstream& NameData, int32 StructSize)
{
	IDAMappingsLayouts::Member MemberLayout;
	MemberLayout.Type = AddNameToData(NameData, GetIDACppType(Member, MemberLayout.bIsPointer));
	MemberLayout.Name = AddNameToData(NameData, Member.GetName());
	MemberLayout.Offset = Member.GetOffset();
	MemberLayout.Size = Member.GetSize();
	MemberLayout.ArrayDim = Member.GetArrayDim();
	MemberLayout.BitFieldBitCount = Member.IsBitField() ? Member.GetBitIndex() : 0xFF;

	if (MemberLayout.Offset + MemberLayout.Size > StructSize)
		MemberLayout.Size = (std::max)(0, StructSize - MemberLayout.Offset);

	WriteMemberToStream(StructData, MemberLayout);
}

void IDAMappingGenerator::GenerateSingleStruct(const StructWrapper& Struct, std::stringstream& StructData, std::stringstream& NameData)
{
	const StructWrapper Super = Struct.GetSuper();

	IDAMappingsLayouts::Struct StructLayout;
	StructLayout.Name = AddNameToData(NameData, Struct.GetUniqueName().first);
	StructLayout.SuperName = Super.IsValid() ? AddNameToData(NameData, Super.GetUniqueName().first) : IDAMappingsLayouts::InvalidStringOffset;
	StructLayout.Size = Struct.GetSize();
	StructLayout.Alignment = Struct.GetAlignment();

	const MemberManager Members = Struct.GetMembers();

	StructLayout.NumMembers = 0;

	for (const PropertyWrapper& Member : Members.IterateMembers())
	{
		if (!Member.IsStatic() && !Member.IsZeroSizedMember())
			StructLayout.NumMembers++;
	}

	WriteStructToStream(StructData, StructLayout);

	for (const PropertyWrapper& Member : Members.IterateMembers())
	{
		if (Member.IsStatic() || Member.IsZeroSizedMember())
			continue;

		GenerateSingleMember(Member, StructData, NameData, StructLayout.Size);
	}
}

void IDAMappingGenerator::GenerateSingleEnum(const EnumWrapper& Enum, std::stringstream& EnumData, std::stringstream& NameData)
{
	IDAMappingsLayouts::Enum EnumLayout;
	EnumLayout.Name = AddNameToData(NameData, Enum.GetUniqueName().first);
	EnumLayout.UnderlyingTypeSizeBytes = Enum.GetUnderlyingTypeSize();
	EnumLayout.NumValues = Enum.GetNumMembers();

	WriteEnumToStream(EnumData, EnumLayout);

	for (EnumCollisionInfo Member : Enum.GetMembers())
	{
		IDAMappingsLayouts::EnumValue ValueLayout;
		ValueLayout.Name = AddNameToData(NameData, Member.GetUniqueName());
		ValueLayout.Value = static_cast<int64_t>(Member.GetValue());

		WriteToStream(EnumData, ValueLayout);
	}
}

bool IDAMappingGenerator::GenerateVTableName(std::stringstream& VTableData, std::stringstream& NameData, UEClass Class)
{
	if (!IsCurrentIDAObject(Class))
		return false;

	const int32 ClassIndex = Class.GetIndex();
	if (ClassIndex < 0 || !StructManager::GetStructInfos().contains(ClassIndex))
		return false;

	UEObject DefaultObject{};
	void* Vft = nullptr;
	if (!TryGetCurrentClassDefaultObject(Class, DefaultObject) ||
		!TryGetCurrentIDAObjectVft(DefaultObject, Vft))
	{
		return false;
	}

	const UEClass Super = Class.GetSuper().Cast<UEClass>();
	if (Super && IsCurrentIDAObject(Super) && StructManager::GetStructInfos().contains(Super.GetIndex()))
	{
		UEObject SuperDefaultObject{};
		void* SuperVft = nullptr;
		if (TryGetCurrentClassDefaultObject(Super, SuperDefaultObject) &&
			TryGetCurrentIDAObjectVft(SuperDefaultObject, SuperVft) &&
			Vft == SuperVft)
		{
			return false;
		}
	}

	IDAMappingsLayouts::NamedVTable Variable;
	Variable.Name = AddNameToData(NameData, Class.GetCppName() + "_VFT");
	Variable.VTableOffset = static_cast<IDAMappingsLayouts::OffsetType>(Platform::GetOffset(Vft));
	Variable.SuperVTableOffset = IDAMappingsLayouts::InvalidStringOffset;

	WriteNamedVTableToStream(VTableData, Variable);

	return true;
}

std::string IDAMappingGenerator::BuildExecFuncSignature(UEFunction Func)
{
	std::string ReturnType = "void";
	bool bReturnIsPtr = false;
	std::string ParamsEnc;

	const StructWrapper FuncAsStruct(Func);
	const MemberManager FuncParams = FuncAsStruct.GetMembers();

	for (const PropertyWrapper& Param : FuncParams.IterateMembers())
	{
		if (!Param.HasPropertyFlags(EPropertyFlags::Parm))
			continue;

		bool bParamIsPtr = false;
		const std::string ParamType = GetIDACppType(Param, bParamIsPtr);

		if (Param.IsReturnParam())
		{
			ReturnType = ParamType;
			bReturnIsPtr = bParamIsPtr;
			continue;
		}

		if (Param.HasPropertyFlags(EPropertyFlags::OutParm) || Param.HasPropertyFlags(EPropertyFlags::ReferenceParm))
			bParamIsPtr = true;

		ParamsEnc += '\x1e' + ParamType
				   + '\x1f' + Param.GetName()
				   + '\x1f' + (bParamIsPtr ? '1' : '0')
				   + '\x1f' + std::to_string(Param.GetArrayDim());
	}

	const bool bIsStatic = Func.HasFlags(EFunctionFlags::Static);
	const std::string ReturnEnc = ReturnType
					   + '\x1f' + (bReturnIsPtr ? '1' : '0')
					   + '\x1f' + (bIsStatic ? '1' : '0');

	return ReturnEnc + ParamsEnc;
}

void IDAMappingGenerator::GenerateClassFunctions(std::stringstream& ExecFuncData, std::stringstream& NameData, UEClass Class)
{
	static std::unordered_map<uint32, std::string> Funcs;

	if (!IsCurrentIDAObject(Class))
		return;

	const int32 ClassIndex = Class.GetIndex();
	if (ClassIndex < 0 || !StructManager::GetStructInfos().contains(ClassIndex))
	{
		Generator::ReportProgress(
			"IDA mappings: skipping class without struct metadata index=" +
			std::to_string(ClassIndex));
		return;
	}

	StructWrapper WrappedClass(Class);
	MemberManager Members = WrappedClass.GetMembers();
	for (const FunctionWrapper WrappedFunc : Members.IterateFunctions())
	{
		if (WrappedFunc.IsPredefined())
			continue;

		const UEFunction Func = WrappedFunc.GetUnrealFunction();
		if (!IsCurrentIDAObject(Func))
			continue;

		const int32 FunctionIndex = Func.GetIndex();
		EClassCastFlags FunctionCastFlags{};
		if (FunctionIndex < 0 || !StructManager::GetStructInfos().contains(FunctionIndex) ||
			!TryGetCurrentIDAObjectCastFlags(Func, FunctionCastFlags) ||
			!(FunctionCastFlags & EClassCastFlags::Function))
		{
			Generator::ReportProgress(
				"IDA mappings: skipping function without struct metadata owner=" +
				std::to_string(ClassIndex) + " function=" +
				std::to_string(FunctionIndex));
			continue;
		}

		if (!WrappedFunc.HasFunctionFlag(EFunctionFlags::Native))
			continue;

		void* ExecFunction = nullptr;
		if (!TryGetCurrentFunctionExec(Func, ExecFunction))
			continue;

		const std::string MangledName = MangleUFunctionName(Class.GetCppName(), Func.GetValidName());
		const uint32 Offset = static_cast<uint32>(Platform::GetOffset(ExecFunction));

		auto [It, bInserted] = Funcs.emplace(Offset, Func.GetFullName());

		if (!bInserted)
			continue;

		IDAMappingsLayouts::ExecFunc ExecFunc;
		ExecFunc.MangledName = AddNameToData(NameData, MangledName);
		ExecFunc.UnmangledName = AddNameToData(NameData, GetStructPrefixedName(WrappedClass) + "::" + WrappedFunc.GetName());
		ExecFunc.OffsetRelativeToImagebase = Offset;
		ExecFunc.FallbackCppSignatureInfo = AddNameToData(NameData, BuildExecFuncSignature(Func));

		ExecFunc.CppTypeSignature = AddNameToData(NameData, GenerateFunctionDeclarationForIDA(WrappedClass, WrappedFunc));

		WriteExecFunctionToStream(ExecFuncData, ExecFunc);
	}
}

uint32 IDAMappingGenerator::GenerateInternalEnums(std::stringstream& EnumData, std::stringstream& NameData)
{
	struct EnumValueDef { const char* Name; int64_t Value; };
	struct EnumDef { const char* Name; uint8_t UnderlyingSize; std::vector<EnumValueDef> Values; };

	#define E(EnumType, Name) { #Name, static_cast<int64_t>(EnumType::Name) }

	std::vector<EnumDef> Enums;

	Enums.push_back({ "EObjectFlags", sizeof(EObjectFlags), {
		E(EObjectFlags, NoFlags), E(EObjectFlags, Public), E(EObjectFlags, Standalone),
		E(EObjectFlags, MarkAsNative), E(EObjectFlags, Transactional), E(EObjectFlags, ClassDefaultObject),
		E(EObjectFlags, ArchetypeObject), E(EObjectFlags, Transient), E(EObjectFlags, MarkAsRootSet),
		E(EObjectFlags, TagGarbageTemp), E(EObjectFlags, NeedInitialization), E(EObjectFlags, NeedLoad),
		E(EObjectFlags, KeepForCooker), E(EObjectFlags, NeedPostLoad), E(EObjectFlags, NeedPostLoadSubobjects),
		E(EObjectFlags, NewerVersionExists), E(EObjectFlags, BeginDestroyed), E(EObjectFlags, FinishDestroyed),
		E(EObjectFlags, BeingRegenerated), E(EObjectFlags, DefaultSubObject), E(EObjectFlags, WasLoaded),
		E(EObjectFlags, TextExportTransient), E(EObjectFlags, LoadCompleted),
		E(EObjectFlags, InheritableComponentTemplate), E(EObjectFlags, DuplicateTransient),
		E(EObjectFlags, StrongRefOnFrame), E(EObjectFlags, NonPIEDuplicateTransient),
		E(EObjectFlags, Dynamic), E(EObjectFlags, WillBeLoaded),
	}});

	Enums.push_back({ "EFunctionFlags", sizeof(EFunctionFlags), {
		E(EFunctionFlags, None), E(EFunctionFlags, Final), E(EFunctionFlags, RequiredAPI),
		E(EFunctionFlags, BlueprintAuthorityOnly), E(EFunctionFlags, BlueprintCosmetic),
		E(EFunctionFlags, Net), E(EFunctionFlags, NetReliable), E(EFunctionFlags, NetRequest),
		E(EFunctionFlags, Exec), E(EFunctionFlags, Native), E(EFunctionFlags, Event),
		E(EFunctionFlags, NetResponse), E(EFunctionFlags, Static), E(EFunctionFlags, NetMulticast),
		E(EFunctionFlags, UbergraphFunction), E(EFunctionFlags, MulticastDelegate),
		E(EFunctionFlags, Public), E(EFunctionFlags, Private), E(EFunctionFlags, Protected),
		E(EFunctionFlags, Delegate), E(EFunctionFlags, NetServer), E(EFunctionFlags, HasOutParms),
		E(EFunctionFlags, HasDefaults), E(EFunctionFlags, NetClient), E(EFunctionFlags, DLLImport),
		E(EFunctionFlags, BlueprintCallable), E(EFunctionFlags, BlueprintEvent),
		E(EFunctionFlags, BlueprintPure), E(EFunctionFlags, EditorOnly),
		E(EFunctionFlags, Const), E(EFunctionFlags, NetValidate), E(EFunctionFlags, AllFlags),
	}});

	Enums.push_back({ "EClassCastFlags", sizeof(EClassCastFlags), {
		E(EClassCastFlags, None), E(EClassCastFlags, Field), E(EClassCastFlags, Int8Property),
		E(EClassCastFlags, Enum), E(EClassCastFlags, Struct), E(EClassCastFlags, ScriptStruct),
		E(EClassCastFlags, Class), E(EClassCastFlags, ByteProperty), E(EClassCastFlags, IntProperty),
		E(EClassCastFlags, FloatProperty), E(EClassCastFlags, UInt64Property),
		E(EClassCastFlags, ClassProperty), E(EClassCastFlags, UInt32Property),
		E(EClassCastFlags, InterfaceProperty), E(EClassCastFlags, NameProperty),
		E(EClassCastFlags, StrProperty), E(EClassCastFlags, Property),
		E(EClassCastFlags, ObjectProperty), E(EClassCastFlags, BoolProperty),
		E(EClassCastFlags, UInt16Property), E(EClassCastFlags, Function),
		E(EClassCastFlags, StructProperty), E(EClassCastFlags, ArrayProperty),
		E(EClassCastFlags, Int64Property), E(EClassCastFlags, DelegateProperty),
		E(EClassCastFlags, NumericProperty), E(EClassCastFlags, MulticastDelegateProperty),
		E(EClassCastFlags, ObjectPropertyBase), E(EClassCastFlags, WeakObjectProperty),
		E(EClassCastFlags, LazyObjectProperty), E(EClassCastFlags, SoftObjectProperty),
		E(EClassCastFlags, TextProperty), E(EClassCastFlags, Int16Property),
		E(EClassCastFlags, DoubleProperty), E(EClassCastFlags, SoftClassProperty),
		E(EClassCastFlags, Package), E(EClassCastFlags, Level),
		E(EClassCastFlags, Actor), E(EClassCastFlags, PlayerController),
		E(EClassCastFlags, Pawn), E(EClassCastFlags, SceneComponent),
		E(EClassCastFlags, PrimitiveComponent), E(EClassCastFlags, SkinnedMeshComponent),
		E(EClassCastFlags, SkeletalMeshComponent), E(EClassCastFlags, Blueprint),
		E(EClassCastFlags, DelegateFunction), E(EClassCastFlags, StaticMeshComponent),
		E(EClassCastFlags, MapProperty), E(EClassCastFlags, SetProperty),
		E(EClassCastFlags, EnumProperty), E(EClassCastFlags, SparseDelegateFunction),
		E(EClassCastFlags, MulticastInlineDelegateProperty),
		E(EClassCastFlags, MulticastSparseDelegateProperty),
		E(EClassCastFlags, FieldPathProperty),
	}});

	#undef E

	for (const auto& Enum : Enums)
	{
		IDAMappingsLayouts::Enum EnumLayout;
		EnumLayout.Name = AddNameToData(NameData, Enum.Name);
		EnumLayout.UnderlyingTypeSizeBytes = Enum.UnderlyingSize;
		EnumLayout.NumValues = static_cast<int32_t>(Enum.Values.size());

		WriteEnumToStream(EnumData, EnumLayout);

		for (const auto& Value : Enum.Values)
		{
			IDAMappingsLayouts::EnumValue ValueLayout;
			ValueLayout.Name = AddNameToData(NameData, Value.Name);
			ValueLayout.Value = Value.Value;

			WriteToStream(EnumData, ValueLayout);
		}
	}

	return static_cast<uint32_t>(Enums.size());
}

void IDAMappingGenerator::Generate()
{
	std::stringstream NameData;
	std::stringstream EnumData;
	std::stringstream StructData;
	std::stringstream VTableData;
	std::stringstream ExecFuncData;
	std::stringstream NamedVarData;

	uint32_t NumEnums = 0;
	uint32_t NumStructs = 0;
	uint32_t NumVTables = 0;

	Generator::ReportProgress("IDA mappings: internal enums");
	// Generate internal engine enums (EObjectFlags, EFunctionFlags, EClassCastFlags) before reflected enums
	NumEnums += GenerateInternalEnums(EnumData, NameData);

	Generator::ReportProgress("IDA mappings: predefined types");
	// Generate known UE types (TArray, FString, FName, etc.) before reflected structs
	NumStructs += GeneratePredefinedTypes(StructData, NameData);

	Generator::ReportProgress("IDA mappings: reflected packages");
	const int32 TotalPackages = static_cast<int32>(PackageManager::GetPackageInfos().size());
	int32 ProcessedPackages = 0;
	// Generate enums and structs from packages
	for (PackageInfoHandle Package : PackageManager::IterateOverPackageInfos())
	{
		++ProcessedPackages;
		if (ProcessedPackages == 1 || (ProcessedPackages % 0x40) == 0 || ProcessedPackages == TotalPackages)
		{
			Generator::ReportProgress(
				"IDA mappings: reflected package " + std::to_string(ProcessedPackages) + "/" +
				std::to_string(TotalPackages));
		}

		if (Package.IsEmpty())
			continue;

		if (Package.HasEnums())
		{
			for (int32 EnumIdx : Package.GetEnums())
			{
				if (!EnumManager::GetEnumInfos().contains(EnumIdx))
					continue;

				const UEObject EnumObject = ObjectArray::GetByIndex(EnumIdx);
				EClassCastFlags CastFlags{};
				if (!TryGetCurrentIDAObjectCastFlags(EnumObject, CastFlags) ||
					!(CastFlags & EClassCastFlags::Enum))
				{
					continue;
				}

				GenerateSingleEnum(EnumObject.Cast<UEEnum>(), EnumData, NameData);
				NumEnums++;
			}
		}

		if (Package.HasStructs())
		{
			const DependencyManager& Structs = Package.GetSortedStructs();

			Structs.VisitAllNodesWithCallback([&](int32 Index) -> void
			{
				if (!StructManager::GetStructInfos().contains(Index))
				{
					Generator::ReportProgress(
						"IDA mappings: skipping struct without metadata index=" +
						std::to_string(Index));
					return;
				}

				const UEObject StructObject = ObjectArray::GetByIndex(Index);
				EClassCastFlags CastFlags{};
				if (!TryGetCurrentIDAObjectCastFlags(StructObject, CastFlags) ||
					!(CastFlags & EClassCastFlags::Struct))
				{
					return;
				}

				GenerateSingleStruct(StructObject.Cast<UEStruct>(), StructData, NameData);
				NumStructs++;
			});
		}

		if (Package.HasClasses())
		{
			const DependencyManager& Classes = Package.GetSortedClasses();

			Classes.VisitAllNodesWithCallback([&](int32 Index) -> void
			{
				if (!StructManager::GetStructInfos().contains(Index))
				{
					Generator::ReportProgress(
						"IDA mappings: skipping class without metadata index=" +
						std::to_string(Index));
					return;
				}

				const UEObject ClassObject = ObjectArray::GetByIndex(Index);
				EClassCastFlags CastFlags{};
				if (!TryGetCurrentIDAObjectCastFlags(ClassObject, CastFlags) ||
					!(CastFlags & EClassCastFlags::Class))
				{
					return;
				}

				GenerateSingleStruct(ClassObject.Cast<UEStruct>(), StructData, NameData);
				NumStructs++;
			});
		}
	}

	Generator::ReportProgress("IDA mappings: validated class symbols");
	const StructManager::OverrideMapType& StructInfos = StructManager::GetStructInfos();
	const int32 TotalStructInfos = static_cast<int32>(StructInfos.size());
	int32 ProcessedStructInfos = 0;
	int32 AcceptedClasses = 0;

	// Classes are rooted and already validated by StructManager. Avoid rescanning
	// every late UObject/CDO from the original UEVR snapshot after the long SDK pass.
	for (const auto& [Index, Info] : StructInfos)
	{
		(void)Info;
		++ProcessedStructInfos;
		if (ProcessedStructInfos == 1 || (ProcessedStructInfos % 0x400) == 0 || ProcessedStructInfos == TotalStructInfos)
		{
			Generator::ReportProgress(
				"IDA mappings: class metadata " + std::to_string(ProcessedStructInfos) + "/" +
				std::to_string(TotalStructInfos));
		}

		const UEObject Object = ObjectArray::GetByIndex(Index);
		EClassCastFlags CastFlags{};
		if (!TryGetCurrentIDAObjectCastFlags(Object, CastFlags) ||
			!(CastFlags & EClassCastFlags::Class))
			continue;

		const UEClass Class = Object.Cast<UEClass>();
		if (GenerateVTableName(VTableData, NameData, Class))
			NumVTables++;

		GenerateClassFunctions(ExecFuncData, NameData, Class);
		++AcceptedClasses;
	}

	Generator::ReportProgress("IDA mappings: class symbols complete: " + std::to_string(AcceptedClasses) + " classes");

	// Generate named variables (GObjects, GNames)
	uint32_t NumGlobalSymbols = 0;

	auto WriteNamedVar = [&](IDAMappingsLayouts::OffsetType VarOffset, const std::string& TypeStr, const std::string& NameStr)
	{
		IDAMappingsLayouts::NamedVariable Var{};
		Var.VariableOffset = VarOffset;
		Var.Type = AddNameToData(NameData, TypeStr);
		Var.Name = AddNameToData(NameData, NameStr);
		IDAMappingGenerator::WriteNamedVar(NamedVarData, Var);
		NumGlobalSymbols++;
	};

	WriteNamedVar(static_cast<IDAMappingsLayouts::OffsetType>(Off::InSDK::ObjArray::GObjects), "TUObjectArray", "GObjects");

	const char* TypeName = Settings::Internal::bUseNamePool ? "TNameEntryArray" : "FNamePool";
	WriteNamedVar(static_cast<IDAMappingsLayouts::OffsetType>(Off::InSDK::NameArray::GNames), TypeName, "GNames");

	if (Off::InSDK::World::GWorld != 0x0)
		WriteNamedVar(static_cast<IDAMappingsLayouts::OffsetType>(Off::InSDK::World::GWorld), "UWorld*", "GWorld");

	if (Off::InSDK::ProcessEvent::PEOffset != 0x0)
		WriteNamedVar(static_cast<IDAMappingsLayouts::OffsetType>(Off::InSDK::ProcessEvent::PEOffset),
			"void __fastcall (*)(UObject *This, UFunction *Function, void *Params);", "UObject::ProcessEvent");

	if (Off::InSDK::Name::AppendNameToString != 0x0)
	{
		const char* FuncName = Off::InSDK::Name::bIsUsingAppendStringOverToString ? "FName::AppendString" : "FName::ToString";
		const char* FuncType = Off::InSDK::Name::bIsUsingAppendStringOverToString
			? "void __fastcall (*)(const FName *This, FString *OutString);"
			: "FString* __fastcall (*)(const FName *This) const;";

		WriteNamedVar(static_cast<IDAMappingsLayouts::OffsetType>(Off::InSDK::Name::AppendNameToString), FuncType, FuncName);
	}

	if (Off::InSDK::Name::GetNameEntryFromName != 0x0)
		WriteNamedVar(static_cast<IDAMappingsLayouts::OffsetType>(Off::InSDK::Name::GetNameEntryFromName), "void*", "FName::GetNameEntryFromName");

	Generator::ReportProgress("IDA mappings: serializing output");
	// Get section data as strings
	const std::string NameDataStr = NameData.str();
	const std::string EnumDataStr = EnumData.str();
	const std::string StructDataStr = StructData.str();
	const std::string ExecFuncDataStr = ExecFuncData.str();
	const std::string NamedVarDataStr = NamedVarData.str();
	const std::string VTableDataStr = VTableData.str();

	const uint32_t NumExecFunctions = static_cast<uint32_t>(ExecFuncDataStr.size() / sizeof(IDAMappingsLayouts::ExecFunc));

	// Build header with section offsets
	IDAMappingsLayouts::IDAMappingsHeader Header{};
	Header.Magic = IDAMappingsLayouts::FileMagic;
	Header.Version = IDAMappingsLayouts::EIDAMappingsVersion::WithExecSignatures;
	Header.Reserved = 0;

	uint32_t CurrentOffset = sizeof(IDAMappingsLayouts::IDAMappingsHeader);

	Header.StringDataSizeBytes = static_cast<uint32_t>(NameDataStr.size());
	Header.StringDataOffset = CurrentOffset;
	CurrentOffset += Header.StringDataSizeBytes;

	Header.NumEnums = NumEnums;
	Header.EnumDataOffset = CurrentOffset;
	CurrentOffset += static_cast<uint32_t>(EnumDataStr.size());

	Header.NumStructs = NumStructs;
	Header.StructDataOffset = CurrentOffset;
	CurrentOffset += static_cast<uint32_t>(StructDataStr.size());

	Header.NumGlobalSymbols = NumGlobalSymbols;
	Header.GlobalSymbolDataOffset = CurrentOffset;
	CurrentOffset += static_cast<uint32_t>(NamedVarDataStr.size());

	Header.NumVTables = NumVTables;
	Header.VTableDataOffset = CurrentOffset;
	CurrentOffset += static_cast<uint32_t>(VTableDataStr.size());

	Header.NumExecFunctions = NumExecFunctions;
	Header.ExecFunctionDataOffset = CurrentOffset;
	CurrentOffset += static_cast<uint32_t>(ExecFuncDataStr.size());

	// Write to file
	std::string MappingsFileName = (Settings::Generator::GameVersion + '-' + Settings::Generator::GameName + ".idmap");

	FileNameHelper::MakeValidFileName(MappingsFileName);

	StreamType IDAMappingsFile(MainFolder / MappingsFileName, std::ios::binary);

	// Header
	WriteToStream(IDAMappingsFile, Header);

	// Sections in order: Strings, Enums, Structs, GlobalSymbols, VTables, ExecFunctions
	IDAMappingsFile.write(NameDataStr.data(), NameDataStr.size());
	IDAMappingsFile.write(EnumDataStr.data(), EnumDataStr.size());
	IDAMappingsFile.write(StructDataStr.data(), StructDataStr.size());
	IDAMappingsFile.write(NamedVarDataStr.data(), NamedVarDataStr.size());
	IDAMappingsFile.write(VTableDataStr.data(), VTableDataStr.size());
	IDAMappingsFile.write(ExecFuncDataStr.data(), ExecFuncDataStr.size());
	Generator::ReportProgress("IDA mappings: output written");
}
