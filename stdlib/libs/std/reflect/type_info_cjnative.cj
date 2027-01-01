/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

package std.reflect

import std.collection.*
import std.sync.*

@When[arch == "x86_64" || arch == "aarch64"]
const UUID_OFFSET: Int64 = 24
@When[arch != "x86_64" && arch != "aarch64"]
const UUID_OFFSET: Int64 = 16
let TYPE_INFO_CREATE_LOCK = Mutex()

class TypeTemplate {
    protected let _info: CPointer<Unit>
    init(info: CPointer<Unit>) {
        _info = info
    }

    static func get(typeinfoName: String): TypeTemplate {
        if (typeinfoName.contains("\0")) {
            throw InfoNotFoundException("TypeInfo '${typeinfoName}' not found.")
        }
        let replacedName = typeinfoName.replace("::", "/")
        let name = if (replacedName.contains(".")) {
            unsafe { LibC.mallocCString(replacedName) }
        } else {
            unsafe { LibC.mallocCString("std.core." + replacedName) }
        }
        let info = getTypeTemplate(name.getChars())
        unsafe { LibC.free(name) }
        TypeTemplate(info)
    }

    prop info: CPointer<Unit> {
        get() {
            _info
        }
    }
}

class TypeTemplateParser {
    var templates = ArrayList<String>()
    var data = ArrayList<ArrayList<String>>()
    var map = HashMap<String, CPointer<Unit>>()
    func parse(string: String): TypeInfo {
        let name = unsafe { string.rawData() }
        var idx = 0
        while (idx < name.size && name[idx] != b'<') {
            idx += 1
        }
        let templateName = String.fromUtf8(name[0..idx]).trimAscii()
        parseGenericString(name, idx + 1, name.size, templateName)
        for (i in 0..templates.size) {
            let tt = templates[i]
            let template = TypeTemplate.get(tt)
            if (template._info.isNull() || data.size <= i) {
                throw InfoNotFoundException("TypeInfo '${string}' not found.")
            }
            let genericParams = ArrayList<CPointer<Unit>>(data[i].size) {
                j =>
                    let typeStr = data[i][j]
                    if (typeStr.contains("<")) {
                        map.get(typeStr) ?? throw InfoNotFoundException("TypeInfo '${typeStr}' not found.")
                    } else {
                        TypeInfo.get(typeStr)._info
                    }
            }
            let info = getOrCreateTypeInfoForReflect(template.info, genericParams.toArray())
            if (info.isNull()) {
                throw InfoNotFoundException("Cannot find '${tt}'.")
            }
            let qualifiedName = tt + "<" + String.join(data[i].toArray(), delimiter: ",") + ">"
            map.add(qualifiedName, info)

            if (i == templates.size - 1) {
                return TypeInfo.getOrCreate(info)
            }
        }
        throw InfoNotFoundException("Cannot find '${name}'.")
    }

    func parseGenericString(name: Array<Byte>, begin: Int64, end: Int64, templateName: String): Int64 {
        if (begin >= end) {
            return end
        }
        var strs: ArrayList<String> = ArrayList<String>()
        var start = begin
        var idx = begin
        var parenDepth = 0
        while (idx < end) {
            if (name[idx] == b'(') {
                parenDepth++
            } else if (name[idx] == b')') {
                if (parenDepth > 0) {
                    parenDepth--
                }
            } else if (name[idx] == b'<') {
                let nestedTemplateName = String.fromUtf8(name[start..idx]).trimAscii()
                idx = parseGenericString(name, idx + 1, end, nestedTemplateName)
            } else if (name[idx] == b'>' && (idx == begin || name[idx - 1] != b'-')) {
                strs.add(String.fromUtf8(name[start..idx]).trimAscii())
                templates.add(templateName)
                data.add(strs)
                return idx
            } else if (name[idx] == b',' && parenDepth == 0) {
                strs.add(String.fromUtf8(name[start..idx]).trimAscii())
                start = idx + 1
            }
            idx += 1
        }
        return end
    }
}

class InheritedAndExtendedMembers {}

class ReflectName {
    ReflectName(let value: String) {}
}

class ReflectBox<T> {
    ReflectBox(let value: T) {}
}

class TypeMemo {
    TypeMemo(let uuid: Int32, let info: TypeInfo) {}
}

// Publish related views together. In particular a caller asking for constructors
// must see the same scan as a caller asking for properties or functions.
class InstanceMembers {
    InstanceMembers(let functions: ReflectArray<InstanceFunctionInfo>, let properties: Collection<InstancePropertyInfo>,
        let constructors: Collection<ConstructorInfo>) {}
}

class StaticMembers {
    StaticMembers(let functions: ReflectArray<StaticFunctionInfo>, let properties: Collection<StaticPropertyInfo>) {}
}

// Reflection exposes some cached arrays as collections. Keep their concrete
// storage for indexed traversal and never cache a result of searching them:
// callers can downcast and modify the arrays.
class ReflectArray<T> {
    let view: Collection<T>
    ReflectArray(let items: Array<T>) {
        view = items
    }
}

// These slots only transition from None to Some. Build outside the lock so
// recursive metadata lookups and annotation initialization cannot deadlock.
func publish<T>(slot: AtomicOptionReference<T>, value: T): T where T <: Object {
    if (slot.compareAndSwap(None, Some(value))) {
        return value
    }
    return slot.load().getOrThrow()
}

func getOrPublish<T>(slot: AtomicOptionReference<T>, load: () -> T): T where T <: Object {
    if (let Some(cached) <- slot.load()) {
        return cached
    }
    return publish(slot, load())
}

func getOrPublishBox<T>(slot: AtomicOptionReference<ReflectBox<T>>, load: () -> T): T {
    if (let Some(cached) <- slot.load()) {
        return cached.value
    }
    return publish(slot, ReflectBox(load())).value
}

/**
 * Contains the reflective information that is common for classes, interfaces, structs and primitive types.
 */
sealed abstract class TypeInfo <: Equatable<TypeInfo> & Hashable & ToString {
    private static let CACHE = HashMap<String, TypeInfo>()
    // Only writers holding TYPE_INFO_CREATE_LOCK update the maps and hot slots.
    // A slot collision falls back to the maps. A hit still checks the live UUID.
    // UUID zero is never cached. As before, metadata must stay loaded
    // for the entire call. A wrapper does not keep its image loaded.
    private static let PTR_MEMO = HashMap<UIntNative, TypeMemo>()
    private static let HOT = Array(256, {_ => AtomicOptionReference<TypeMemo>(None)})

    private static func hotSlot(key: UIntNative): AtomicOptionReference<TypeMemo> {
        HOT[Int64((key >> 4) & 255)]
    }

    // this is a pointer to type metadata
    protected let _info: CPointer<Unit>
    let _qualifiedName = AtomicOptionReference<ReflectName>(None)
    let _name = AtomicOptionReference<ReflectName>(None)

    let _members = AtomicOptionReference<InstanceMembers>(None)
    let _staticMembers = AtomicOptionReference<StaticMembers>(None)

    let _annotations = AtomicOptionReference<ReflectArray<Annotation>>(None)
    let _superInterfaces = AtomicOptionReference<ReflectArray<InterfaceTypeInfo>>(None)
    let _modifiers = AtomicOptionReference<ReflectBox<Collection<ModifierInfo>>>(None)
    var typeTemplate: TypeTemplate = TypeTemplate(CPointer<Unit>())
    var genericParams: Array<TypeInfo> = Array<TypeInfo>()

    var _inheritedAndExtendedMembers: InheritedAndExtendedMembers = InheritedAndExtendedMembers()

    var _replacedName: Option<String> = None

    init(cp: CPointer<Unit>) {
        _info = cp
    }

    /**
     * Creates the certain type info by generic type T.
     */
    public static func of<T>(): TypeInfo {
        getOrCreate(getTypeByMangledName<T>())
    }

    /**
     * Creates the certain type info for incoming instance with 'Any' type.
     */
    public static func of(a: Any): TypeInfo {
        var ti = getTypeForAny(a)
        if ((isEnum(ti) || isFunction(ti)) && let sti <- getSuperTypeInfo(ti)) {
            if (!sti.isNull()) {
                ti = sti
            }
        }
        getOrCreate(ti)
    }

    /**
     * Creates the class type info for incoming instance with 'Object' type.
     */
    @Deprecated[message: "Use 'ClassTypeInfo.of(Object)' instead."]
    public static func of(a: Object): ClassTypeInfo {
        ClassTypeInfo.of(a)
    }

    /**
     * Searches and creates the certain type info by incoming qualified name.
     * If no corresponding type information for incoming qualified name is found, the exception is thrown.
     */
    public static func get(qualifiedName: String): TypeInfo {
        if (qualifiedName.contains("\0") || qualifiedName.contains("/")) {
            throw InfoNotFoundException("TypeInfo '${qualifiedName}' not found.")
        }
        // Resolve against the current loader before consulting a wrapper cache.
        // A name alone does not identify a load generation, even without address reuse.
        let name = normalize(qualifiedName)
        return if (!name.contains("<")) {
            let (_, typeInfoPointer) = getInfoPointerByQualifiedName(name.replace("::", "/"))
            getOrCreate(typeInfoPointer)
        } else {
            TypeTemplateParser().parse(name.replace("std.core.", ""))
        }
    }

    private static func stripStdCorePrefix(name: String): String {
        const prefix = "std.core."
        if (!name.contains(prefix)) {
            return name
        }

        let bytes = unsafe { name.rawData() }
        let prefixBytes = unsafe { prefix.rawData() }
        var out = ArrayList<Byte>()
        var idx: Int64 = 0
        while (idx < bytes.size) {
            if (hasPrefixAt(bytes, idx, prefixBytes) && (idx == 0 || isStdCoreBoundary(bytes[idx - 1]))) {
                idx += prefixBytes.size
                continue
            }
            out.add(bytes[idx])
            idx += 1
        }
        return String.fromUtf8(out.toArray())
    }

    private static func hasPrefixAt(bytes: Array<Byte>, start: Int64, prefix: Array<Byte>): Bool {
        if (start + prefix.size > bytes.size) {
            return false
        }
        var offset: Int64 = 0
        while (offset < prefix.size) {
            if (bytes[start + offset] != prefix[offset]) {
                return false
            }
            offset += 1
        }
        return true
    }

    private static func isStdCoreBoundary(ch: Byte): Bool {
        match (ch) {
            case b'<' => true
            case b'>' => true
            case b',' => true
            case b' ' => true
            case b'(' => true
            case b')' => true
            case b'[' => true
            case b']' => true
            case b':' => true
            case _ => false
        }
    }

    private static func hasTrailingGenericInput(name: String): Bool {
        let bytes = unsafe { name.rawData() }
        var depth = 0
        var closed = false
        var idx = 0
        while (idx < bytes.size) {
            let ch = bytes[idx]
            if (ch == b'<') {
                if (closed) {
                    return true
                }
                depth += 1
            } else if (ch == b'>') {
                if (idx > 0 && bytes[idx - 1] == b'-') {
                    idx += 1
                    continue
                }
                if (depth > 0) {
                    depth -= 1
                    if (depth == 0) {
                        closed = true
                    }
                } else {
                    return true
                }
            } else if (closed && !ch.isAsciiWhiteSpace()) {
                return true
            }
            idx += 1
        }
        return depth != 0
    }

    private static func normalize(qualifiedName: String): String {
        let (isPrimitive, _, _) = checkPrimitive(qualifiedName)
        // 1. primitive type should use mangled name to find type
        // 2. qualifiedName in std.core should omits prefix, but runtime need it, must complete qualifiedName here
        let stripedName = qualifiedName.replace(" ", "")
        let hasPrefix = stripedName.contains(".")
        let isGeneric = qualifiedName.contains("<")
        match ((isPrimitive, hasPrefix, isGeneric)) {
            case (true, _, _) => unsafe { stripedName }
            case (_, _, true) =>
                if (hasTrailingGenericInput(stripedName)) {
                    throw IllegalArgumentException("TypeInfo '${qualifiedName}' not found.")
                }
                unsafe { parseGeneric(stripedName) }
            case (_, false, _) => unsafe { "std.core.${stripedName}" }
            case _ => unsafe { stripedName }
        }
    }

    private static func getInfoPointerByQualifiedName(qualifiedName: String): (String, CPointer<Unit>) {
        if (qualifiedName.contains("\0")) {
            throw InfoNotFoundException("TypeInfo '${qualifiedName}' not found.")
        }
        unsafe {
            let cstring = LibC.mallocCString(qualifiedName)
            let typeInfoPointer = getTypeByQualifiedName(cstring.getChars())
            LibC.free(cstring)
            if (typeInfoPointer.isNull()) {
                let displayName = stripStdCorePrefix(qualifiedName).replace("/", "::")
                throw InfoNotFoundException("TypeInfo '${displayName}' not found.")
            }
            (qualifiedName, typeInfoPointer)
        }
    }

    // tuple and function type currently not supported
    // eg: Array<(()-> Unit, (Int64, String) -> Unit)>
    private static func parseGeneric(qualifiedName: String): String {
        var dotNum = 0
        var lastParseIdx = 0
        let sb = StringBuilder()
        var idx = 0
        while (idx < qualifiedName.size) {
            match (qualifiedName[idx]) {
                case '.' => dotNum++
                case '<' =>
                    let isPrimitive = checkPrimitive(qualifiedName[lastParseIdx..idx])[0]
                    if (dotNum == 0 && !isPrimitive && qualifiedName[lastParseIdx..idx] != "Tuple") {
                        sb.append("std.core.")
                    }
                    sb.append(qualifiedName[lastParseIdx..=idx])
                    dotNum = 0
                    lastParseIdx = idx + 1
                case '>' =>
                    if (idx > 0 && qualifiedName[idx - 1] == b'-') {
                        idx++
                        continue
                    }
                    let isPrimitive = checkPrimitive(qualifiedName[lastParseIdx..idx])[0]
                    if (dotNum == 0 && qualifiedName[idx - 1] != b'>' && !isPrimitive &&
                        qualifiedName[lastParseIdx..idx] != "Tuple") {
                        sb.append("std.core.")
                    }
                    sb.append(qualifiedName[lastParseIdx..=idx])
                    dotNum = 0
                    lastParseIdx = idx + 1
                case ',' =>
                    let isPrimitive = checkPrimitive(qualifiedName[lastParseIdx..idx])[0]
                    // The segment is empty after a nested generic, as in Pair<Box<Int64>,Int64>.
                    if (lastParseIdx != idx && dotNum == 0 && !isPrimitive &&
                        qualifiedName[lastParseIdx..idx] != "Tuple") {
                        sb.append("std.core.")
                    }
                    sb.append(qualifiedName[lastParseIdx..idx])
                    sb.append(",")
                    if (idx < qualifiedName.size - 1 && qualifiedName[idx + 1] == b' ') {
                        idx++
                    }
                    dotNum = 0
                    lastParseIdx = idx + 1
                case _ => ()
            }
            idx++
        }
        sb.toString()
    }

    // Remove by wrapper identity, not TypeInfo's name-based equality. Collect
    // keys before mutation and never dereference the retired wrapper's metadata.
    private static func invalidateCachedTypeInfo(stale: TypeInfo): Unit {
        let names = ArrayList<String>()
        for ((key, value) in CACHE) {
            if (refEq(value, stale)) {
                names.add(key)
            }
        }
        for (key in names) {
            CACHE.remove(key)
        }
        let pointers = ArrayList<UIntNative>()
        for ((key, value) in PTR_MEMO) {
            if (refEq(value.info, stale)) {
                pointers.add(key)
            }
        }
        for (key in pointers) {
            PTR_MEMO.remove(key)
            let slot = hotSlot(key)
            if (let Some(memo) <- slot.load() && refEq(memo.info, stale)) {
                slot.store(None)
            }
        }
    }

    static func getOrCreate(typeInfoPointer: CPointer<Unit>): TypeInfo {
        if (typeInfoPointer.isNull()) {
            throw InfoNotFoundException("Failed to get TypeInfo from pointer.")
        }
        let ptrKey = typeInfoPointer.toUIntNative()
        let slot = hotSlot(ptrKey)
        let uuid = unsafe { CPointer<Int32>(CPointer<Byte>(typeInfoPointer) + UUID_OFFSET).read() }
        if (let Some(memo) <- slot.load() && memo.uuid == uuid && memo.info._info == typeInfoPointer) {
            return memo.info
        }
        synchronized(TYPE_INFO_CREATE_LOCK) {
            if (let Some(cached) <- PTR_MEMO.get(ptrKey)) {
                if (cached.uuid == uuid) {
                    slot.store(cached)
                    return cached.info
                }
                invalidateCachedTypeInfo(cached.info)
            }
            let qualifiedName = getQualifiedName(typeInfoPointer)
            let uuidKey = uuid.toString()
            // The same name may now resolve to a different address. Neither a
            // stale name nor a UUID alias may reinsert the old wrapper into the memo.
            if (let Some(stale) <- CACHE.get(qualifiedName)) {
                invalidateCachedTypeInfo(stale)
            }
            if (uuid != 0) {
                if (let Some(stale) <- CACHE.get(uuidKey)) {
                    invalidateCachedTypeInfo(stale)
                }
            }
            let typeInfo = if (isGeneric(typeInfoPointer)) {
                createGenericTypeInfo(typeInfoPointer, qualifiedName)
            } else {
                createConcreteTypeInfo(typeInfoPointer, qualifiedName)
            }
            if (uuid != 0) {
                CACHE.add(qualifiedName, typeInfo)
                CACHE.add(uuidKey, typeInfo)
                let memo = TypeMemo(uuid, typeInfo)
                PTR_MEMO.add(ptrKey, memo)
                slot.store(memo)
            }
            return typeInfo
        }
    }

    static func createGenericTypeInfo(typeInfoPointer: CPointer<Unit>, qualifiedName: String): TypeInfo {
        if (qualifiedName.isEmpty()) {
            throw ReflectException("Unexpected empty 'qualifiedName'.")
        }
        let typeInfo = GenericTypeInfo(typeInfoPointer)
        typeInfo
    }

    @When[env != "ohos"]
    static func getTypeInfoByPointer(typeInfoPointer: CPointer<Unit>, qualifiedName: String) {
        return if (isPrimitive(typeInfoPointer)) {
            PrimitiveTypeInfo(typeInfoPointer, qualifiedName)
        } else if (isInterface(typeInfoPointer)) {
            InterfaceTypeInfo(typeInfoPointer)
        } else if (isFunction(typeInfoPointer)) {
            FunctionTypeInfo(typeInfoPointer)
        } else if (isEnum(typeInfoPointer)) {
            EnumTypeInfo(typeInfoPointer)
        } else if (isClass(typeInfoPointer)) {
            ClassTypeInfo(typeInfoPointer)
        } else if (isStruct(typeInfoPointer)) {
            StructTypeInfo(typeInfoPointer)
        } else if (isTuple(typeInfoPointer)) {
            TupleTypeInfo(typeInfoPointer)
        } else {
            throw ReflectException("Type '${qualifiedName}' is not supported.")
        }
    }

    @When[env == "ohos"]
    static func getTypeInfoByPointer(typeInfoPointer: CPointer<Unit>, qualifiedName: String) {
        return if (isPrimitive(typeInfoPointer)) {
            PrimitiveTypeInfo(typeInfoPointer, qualifiedName)
        } else if (isInterface(typeInfoPointer)) {
            InterfaceTypeInfo(typeInfoPointer)
        } else if (isClass(typeInfoPointer)) {
            ClassTypeInfo(typeInfoPointer)
        } else if (isStruct(typeInfoPointer)) {
            StructTypeInfo(typeInfoPointer)
        } else {
            throw ReflectException("Type '${qualifiedName}' is not supported.")
        }
    }

    static func createConcreteTypeInfo(typeInfoPointer: CPointer<Unit>, qualifiedName: String): TypeInfo {
        if (qualifiedName.isEmpty()) {
            throw ReflectException("Unexpected empty 'qualifiedName'.")
        }

        let typeInfo = TypeInfo.getTypeInfoByPointer(typeInfoPointer, qualifiedName)

        let replacedName = qualifiedName.replace("/", "::")
        typeInfo._replacedName = replacedName
        typeInfo
    }

    /**
     * Returns the simple name of type info.
     */
    public prop name: String {
        get() {
            if (let Some(cached) <- _name.load()) {
                return cached.value
            }
            return publish(_name, ReflectName(getTypeNameByQualifiedName(qualifiedName))).value
        }
    }

    /**
     * Returns the qualified name of type info.
     */
    public prop qualifiedName: String {
        get() {
            if (let Some(cached) <- _qualifiedName.load()) {
                return cached.value
            }
            let result = if (isBox(_info)) {
                let args = getTypeArgs(_info)
                let typeArg = unsafe { CPointer<CPointer<Unit>>(args).read() }
                getQualifiedName(typeArg)
            } else {
                _replacedName.getOrDefault({=> getQualifiedName(_info)})
            }
            return publish(_qualifiedName, ReflectName(result)).value
        }
    }

    // return qualifiedName with space from runtime
    private static func getQualifiedName(pointer: CPointer<Unit>): String {
        let namePointer = getTypeName(pointer)
        if (namePointer.isNull()) {
            return ""
        }
        var qualifiedName = CString(namePointer).toString().replace("/", "::")
        if (qualifiedName.isEmpty()) {
            return ""
        }
        var formatted = ArrayList<Byte>()
        for (idx in 0..qualifiedName.size - 1) {
            let ch = qualifiedName[idx]
            let nextCh = qualifiedName[idx + 1]
            let prefixCh = qualifiedName.get(idx - 1) ?? b' '

            let isOrgPrefix = (ch == b':' && nextCh == b':')
            let isOrgSuffix = (idx > 1 && ch == b':' && prefixCh == b':')

            if (isOrgPrefix || isOrgSuffix) {
                formatted.add(b':')
                continue
            }

            formatted.add(if (ch == b':') {
                b'.'
            } else {
                ch
            })
            if (ch == b',') {
                formatted.add(b' ')
            }
        }
        formatted.add(qualifiedName[qualifiedName.size - 1])
        qualifiedName = stripStdCorePrefix(String.fromUtf8(formatted.toArray()))
        return qualifiedName
    }

    /**
     * Returns the collection of public instance functions of type info.
     */
    public prop instanceFunctions: Collection<InstanceFunctionInfo> {
        get() {
            instanceMembers().functions.view
        }
    }

    /**
     * Returns the list of public static functions of type info.
     */
    public prop staticFunctions: Collection<StaticFunctionInfo> {
        get() {
            staticMembers().functions.view
        }
    }

    /**
     * Returns the collection of public instance properties of type info.
     */
    public prop instanceProperties: Collection<InstancePropertyInfo> {
        get() {
            instanceMembers().properties
        }
    }

    /**
     * Returns the collection of public static properties of type info.
     */
    public prop staticProperties: Collection<StaticPropertyInfo> {
        get() {
            staticMembers().properties
        }
    }

    /**
     * Returns the collection of annotations of type info.
     */
    public prop annotations: Collection<Annotation> {
        get() {
            annotationArray().view
        }
    }

    private func annotationArray(): ReflectArray<Annotation> {
        if (let Some(cached) <- _annotations.load()) {
            return cached
        }
        return publish(_annotations, ReflectArray(getTypeAnnotations(_info)))
    }

    /**
     * Returns the collection of super interfaces of type info.
     */
    public prop superInterfaces: Collection<InterfaceTypeInfo> {
        get() {
            getOrPublish(_superInterfaces) {
                let num = getNumOfInterface(_info)
                let interfaceList = ArrayList<InterfaceTypeInfo>()
                for (index in 0..num) {
                    let pointer = getInterface(_info, UInt32(index))
                    if (pointer == _info) {
                        continue
                    }
                    interfaceList.add(
                        (getOrCreate(pointer) as InterfaceTypeInfo) ?? throw MisMatchException(
                            "Super interface info of '${qualifiedName}' is not an InterfaceTypeInfo."))
                }
                let anyType = (TypeInfo.of<Any>() as InterfaceTypeInfo).getOrThrow()
                if (this != anyType) {
                    var hasAny = false
                    for (ti in interfaceList) {
                        if (ti == anyType) {
                            hasAny = true
                        }
                    }
                    if (!hasAny) {
                        interfaceList.add(anyType)
                    }
                }
                ReflectArray(interfaceList.toArray())
            }.view
        }
    }

    /**
     * Returns the collection of modifiers of type info.
     */
    public prop modifiers: Collection<ModifierInfo> {
        get() {
            getOrPublishBox(_modifiers) {
                ModifierInfo.byMask(getTypeInfoModifier(_info))
            }
        }
    }

    /**
     * Returns true, if current type info is subtype of incoming type info, false otherwise.
     */
    public func isSubtypeOf(supertype: TypeInfo): Bool {
        // Any is super type of all types
        if (supertype.qualifiedName == "Any") {
            return true
        }
        let realTi = if (isBox(supertype._info)) {
            let args = getTypeArgs(supertype._info)
            // Get the first member from the array
            unsafe { CPointer<CPointer<Unit>>(args).read() }
        } else {
            supertype._info
        }
        isSubType(_info, realTi)
    }

    /**
     * Searches the type info's public instance function by incoming name and parameter types.
     */
    public func getInstanceFunction(name: String, parameterTypes: Array<TypeInfo>): InstanceFunctionInfo {
        for (fn in instanceMembers().functions.items) {
            if (fn.name == name && matchesParameters(fn.parameters, parameterTypes)) {
                return fn
            }
        }
        throw InfoNotFoundException("Instance func '${name}' not found.")
    }

    public func getInstanceFunctions(name: String): Array<InstanceFunctionInfo> {
        var fns: ArrayList<InstanceFunctionInfo> = ArrayList<InstanceFunctionInfo>()
        for (fn in instanceMembers().functions.items where fn.name == name) {
            fns.add(fn)
        }
        fns.toArray()
    }

    /**
     * Searches the type info's public static function by incoming name and parameter types.
     */
    public func getStaticFunction(name: String, parameterTypes: Array<TypeInfo>): StaticFunctionInfo {
        getByNameAndParamTypes(staticFunctions, name, parameterTypes, "Static func '${name}' not found.") {
            staticFunction => (staticFunction.name, staticFunction.parameters)
        }
    }

    public func getStaticFunctions(name: String): Array<StaticFunctionInfo> {
        var fns: ArrayList<StaticFunctionInfo> = ArrayList<StaticFunctionInfo>()
        for (fn in staticFunctions where fn.name == name) {
            fns.add(fn)
        }
        fns.toArray()
    }

    /**
     * Searches the type info's public instance property by incoming name and signature.
     */
    public func getInstanceProperty(name: String): InstancePropertyInfo {
        getByName(instanceProperties, name, "Instance property '${name}' not found.") {
            instanceProperty => instanceProperty.name
        }
    }

    /**
     * Searches the type info's public static property by incoming name and signature.
     */
    public func getStaticProperty(name: String): StaticPropertyInfo {
        getByName(staticProperties, name, "Static property '${name}' not found.") {
            staticProperty => staticProperty.name
        }
    }

    /**
     * Searches the type info's annotation by incoming name.
     */
    public func findAnnotation<T>(): ?T where T <: Annotation {
        let cached = annotationArray()
        if (cached.items.size == 0) {
            return None
        }
        if (cached.items.size == 1) {
            return cached.items[0] as T
        }
        return findAnnotation<T>(cached.view)
    }

    public func findAllAnnotations<T>(): Array<T> where T <: Annotation {
        findAllAnnotations<T>(annotations)
    }

    public func getAllAnnotations(): Array<Annotation> {
        annotations.toArray()
    }

    public operator func ==(other: TypeInfo): Bool {
        this.qualifiedName == other.qualifiedName
    }

    public operator func !=(other: TypeInfo): Bool {
        this.qualifiedName != other.qualifiedName
    }

    public func hashCode(): Int64 {
        this.qualifiedName.hashCode()
    }

    public func toString(): String {
        this.qualifiedName
    }

    func instanceMembers(): InstanceMembers {
        if (let Some(members) <- _members.load()) {
            return members
        }
        return publish(_members, collectInstanceMembers())
    }

    private func collectInstanceMembers(): InstanceMembers {
        let num = getNumOfInstanceMethodInfos(_info)
        let constructors = ArrayList<ConstructorInfo>()
        let instanceFuncs = ArrayList<InstanceFunctionInfo>()
        let instanceProps = HashMap<String, InstancePropertyInfo>()
        for (index in 0..Int64(num)) {
            let pointer = getInstanceMethodInfo(_info, UInt32(index))
            if (pointer.isNull()) {
                throw InfoNotFoundException(
                    "Failed to get instance functions for type '${qualifiedName}': method info at index ${index} is null.")
            }
            let name = getFuncName(pointer)
            if (name.isEmpty()) {
                throw ReflectException(
                    "Unexpected empty instance function name for type '${qualifiedName}' at index ${index}.")
            }
            // prop func starts with $
            // need filter $toAny , which is generated by compiler
            // NOTE: only exist in instance func of struct
            if (name[0] == b'$') {
                if (name.size < 4) {
                    continue
                }
                let isGetter = match (name[name.size - 3..]) {
                    case "get" => true
                    case "set" => false
                    case _ => continue
                }
                let propName = name[1..name.size - 3]
                if (instanceProps.contains(propName)) {
                    let propInfo = instanceProps[propName]
                    propInfo.setFunc(isGetter, pointer)
                } else {
                    let propInfo = InstancePropertyInfo(propName, _info)
                    propInfo.setFunc(isGetter, pointer)
                    instanceProps.add(propName, propInfo)
                }
            } else if (name == constructorName) {
                let constructor = ConstructorInfo(pointer, _info)
                constructors.add(constructor)
            } else {
                let instanceFunc = InstanceFunctionInfo(pointer, _info)
                instanceFunc._name = name
                instanceFuncs.add(instanceFunc)
            }
        }
        return InstanceMembers(ReflectArray(instanceFuncs.toArray()), instanceProps.values(), constructors.toArray())
    }

    private func staticMembers(): StaticMembers {
        getOrPublish(_staticMembers) {
            collectStaticMembers()
        }
    }

    private func collectStaticMembers(): StaticMembers {
        let num = getNumOfStaticMethodInfos(_info)
        let staticFuncs = ArrayList<StaticFunctionInfo>()
        let staticProps = HashMap<String, StaticPropertyInfo>()
        for (index in 0..Int64(num)) {
            let pointer = getStaticMethodInfo(_info, UInt32(index))
            if (pointer.isNull()) {
                throw InfoNotFoundException(
                    "Failed to get static functions for type '${qualifiedName}': method info at index ${index} is null.")
            }
            let name = getFuncName(pointer)
            if (name.isEmpty()) {
                throw ReflectException(
                    "Unexpected empty static function name for type '${qualifiedName}' at index ${index}.")
            }
            // prop func starts with $
            if (name.startsWith("$")) {
                if (name.size < 4) {
                    continue
                }
                let isGetter = match (name[name.size - 3..]) {
                    case "get" => true
                    case "set" => false
                    case _ => continue
                }
                let propName = name[1..name.size - 3]
                if (staticProps.contains(propName)) {
                    let propInfo = staticProps[propName]
                    propInfo.setFunc(isGetter, pointer)
                } else {
                    let propInfo = StaticPropertyInfo(propName, _info)
                    propInfo.setFunc(isGetter, pointer)
                    staticProps.add(propName, propInfo)
                }
            } else {
                let staticFunc = StaticFunctionInfo(pointer, _info)
                staticFunc._name = name
                staticFuncs.add(staticFunc)
            }
        }
        return StaticMembers(ReflectArray(staticFuncs.toArray()), staticProps.values())
    }
}

extend<T> CPointer<T> {
    operator func ==(that: CPointer<T>): Bool {
        this.toUIntNative() == that.toUIntNative()
    }
}
