/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */
package std.reflect

import std.collection.*
import std.sync.AtomicOptionReference

@When[env != "ohos"]
class EnumConstructors {
    EnumConstructors(let constructors: ReflectArray<EnumConstructorInfo>,
        let byTypeInfo: HashMap<UIntNative, EnumConstructorInfo>) {}
}

/**
 * Reflective information about an enum type.
 *
 * This class exposes constructors, construction, and deconstruction helpers for enums.
 */
@When[env != "ohos"]
public class EnumTypeInfo <: TypeInfo {
    private let _constructors = AtomicOptionReference<EnumConstructors>(None)

    init(cp: CPointer<Unit>) {
        super(cp)
    }

    /**
     * Returns all enum constructors defined on this enum type.
     *
     * @throws InfoNotFoundException if constructor metadata is missing in runtime.
     */
    public prop constructors: Collection<EnumConstructorInfo> {
        get() {
            getOrPublish(_constructors) {
                let infoList = ArrayList<EnumConstructorInfo>()
                let num = getNumOfEnumConstructorInfos(_info)
                for (index in 0..Int64(num)) {
                    let ctorInfo = getEnumConstructorInfo(_info, UInt32(index))
                    if (ctorInfo.isNull()) {
                        throw InfoNotFoundException(
                            "Failed to get enum constructors for type '${qualifiedName}': constructor info at index ${index} is null.")
                    }
                    let namePtr = getEnumConstructorName(ctorInfo)
                    if (namePtr.isNull()) {
                        throw InfoNotFoundException(
                            "Failed to get enum constructors for type '${qualifiedName}': constructor name at index ${index} is null.")
                    }
                    let name: CString = CString(namePtr)
                    infoList.add(EnumConstructorInfo(ctorInfo, _info, ctorName: name))
                }
                let infos = infoList.toArray()
                let infoMap = HashMap<UIntNative, EnumConstructorInfo>(infos.size) {
                    idx =>
                        let ctor = infos[idx]
                        (ctor._info.toUIntNative(), ctor)
                }
                EnumConstructors(ReflectArray(infos), infoMap)
            }.constructors.view
        }
    }

    /**
     * Finds enum type information by qualified type name.
     *
     * @param qualifiedName fully qualified enum type name (e.g. "default.E").
     * @return enum type info for the given name.
     * @throws IllegalTypeException if the name is not an enum type or not found.
     */
    public static redef func get(qualifiedName: String): EnumTypeInfo {
        try {
            match (TypeInfo.get(qualifiedName)) {
                case ti: EnumTypeInfo => return ti
                case other => throw IllegalTypeException(
                    "Expected enum type '${qualifiedName}', but got '${other.qualifiedName}'.")
            }
        } catch (e: InfoNotFoundException) {
            throw IllegalTypeException("Expected an enum type name (e.g. 'default.E'), but got '${qualifiedName}'.")
        }
    }

    /**
     * Returns enum type info for an enum instance (or its case type).
     *
     * @param instance enum value or enum case instance.
     * @return enum type info for the declaring enum.
     * @throws IllegalTypeException if instance is not an enum value or case.
     */
    public static redef func of(instance: Any): EnumTypeInfo {
        let ti = TypeInfo.of(instance)
        match (ti) {
            case eti: EnumTypeInfo => match (getEnumSuperTypeInfo(eti)) {
                case Some(superInfo) => return superInfo
                case None => return eti
            }
            case other => throw IllegalTypeException(
                "Parameter 'instance' must be an enum type instance (expected enum or enum case type), but got '${other.qualifiedName}'.")
        }
    }

    /**
     * Returns enum type info for a generic enum type (or its case type).
     *
     * @return enum type info for the declaring enum.
     * @throws IllegalTypeException if T is not an enum type or case type.
     */
    public static redef func of<T>(): EnumTypeInfo {
        let ti = TypeInfo.of<T>()
        match (ti) {
            case eti: EnumTypeInfo => match (getEnumSuperTypeInfo(eti)) {
                case Some(superInfo) => return superInfo
                case None => return eti
            }
            case other => throw IllegalTypeException(
                "Generic type 'T' must be an enum type, but got '${other.qualifiedName}'.")
        }
    }

    /**
     * Constructs an enum instance by constructor signature and arguments.
     *
     * @param constructor constructor signature (e.g. "M1<Int32>") or an enum-qualified suffix
     *        (e.g. "E.M1<Int32>").
     * @param args argument values for the constructor parameters.
     * @return constructed enum instance.
     * @throws InvocationTargetException if argument count or types do not match.
     */
    public func construct(constructor: String, args: Array<Any>): Any {
        getConstructorBySignature(constructor).apply(args)
    }

    /**
     * Destructs an enum instance into its constructor info and associated values.
     *
     * @param instance enum value or enum case instance.
     * @return pair of constructor info and associated values in declaration order.
     * @throws IllegalTypeException if instance is not compatible with this enum.
     */
    public func destruct(instance: Any): (EnumConstructorInfo, ReadOnlyList<Any>) {
        let ti = TypeInfo.of(instance)
        if (!ti.isSubtypeOf(this)) {
            throw IllegalTypeException(
                "Failed to destruct enum '${qualifiedName}': expected an instance of '${qualifiedName}' (or its case type), but got '${ti.qualifiedName}'.")
        }

        let ctorInfo = getEnumConstructorInfoFromAny(instance)
        if (ctorInfo.isNull()) {
            throw IllegalTypeException("Failed to destruct enum '${qualifiedName}': enum constructor info is null.")
        }
        let ctor = match (getCachedConstructor(ctorInfo)) {
            case Some(cached) => cached
            case None =>
                let namePtr = getEnumConstructorName(ctorInfo)
                if (namePtr.isNull()) {
                    throw IllegalTypeException(
                        "Failed to destruct enum '${qualifiedName}': enum constructor name is null.")
                }
                EnumConstructorInfo(ctorInfo, _info, ctorName: CString(namePtr))
        }

        let arrOpt = getAssociatedValues(instance, TypeInfo.of<Array<Any>>()._info) as Array<Any>
        let arr = arrOpt.getOrThrow()
        (ctor, ArrayList<Any>(arr))
    }

    /**
     * Finds a constructor by name and optional argument count.
     *
     * @param constructor constructor name without parameters (e.g. "M1").
     * @param argsCount exact parameter count to match; 0 (the default) matches only constructors with no parameters (i.e. without associated values).
     * @return matching constructor info.
     * @throws InfoNotFoundException if no matching constructor is found.
     */
    public func getConstructor(constructor: String, argsCount!: Int64 = 0): EnumConstructorInfo {
        let name = constructor.trimAscii()

        if (argsCount == 0) {
            // for option-like Enum, constructorName may be prefixed with "N$_"
            for (ctor in constructors where ctor.parameters.size == 0 && (ctor.constructorName == name ||
                ctor.constructorName == "N$_" + name)) {
                return ctor
            }
        } else {
            for (ctor in constructors where ctor.constructorName == name && ctor.parameters.size == argsCount) {
                return ctor
            }
        }

        throw InfoNotFoundException("Enum constructor '${constructor}' not found in '${qualifiedName}'.")
    }

    func getConstructorBySignature(signature: String): EnumConstructorInfo {
        let sig = normalizeConstructorSignature(signature) // M1<String>
        for (ctor in constructors) {
            let ctorSignature = normalizeConstructorSignature(ctor.signature) // M1<String>
            let ctorQualifiedName = normalizeConstructorSignature(ctor.qualifiedName) // default.E.M1<String>
            if (ctorSignature == sig || ctorQualifiedName.endsWith("." + sig)) {
                return ctor
            }
        }
        throw InfoNotFoundException("Enum constructor '${signature}' not found in '${qualifiedName}'.")
    }

    func getCachedConstructor(ctorInfo: CPointer<Unit>): ?EnumConstructorInfo {
        match (_constructors.load()) {
            case Some(cached) =>
                if (ctorInfo.isNull()) {
                    None
                } else {
                    let ctorTypeInfo = unsafe { CPointer<CPointer<Unit>>(CPointer<Byte>(ctorInfo) + 8).read() } // 8: offset of TypeInfo pointer
                    if (ctorTypeInfo.isNull()) {
                        return None
                    }
                    cached.byTypeInfo.get(ctorTypeInfo.toUIntNative())
                }
            case None => None
        }
    }
}

/**
 * Reflective information about a specific enum constructor.
 *
 * Provides constructor signature data, annotations, and invocation helpers.
 */
@When[env != "ohos"]
public class EnumConstructorInfo <: Equatable<EnumConstructorInfo> & Hashable & ToString {
    let _info: CPointer<Unit>
    let _enumTypeInfoPointer: CPointer<Unit>
    private let _qualifiedName = AtomicOptionReference<ReflectName>(None)
    private let _parameters = AtomicOptionReference<ArrayList<TypeInfo>>(None)
    private let _annotations = AtomicOptionReference<ReflectArray<Annotation>>(None)
    private let _constructorName: String

    init(cp: CPointer<Unit>, enumTypeInfoPointer: CPointer<Unit>, ctorName!: CString) {
        if (cp.isNull()) {
            throw InfoNotFoundException("Failed to create EnumConstructorInfo: constructor info pointer is null.")
        }
        let ctorTypeInfo = unsafe { CPointer<CPointer<Unit>>(CPointer<Byte>(cp) + 8).read() }
        if (ctorTypeInfo.isNull()) {
            throw InfoNotFoundException("Failed to create EnumConstructorInfo: constructor TypeInfo pointer is null.")
        }
        if (ctorName.isNull()) {
            throw InfoNotFoundException("Failed to create EnumConstructorInfo: constructor name is null.")
        }
        _info = ctorTypeInfo
        _enumTypeInfoPointer = enumTypeInfoPointer
        // for option-like Enum, constructorName may be prefixed with "N$_"
        _constructorName = ctorName.toString().removePrefix("N$_")
    }

    /**
     * Returns annotations declared on the enum constructor type.
     *
     * @return annotation collection, empty if none are present.
     */
    public prop annotations: Collection<Annotation> {
        get() {
            getOrPublish(_annotations) {
                ReflectArray(getTypeAnnotations(_info))
            }.view
        }
    }

    /**
     * Returns the declaring enum type.
     *
     * @throws MisMatchException if the declaring type is not an enum.
     */
    public prop enumTypeInfo: EnumTypeInfo {
        get() {
            (TypeInfo.getOrCreate(_enumTypeInfoPointer) as EnumTypeInfo) ?? throw MisMatchException(
                "Declaring type is not an enum type.")
        }
    }

    /**
     * Returns the constructor name without parameters.
     *
     * @return constructor name without generic parameter list.
     */
    public prop name: String {
        get() {
            _constructorName
        }
    }

    /**
     * Returns the qualified name for this constructor, including parameters.
     *
     * Example: "default.E.M1<Int32>".
     */
    public prop qualifiedName: String {
        get() {
            getOrPublish(_qualifiedName) {
                let sb = StringBuilder()
                sb.append(enumTypeInfo.qualifiedName)
                sb.append(".")
                sb.append(signature)
                ReflectName(sb.toString())
            }.value
        }
    }

    /**
     * Returns the parameter types of this constructor.
     *
     * @return type list in parameter order.
     */
    public prop parameters: ReadOnlyList<TypeInfo> {
        get() {
            getOrPublish(_parameters) {
                computeParameters()
            }
        }
    }

    /**
     * Finds constructor info by qualified constructor name.
     *
     * @param qualifiedName qualified constructor name (e.g. "default.E.M1<Int32>").
     * @return constructor info for the qualified name.
     * @throws IllegalTypeException if the constructor cannot be resolved.
     */
    public static func get(qualifiedName: String): EnumConstructorInfo {
        let lastDot = findLastTopLevelDot(qualifiedName)
        if (lastDot < 0) {
            throw IllegalTypeException("Enum constructor '${qualifiedName}' not found.")
        }
        let enumQualifiedName = qualifiedName[..lastDot]
        let signature = qualifiedName[lastDot + 1..]
        try {
            let enumInfo = EnumTypeInfo.get(enumQualifiedName)
            enumInfo.getConstructorBySignature(signature)
        } catch (e: Exception) {
            throw IllegalTypeException("Enum constructor '${qualifiedName}' not found: ${e.message.removeSuffix('.')}.")
        }
    }

    /**
     * Returns constructor info for a given enum instance.
     *
     * @param instance enum value or enum case instance.
     * @return constructor info for the instance.
     * @throws IllegalTypeException if instance is not an enum value or case.
     */
    public static func of(instance: Any): EnumConstructorInfo {
        let ctorInfo = getEnumConstructorInfoFromAny(instance)
        if (ctorInfo.isNull()) {
            let instanceType = TypeInfo.of(instance)
            throw IllegalTypeException(
                "Failed to resolve enum constructor for instance type '${instanceType.qualifiedName}'.")
        }
        let enumInfo = EnumTypeInfo.of(instance)
        if (let Some(cached) <- enumInfo.getCachedConstructor(ctorInfo)) {
            return cached
        }
        let namePtr = getEnumConstructorName(ctorInfo)
        if (namePtr.isNull()) {
            let instanceType = TypeInfo.of(instance)
            throw IllegalTypeException(
                "Failed to resolve enum constructor name for instance type '${instanceType.qualifiedName}'.")
        }
        let name: CString = CString(namePtr)
        EnumConstructorInfo(ctorInfo, enumInfo._info, ctorName: name)
    }

    /**
     * Applies this constructor to create an enum instance.
     *
     * @param args argument values for the constructor parameters.
     * @return constructed enum instance.
     * @throws InvocationTargetException if argument count mismatches parameters.  * @throws InvocationTargetException if any argument type mismatches parameter types.
     */
    public func apply(args: Array<Any>): Any {
        if (args.size != parameters.size) {
            throw InvocationTargetException(
                "Failed to construct enum '${enumTypeInfo.qualifiedName}' with constructor '${signature}': Invalid number of arguments: expected ${parameters.size}, got ${args.size}.")
        }
        let snapshot = snapshotArgs(args)
        try {
            checkArgs(snapshot)
        } catch (e: IllegalArgumentException | IllegalTypeException) {
            throw InvocationTargetException(
                "Failed to construct enum '${enumTypeInfo.qualifiedName}' with constructor '${signature}': ${e.message.removeSuffix('.')}.")
        }
        newAndInitEnumTupleObject(_info, snapshot)
    }

    /**
     * Returns associated values for an instance of this constructor.
     *
     * @param instance enum value or enum case instance.
     * @return associated values in declaration order.
     * @throws IllegalTypeException if the instance is not from this enum or was constructed by a different constructor.
     */
    public func getAssociatedValues(instance: Any): ReadOnlyList<Any> {
        let instanceType = TypeInfo.of(instance)
        if (!instanceType.isSubtypeOf(enumTypeInfo)) {
            throw IllegalTypeException(
                "The instance type '${instanceType.qualifiedName}' does not belong to enum '${enumTypeInfo.qualifiedName}'.")
        }
        let (ctor, values) = enumTypeInfo.destruct(instance)
        if (ctor != this) {
            throw IllegalTypeException("The constructor '${name}' does not match the instance.")
        }
        values
    }

    /**
     * Returns all annotations of type T on this constructor.
     *
     * @return array of annotations of type T.
     */
    public func findAllAnnotations<T>(): Array<T> where T <: Annotation {
        findAllAnnotations<T>(annotations)
    }

    /**
     * Returns a single annotation of type T if it is unique.
     *
     * @return the annotation if exactly one exists; otherwise None.
     */
    public func findAnnotation<T>(): ?T where T <: Annotation {
        findAnnotation<T>(annotations)
    }

    /**
     * Returns all annotations on this constructor.
     *
     * @return array of all annotations.
     */
    public func getAllAnnotations(): Array<Annotation> {
        annotations.toArray()
    }

    /**
     * Hashes based on underlying runtime type info pointer.
     */
    public func hashCode(): Int64 {
        _info.toUIntNative().hashCode()
    }

    /**
     * Compares by underlying runtime type info pointer.
     */
    public operator func ==(other: EnumConstructorInfo): Bool {
        _info == other._info
    }

    /**
     * Returns the qualified name of this constructor.
     */
    public func toString(): String {
        qualifiedName
    }

    prop constructorName: String {
        get() {
            _constructorName
        }
    }

    prop signature: String {
        get() {
            buildSignature(constructorName, parameters)
        }
    }

    func checkArgs(args: Array<Any>): Unit {
        if (args.size != parameters.size) {
            throw IllegalArgumentException(
                "Invalid number of arguments: expected ${parameters.size}, got ${args.size}.")
        }

        for (i in 0..args.size where !TypeInfo.of(args[i]).isSubtypeOf(parameters[i])) {
            throw IllegalTypeException(
                "Argument at index ${i} type mismatch: expected '${parameters[i].qualifiedName}', got '${TypeInfo.of(args[i]).qualifiedName}'.")
        }
    }

    func computeParameters(): ArrayList<TypeInfo> {
        let total: Int64 = Int64(getNumOfFieldTypes(_info))
        if (total <= 0) {
            return ArrayList<TypeInfo>()
        }
        let arr: CPointer<Unit> = getFieldTypes(_info)
        if (arr.isNull()) {
            return ArrayList<TypeInfo>()
        }
        ArrayList<TypeInfo>(total) {
            idx =>
                let rawIdx = idx
                let info = unsafe { CPointer<Byte>(arr) + 8 * rawIdx } /* TypeInfo pointer occupies 8 bytes */
                let ti = unsafe { CPointer<CPointer<Unit>>(info).read() }
                TypeInfo.getOrCreate(ti)
        }
    }

    func buildSignature(name: String, params: ReadOnlyList<TypeInfo>): String {
        if (params.size == 0) {
            return name
        }
        let sb = StringBuilder()
        sb.append(name)
        sb.append("(")
        for (idx in 0..params.size) {
            sb.append(params[idx].qualifiedName)
            if (idx < params.size - 1) {
                sb.append(", ")
            }
        }
        sb.append(")")
        sb.toString()
    }
}

@When[env != "ohos"]
func getEnumSuperTypeInfo(ti: EnumTypeInfo): ?EnumTypeInfo {
    let superPointer = getSuperTypeInfo(ti._info)
    if (superPointer.isNull()) {
        return None
    }
    match (TypeInfo.getOrCreate(superPointer)) {
        case eti: EnumTypeInfo => return Some(eti)
        case _ => return None
    }
}

@When[env != "ohos"]
func parseConstructorName(raw: String): String {
    var name = raw
    if (let Some(idx) <- name.indexOf("(")) {
        name = name[..idx]
    }
    let dot = name.lastIndexOf(".") ?? -1
    name[dot + 1..]
}

@When[env != "ohos"]
func normalizeConstructorSignature(raw: String): String {
    raw.trimAscii().replace(" ", "")
}

@When[env != "ohos"]
func findLastTopLevelDot(name: String): Int64 {
    var depth = 0
    var idx: Int64 = name.size - 1
    while (idx >= 0) {
        match (name[idx]) {
            case ')' => depth++
            case '>' =>
                if (idx == 0 || name[idx - 1] != b'-') {
                    depth++
                }
            case '(' | '<' => depth--
            case '.' =>
                if (depth == 0) {
                    return idx
                }
            case _ => ()
        }
        idx -= 1
    }
    -1
}
