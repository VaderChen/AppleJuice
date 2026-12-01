/* 類別名稱、MSVC 型別名稱、直接基底及 WinRT 類別名稱。屬性另列顯示字串及雜湊。 */
CX_BASE(Object, "Object@Platform@@", Object, L"Platform.Object")
CX_BASE(ValueType, "ValueType@Platform@@", Object, L"Platform.ValueType")
CX_BASE(Enum, "Enum@Platform@@", ValueType, L"Platform.Enum")
CX_BASE(Delegate, "Delegate@Platform@@", Object, L"Platform.Delegate")
CX_ATTRIBUTE(Attribute, "Attribute@Metadata@Platform@@", Object, L"Platform.Metadata.Attribute", L"Platform.Attribute", 0)
CX_ATTRIBUTE(STAThreadAttribute, "STAThreadAttribute@Platform@@", Attribute, L"Platform.STAThreadAttribute", L"Platform.STAThreadAttribute", 0)
CX_ATTRIBUTE(MTAThreadAttribute, "MTAThreadAttribute@Platform@@", Attribute, L"Platform.MTAThreadAttribute", L"Platform::MTAThreadAttribute", 1)
CX_ATTRIBUTE(OnePhaseConstructedAttribute, "OnePhaseConstructedAttribute@CompilerServices@Runtime@Platform@@", Attribute, L"Platform.Runtime.CompilerServices.OnePhaseConstructedAttribute", L"Platform.Runtime.CompilerServices.OnePhaseConstructedAttribute", 1)
