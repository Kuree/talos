//===- DesignDatabaseCalls.cpp - Calls, initializers and inheritance ------===//
//
// Cross-table checks of call dispatch, interface calls, initializers, code
// unit scopes and lexical inheritance.
//
//===----------------------------------------------------------------------===//

#include "DesignDatabaseValidator.h"

using namespace talos::runtime::design;

// Recompute class-call compatibility from direct method and inheritance facts.
// Persistent maps share inherited tables, matching ClassDispatchAnalysis and
// the managed runtime without expanding a transitive-closure matrix.
bool design::validateClassCallDispatch(const Database &database) {
  using namespace talos::reflection;
  using MethodMap = talos::runtime::DescriptorMap<uint32_t>;
  struct Class {
    uint64_t id;
    uint32_t flags, base = UINT32_MAX;
    size_t pureMethods = 0;
    std::vector<uint32_t> parents{}, children{}, methods{};
    MethodMap effective{}, signatures{};
  };
  std::vector<Class> classes;
  std::unordered_map<uint64_t, uint32_t> classIndices;
  std::tuple<uint64_t, uint32_t, uint64_t> previousParent{};
  for (uint64_t i = 0; i != database.classDispatchParentBindingCount; ++i) {
    ClassDispatchParentBindingView row(database.data +
                                       database.classDispatchParentBindings +
                                       i * kClassDispatchParentBindingSize);
    auto key =
        std::tuple(row.getClassID(), row.getKind(), row.getParentClassID());
    if (!row.getClassID() || row.getClassID() > INT64_MAX ||
        (i && key <= previousParent) || row.getKind() > 2)
      return false;
    previousParent = key;
    if (row.getKind() == 0) {
      if (row.getParentClassID() || row.getFlags() > 3 ||
          ((row.getFlags() & 1) && !(row.getFlags() & 2)) ||
          !classIndices.emplace(row.getClassID(), classes.size()).second)
        return false;
      classes.push_back({row.getClassID(), row.getFlags()});
    } else if (row.getFlags() || !classIndices.count(row.getClassID())) {
      return false;
    }
  }
  for (uint64_t i = 0; i != database.classDispatchParentBindingCount; ++i) {
    ClassDispatchParentBindingView row(database.data +
                                       database.classDispatchParentBindings +
                                       i * kClassDispatchParentBindingSize);
    if (!row.getKind())
      continue;
    auto parent = classIndices.find(row.getParentClassID());
    uint32_t child = classIndices.at(row.getClassID());
    if (parent == classIndices.end() || child == parent->second)
      return false;
    auto &entry = classes[child];
    bool parentInterface = (classes[parent->second].flags & 1) != 0;
    if (row.getKind() == 1) {
      if (entry.base != UINT32_MAX || (entry.flags & 1) || parentInterface)
        return false;
      entry.base = parent->second;
    } else if (!parentInterface) {
      return false;
    }
    entry.parents.push_back(parent->second);
    classes[parent->second].children.push_back(child);
  }

  auto methodAt = [&](uint32_t index) {
    return ClassDispatchMethodBindingView(
        database.data + database.classDispatchMethodBindings +
        uint64_t{index} * kClassDispatchMethodBindingSize);
  };
  std::unordered_map<uint32_t, uint64_t> reflectedMethodOwners;
  for (uint64_t i = 0; i != database.classMemberBindingCount; ++i) {
    ClassMemberBindingView member(database.data + database.classMemberBindings +
                                  i * kClassMemberBindingSize);
    if (!(member.getFlags() & 2) ||
        unpackTableIndexKind(member.getMemberIndexAndTable()) !=
            TableKind::Object)
      continue;
    uint32_t index = unpackTableIndex(member.getMemberIndexAndTable());
    auto [found, inserted] =
        reflectedMethodOwners.emplace(index, member.getClassID());
    if (!inserted && found->second != member.getClassID())
      return false;
  }
  std::tuple<uint64_t, uint64_t, uint64_t> previousMethod{};
  for (uint32_t i = 0; i != database.classDispatchMethodBindingCount; ++i) {
    auto row = methodAt(i);
    auto key =
        std::tuple(row.getClassID(), row.getSlot(), row.getSignatureID());
    auto owner = classIndices.find(row.getClassID());
    if (owner == classIndices.end() || (i && key <= previousMethod) ||
        row.getSlot() > UINT32_MAX || !row.getSignatureID() ||
        row.getFlags() > 7 || ((row.getFlags() & 2) && !(row.getFlags() & 4)))
      return false;
    bool isInterface = (classes[owner->second].flags & 1) != 0;
    if (isInterface != (row.getSlot() == UINT32_MAX))
      return false;
    if (row.getFlags() & 4) {
      if (row.getCodeUnitIndex() != UINT32_MAX)
        return false;
    } else {
      if (row.getCodeUnitIndex() >= database.objectCount)
        return false;
      const uint8_t *unit = database.data + database.objects +
                            uint64_t{row.getCodeUnitIndex()} * kObjectSize;
      bool task = (row.getFlags() & 1) != 0;
      if (recordKind(unit) != (task ? TALOS_RT_DESIGN_RECORD_PROCESS
                                    : TALOS_RT_DESIGN_RECORD_FUNCTION) ||
          recordVPIKind(unit) !=
              static_cast<uint32_t>(task ? VPIObjectKind::Task
                                         : VPIObjectKind::Function))
        return false;
      auto reflected = reflectedMethodOwners.find(row.getCodeUnitIndex());
      if (reflected == reflectedMethodOwners.end() ||
          reflected->second != row.getClassID())
        return false;
    }
    auto &methods = classes[owner->second].methods;
    if (!isInterface && !methods.empty() &&
        methodAt(methods.back()).getSlot() == row.getSlot())
      return false;
    methods.push_back(i);
    previousMethod = key;
  }

  // All inheritance edges participate in cycle detection. Only the ordinary
  // base supplies a vtable; interfaces constrain membership and signatures.
  std::vector<uint32_t> remaining(classes.size()), ready;
  for (uint32_t i = 0; i != classes.size(); ++i) {
    remaining[i] = classes[i].parents.size();
    if (!remaining[i])
      ready.push_back(i);
  }
  for (size_t next = 0; next != ready.size(); ++next) {
    auto &entry = classes[ready[next]];
    if (entry.base != UINT32_MAX) {
      entry.effective = classes[entry.base].effective;
      entry.signatures = classes[entry.base].signatures;
      entry.pureMethods = classes[entry.base].pureMethods;
    }
    if (!(entry.flags & 1)) {
      for (uint32_t index : entry.methods) {
        auto method = methodAt(index);
        if (auto previous = entry.effective.find(method.getSlot())) {
          auto inherited = methodAt(*previous);
          if (inherited.getSignatureID() != method.getSignatureID() ||
              ((inherited.getFlags() ^ method.getFlags()) & 1))
            return false;
          entry.pureMethods -= bool(inherited.getFlags() & 2);
        }
        entry.pureMethods += bool(method.getFlags() & 2);
        entry.effective = entry.effective.set(method.getSlot(), index);
        auto previous = entry.signatures.find(method.getSignatureID());
        if (!previous || methodAt(*previous).getSlot() >= method.getSlot())
          entry.signatures =
              entry.signatures.set(method.getSignatureID(), index);
      }
      if (!(entry.flags & 2) && entry.pureMethods)
        return false;
    }
    for (uint32_t child : entry.children)
      if (--remaining[child] == 0)
        ready.push_back(child);
  }
  if (ready.size() != classes.size())
    return false;

  std::unordered_map<uint64_t, bool> contracts;
  for (uint64_t i = 0; i != database.callSiteBindingCount; ++i) {
    CallSiteBindingView call(database.data + database.callSiteBindings +
                             i * kCallSiteBindingSize);
    if (!(call.getFlags() & 2))
      continue;
    uint32_t kind = 0;
    uint32_t packed = call.getObjectIndexAndTable();
    if (unpackTableIndexKind(packed) == TableKind::Statement) {
      uint32_t index = unpackTableIndex(packed);
      if (index >= database.statementCount)
        return false;
      kind = read16(database.data + database.statements +
                    uint64_t{index} * kStatementSize + 36);
    } else {
      uint64_t offset = 0;
      if (!packedObjectReferenceOffset(database, packed, offset))
        return false;
      kind = objectReferenceVPIKind(database, offset);
    }
    contracts.emplace(
        call.getID(),
        kind == static_cast<uint32_t>(VPIObjectKind::TaskCall) ||
            kind == static_cast<uint32_t>(VPIObjectKind::MethodTaskCall));
  }
  if (contracts.empty())
    return classes.empty() && !database.classDispatchMethodBindingCount &&
           !database.callDispatchBindingCount;
  uint64_t previousCall = 0;
  for (uint64_t i = 0; i != database.callDispatchBindingCount;) {
    CallDispatchBindingView header(database.data +
                                   database.callDispatchBindings +
                                   i * kCallDispatchBindingSize);
    auto contract = contracts.find(header.getCallID());
    auto receiver = classIndices.find(header.getReceiverClassID());
    if (header.getCallID() <= previousCall || header.getCodeUnitID() != 0 ||
        contract == contracts.end() || receiver == classIndices.end() ||
        header.getSlot() > UINT32_MAX || !header.getSignatureID())
      return false;
    bool hasDeclaration = false;
    for (uint32_t methodIndex : classes[receiver->second].methods) {
      auto method = methodAt(methodIndex);
      if (method.getSlot() == header.getSlot() &&
          method.getSignatureID() == header.getSignatureID() &&
          bool(method.getFlags() & 1) == contract->second)
        hasDeclaration = true;
    }
    if (!hasDeclaration)
      return false;
    std::vector<uint64_t> expected;
    std::vector<uint32_t> pending{receiver->second};
    std::unordered_set<uint32_t> visited;
    while (!pending.empty()) {
      uint32_t index = pending.back();
      pending.pop_back();
      if (!visited.insert(index).second)
        continue;
      const auto &candidate = classes[index];
      pending.insert(pending.end(), candidate.children.begin(),
                     candidate.children.end());
      if (candidate.flags & 3)
        continue;
      const uint32_t *selected =
          header.getSlot() == UINT32_MAX
              ? candidate.signatures.find(header.getSignatureID())
              : candidate.effective.find(header.getSlot());
      if (!selected)
        continue;
      auto method = methodAt(*selected);
      if ((method.getFlags() & 6) ||
          bool(method.getFlags() & 1) != contract->second ||
          method.getSignatureID() != header.getSignatureID())
        continue;
      const uint8_t *unit = database.data + database.objects +
                            uint64_t{method.getCodeUnitIndex()} * kObjectSize;
      expected.push_back(read64(unit + 8));
    }
    std::sort(expected.begin(), expected.end());
    expected.erase(std::unique(expected.begin(), expected.end()),
                   expected.end());
    ++i;
    for (uint64_t target : expected) {
      if (i == database.callDispatchBindingCount)
        return false;
      CallDispatchBindingView row(database.data +
                                  database.callDispatchBindings +
                                  i++ * kCallDispatchBindingSize);
      if (row.getCallID() != header.getCallID() ||
          row.getCodeUnitID() != target ||
          row.getReceiverClassID() != header.getReceiverClassID() ||
          row.getSlot() != header.getSlot() ||
          row.getSignatureID() != header.getSignatureID())
        return false;
    }
    previousCall = header.getCallID();
    contracts.erase(contract);
  }
  return contracts.empty();
}

bool design::validateInitializers(const Database &database) {
  if (!database.initializerBindingCount)
    return true;
  using namespace talos::reflection;
  std::unordered_map<uint64_t, uint32_t> units;
  for (uint32_t index = 0; index != database.objectCount; ++index) {
    const uint8_t *object =
        database.data + database.objects + uint64_t{index} * kObjectSize;
    if (recordKind(object) == TALOS_RT_DESIGN_RECORD_FUNCTION ||
        recordKind(object) == TALOS_RT_DESIGN_RECORD_PROCESS)
      if (!units.emplace(read64(object + 8), index).second)
        return false;
  }
  // Public class members and event arrays replace their physical backing.
  std::unordered_map<uint32_t, uint32_t> canonicalStorage;
  std::unordered_set<uint32_t> replacedStorage;
  for (uint64_t index = 0; index != database.classMemberBindingCount; ++index) {
    ClassMemberBindingView row(database.data + database.classMemberBindings +
                               index * kClassMemberBindingSize);
    if (!(row.getFlags() & 1) || (row.getFlags() & 2) ||
        row.getStorageIndexAndTable() == UINT32_MAX)
      continue;
    uint64_t owner = 0;
    if (!packedObjectReferenceOffset(database, row.getOwnerIndexAndTable(),
                                     owner))
      return false;
    if (objectReferenceVPIKind(database, owner) ==
        static_cast<uint32_t>(VPIObjectKind::ClassTypespec))
      canonicalStorage.emplace(row.getMemberIndexAndTable(),
                               row.getStorageIndexAndTable());
    replacedStorage.insert(row.getStorageIndexAndTable());
  }
  for (uint64_t index = 0; index != database.eventArrayStorageBindingCount;
       ++index) {
    EventArrayStorageBindingView row(database.data +
                                     database.eventArrayStorageBindings +
                                     index * kEventArrayStorageBindingSize);
    uint32_t storage = 0;
    if (!tryPackTableIndex(TableKind::Object, row.getStorageIndex(), storage))
      return false;
    canonicalStorage.emplace(row.getArrayIndexAndTable(), storage);
    replacedStorage.insert(storage);
  }
  uint64_t previous = 0;
  std::unordered_set<uint32_t> sources;
  for (uint64_t index = 0; index != database.initializerBindingCount; ++index) {
    InitializerBindingView row(database.data + database.initializerBindings +
                               index * kInitializerBindingSize);
    auto unitIndex = units.find(row.getCodeUnitID());
    uint32_t source = row.getSourceIndexAndTable();
    uint64_t offset = 0;
    if (!row.getCodeUnitID() || row.getCodeUnitID() > INT64_MAX ||
        (index && row.getCodeUnitID() <= previous) || row.getReserved() ||
        unitIndex == units.end() || !sources.insert(source).second ||
        replacedStorage.count(source) ||
        !packedObjectReferenceOffset(database, source, offset) ||
        initializerSourceScope(database, source) == UINT32_MAX)
      return false;
    uint32_t callableSource = 0;
    uint64_t callableOffset = 0;
    if (findCallableSource(database, unitIndex->second, callableSource,
                           callableOffset))
      return false;
    const uint8_t *unit = database.data + database.objects +
                          uint64_t{unitIndex->second} * kObjectSize;
    if (recordKind(unit) != TALOS_RT_DESIGN_RECORD_FUNCTION ||
        recordVPIKind(unit) ||
        !(read32(unit + 4) & TALOS_RT_DESIGN_CAP_INTERNAL))
      return false;
    if (auto canonical = canonicalStorage.find(source);
        canonical != canonicalStorage.end())
      if (!packedObjectReferenceOffset(database, canonical->second, offset))
        return false;
    if (isStaticObjectOffset(database, offset) ||
        recordKind(database.data + offset) != TALOS_RT_DESIGN_RECORD_STORAGE ||
        read64(database.data + offset + 16) != read64(unit + 16))
      return false;
    previous = row.getCodeUnitID();
  }
  return true;
}

bool design::validateCodeUnitScopes(
    const Database &database,
    const std::unordered_map<uint32_t, std::string_view> &fixedNames) {
  using namespace talos::reflection;
  std::unordered_map<uint64_t, uint32_t> units;
  for (uint32_t index = 0; index != database.objectCount; ++index) {
    const uint8_t *unit =
        database.data + database.objects + uint64_t{index} * kObjectSize;
    if (recordKind(unit) == TALOS_RT_DESIGN_RECORD_PROCESS ||
        recordKind(unit) == TALOS_RT_DESIGN_RECORD_FUNCTION)
      if (!units.emplace(read64(unit + 8), index).second)
        return false;
  }
  uint64_t previous = 0;
  std::unordered_set<uint32_t> sources;
  for (uint64_t index = 0; index != database.codeUnitScopeBindingCount;
       ++index) {
    CodeUnitScopeBindingView row(database.data +
                                 database.codeUnitScopeBindings +
                                 index * kCodeUnitScopeBindingSize);
    auto found = units.find(row.getCodeUnitID());
    uint64_t sourceOffset = 0;
    const uint32_t source = row.getSourceIndexAndTable();
    if (!row.getCodeUnitID() || row.getCodeUnitID() > INT64_MAX ||
        (index && row.getCodeUnitID() <= previous) || row.getFlags() > 1 ||
        found == units.end() || !sources.insert(source).second ||
        !packedObjectReferenceOffset(database, source, sourceOffset))
      return false;
    const uint8_t *unit = database.data + database.objects +
                          uint64_t{found->second} * kObjectSize;
    const uint8_t *target = database.data + sourceOffset;
    bool compact = isStaticObjectOffset(database, sourceOffset);
    if (recordVPIKind(unit) ||
        !(read32(unit + 4) & TALOS_RT_DESIGN_CAP_INTERNAL) ||
        (!compact &&
         recordKind(target) != TALOS_RT_DESIGN_RECORD_STATIC_OBJECT))
      return false;
    const uint32_t kind = objectReferenceVPIKind(database, sourceOffset);
    const bool functionABI =
        recordKind(unit) == TALOS_RT_DESIGN_RECORD_FUNCTION;
    if (row.getFlags() && !functionABI)
      return false;
    if (kind != static_cast<uint32_t>(functionABI && !row.getFlags()
                                          ? VPIObjectKind::Function
                                          : VPIObjectKind::Task))
      return false;
    uint64_t sourceScope =
        compact ? database.scopes + uint64_t{read32(target + 8)} * kScopeSize
                : read64(target + 16);
    uint64_t sourceName =
        compact ? database.strings + read32(target + 16) : read64(target + 40);
    std::string_view unitHierarchy, sourceHierarchy;
    auto name = fixedNames.find(source);
    if (sourceScope != read64(unit + 16) ||
        !getString(database, read64(unit + 40), unitHierarchy) ||
        !getString(database, sourceName, sourceHierarchy) ||
        unitHierarchy != sourceHierarchy || name == fixedNames.end() ||
        name->second.empty())
      return false;
    previous = row.getCodeUnitID();
  }
  return true;
}

// A member is named by its path in the interface, such as `g[0].f` for one that
// a generate block declares, and its declaration and calls by the last name.
// The path spells an escaped name with its backslash and the space that ends it
// (IEEE 1800-2023 5.6.1).
static bool namesInterfaceMember(std::string_view member,
                                 std::string_view name) {
  auto consume = [&member](std::string_view suffix) {
    if (member.size() < suffix.size() ||
        member.substr(member.size() - suffix.size()) != suffix)
      return false;
    member.remove_suffix(suffix.size());
    return true;
  };
  const bool escaped = consume(" ");
  return !name.empty() && consume(name) && (!escaped || consume("\\")) &&
         (member.empty() || member.back() == '.');
}

// Interface targets come from declaration-owned nominal membership, not a
// caller-authored candidate list. Original source signatures are retained as
// independent callable facts and checked for every declaration/provider pair.
bool design::validateInterfaceCallDispatch(
    const Database &database,
    const std::unordered_map<uint32_t, std::string_view> &fixedNames) {
  using namespace talos::reflection;
  auto memberAt = [&](uint32_t index) {
    return InterfaceCallableView(database.data + database.interfaceCallables +
                                 uint64_t{index} * kInterfaceCallableSize);
  };
  auto isNominal = [&](uint32_t packed) {
    uint64_t offset = 0;
    uint32_t root = UINT32_MAX;
    if (!packedObjectReferenceOffset(database, packed, offset) ||
        objectReferenceVPIKind(database, offset) !=
            static_cast<uint32_t>(VPIObjectKind::InterfaceTypespec) ||
        !findSemanticRootBinding(database, packed, root) ||
        root >= database.semanticTypeCount)
      return false;
    const uint8_t *semantic = database.data + database.semanticTypes +
                              uint64_t{root} * kSemanticTypeSize;
    std::string_view modport;
    return (read32(semantic) & UINT32_C(0xff)) ==
               TALOS_RT_DESIGN_SEMANTIC_VIRTUAL_INTERFACE &&
           read32(semantic + 12) == UINT32_MAX &&
           read32(semantic + 16) == packed &&
           getString(database, database.strings + read32(semantic + 24),
                     modport) &&
           modport.empty();
  };
  std::vector<std::string_view> names;
  std::unordered_map<uint32_t, uint32_t> nominalInstanceCounts;
  std::pair<uint32_t, std::string_view> previousMember{};
  for (uint32_t i = 0; i != database.interfaceCallableCount; ++i) {
    auto member = memberAt(i);
    std::string_view name;
    if (!getString(database, database.strings + member.getNameOffset(), name) ||
        name.empty() || name.size() != member.getNameSize() ||
        (member.getNameOffset() &&
         database.data[database.strings + member.getNameOffset() - 1]) ||
        member.getFlags() > 1 || !member.getSignatureID() ||
        member.getReserved() ||
        (member.getKind() != static_cast<uint16_t>(VPIObjectKind::Task) &&
         member.getKind() != static_cast<uint16_t>(VPIObjectKind::Function)) ||
        !isNominal(member.getTypeIndexAndTable()))
      return false;
    auto key = std::pair(member.getTypeIndexAndTable(), name);
    if (i && key <= previousMember)
      return false;
    previousMember = key;
    names.push_back(name);
    nominalInstanceCounts.try_emplace(member.getTypeIndexAndTable(), 0);
  }
  std::unordered_map<uint32_t, uint32_t> instanceTypes;
  uint32_t previousScope = 0;
  for (uint32_t i = 0; i != database.interfaceInstanceCount; ++i) {
    InterfaceInstanceView instance(database.data + database.interfaceInstances +
                                   uint64_t{i} * kInterfaceInstanceSize);
    auto nominal = nominalInstanceCounts.find(instance.getTypeIndexAndTable());
    if (instance.getScopeIndex() >= database.scopeCount ||
        (i && instance.getScopeIndex() <= previousScope) ||
        nominal == nominalInstanceCounts.end() ||
        recordVPIKind(database.data + database.scopes +
                      uint64_t{instance.getScopeIndex()} * kScopeSize) !=
            static_cast<uint32_t>(VPIObjectKind::Interface))
      return false;
    instanceTypes.emplace(instance.getScopeIndex(),
                          instance.getTypeIndexAndTable());
    ++nominal->second;
    previousScope = instance.getScopeIndex();
  }
  std::unordered_map<uint32_t, std::pair<uint32_t, uint32_t>> signatures;
  uint32_t previousUnit = 0;
  for (uint32_t i = 0; i != database.callableSignatureBindingCount; ++i) {
    CallableSignatureBindingView binding(
        database.data + database.callableSignatureBindings +
        uint64_t{i} * kCallableSignatureBindingSize);
    uint32_t packed = 0;
    uint64_t source = 0;
    if ((i && binding.getCodeUnitIndex() <= previousUnit) ||
        !binding.getSignatureID() || (binding.getFlags() & ~UINT32_C(3)) ||
        !findCallableSource(database, binding.getCodeUnitIndex(), packed,
                            source) ||
        ((binding.getFlags() & 2) &&
         (!(binding.getFlags() & 1) ||
          objectReferenceVPIKind(database, source) !=
              static_cast<uint32_t>(VPIObjectKind::Task))))
      return false;
    signatures.emplace(binding.getCodeUnitIndex(),
                       std::pair(binding.getSignatureID(), binding.getFlags()));
    previousUnit = binding.getCodeUnitIndex();
  }
  std::unordered_set<uint32_t> usedSignatures;
  auto unitMatches = [&](uint32_t index, uint32_t kind, uint32_t signature) {
    auto found = signatures.find(index);
    uint32_t packed = 0;
    uint64_t source = 0;
    if (found == signatures.end() || found->second.first != signature ||
        !findCallableSource(database, index, packed, source) ||
        objectReferenceVPIKind(database, source) != kind)
      return false;
    usedSignatures.insert(index);
    return true;
  };
  std::vector<uint32_t> memberCounts(database.interfaceCallableCount, 0);
  std::pair<uint32_t, uint32_t> previousBinding{};
  for (uint32_t i = 0; i != database.interfaceCallableBindingCount; ++i) {
    InterfaceCallableBindingView binding(
        database.data + database.interfaceCallableBindings +
        uint64_t{i} * kInterfaceCallableBindingSize);
    auto key = std::pair(binding.getMemberIndex(), binding.getScopeIndex());
    auto instance = instanceTypes.find(binding.getScopeIndex());
    if ((i && key <= previousBinding) ||
        binding.getMemberIndex() >= database.interfaceCallableCount ||
        instance == instanceTypes.end())
      return false;
    auto member = memberAt(binding.getMemberIndex());
    if (instance->second != member.getTypeIndexAndTable() ||
        !unitMatches(binding.getDeclarationIndex(), member.getKind(),
                     member.getSignatureID()) ||
        !unitMatches(binding.getImplementationIndex(), member.getKind(),
                     member.getSignatureID()) ||
        (!member.getFlags() &&
         binding.getDeclarationIndex() != binding.getImplementationIndex()))
      return false;
    uint32_t declarationFlags =
        signatures.at(binding.getDeclarationIndex()).second;
    bool external = declarationFlags & 1;
    bool forkJoin = declarationFlags & 2;
    bool self =
        binding.getDeclarationIndex() == binding.getImplementationIndex();
    if (external != static_cast<bool>(member.getFlags()) ||
        (external && self != forkJoin) ||
        (!self && signatures.at(binding.getImplementationIndex()).second))
      return false;
    uint32_t packed = 0;
    uint64_t declaration = 0;
    if (!findCallableSource(database, binding.getDeclarationIndex(), packed,
                            declaration))
      return false;
    uint64_t scope =
        isStaticObjectOffset(database, declaration)
            ? database.scopes +
                  uint64_t{read32(database.data + declaration + 8)} * kScopeSize
            : read64(database.data + declaration + 16);
    if (scope !=
        database.scopes + uint64_t{binding.getScopeIndex()} * kScopeSize)
      return false;
    auto name = fixedNames.find(packed);
    if (name == fixedNames.end() ||
        !namesInterfaceMember(names[binding.getMemberIndex()], name->second))
      return false;
    ++memberCounts[binding.getMemberIndex()];
    previousBinding = key;
  }
  if (usedSignatures.size() != signatures.size())
    return false;
  for (uint32_t i = 0; i != database.interfaceCallableCount; ++i)
    if (memberCounts[i] !=
        nominalInstanceCounts.at(memberAt(i).getTypeIndexAndTable()))
      return false;

  std::unordered_map<uint64_t, uint32_t> contracts;
  for (uint64_t i = 0; i != database.callSiteBindingCount; ++i) {
    CallSiteBindingView call(database.data + database.callSiteBindings +
                             i * kCallSiteBindingSize);
    if (call.getFlags() & 4)
      contracts.emplace(call.getID(), call.getObjectIndexAndTable());
  }
  std::vector<bool> usedMembers(database.interfaceCallableCount, false);
  uint64_t previousCall = 0;
  for (uint64_t i = 0; i != database.interfaceCallBindingCount; ++i) {
    InterfaceCallBindingView binding(database.data +
                                     database.interfaceCallBindings +
                                     i * kInterfaceCallBindingSize);
    auto call = contracts.find(binding.getCallID());
    if (!binding.getCallID() || binding.getCallID() <= previousCall ||
        call == contracts.end() || binding.getAccess() > 2 ||
        binding.getMemberIndex() >= database.interfaceCallableCount)
      return false;
    auto member = memberAt(binding.getMemberIndex());
    uint32_t packed = call->second;
    uint32_t kind = 0;
    if (unpackTableIndexKind(packed) == TableKind::Statement) {
      kind = read16(database.data + database.statements +
                    uint64_t{unpackTableIndex(packed)} * kStatementSize + 36);
    } else {
      const uint8_t *object = database.data + database.objects +
                              uint64_t{unpackTableIndex(packed)} * kObjectSize;
      kind = recordVPIKind(object);
      std::string_view name;
      if (!getString(database, read64(object + 40), name) ||
          !namesInterfaceMember(names[binding.getMemberIndex()], name))
        return false;
    }
    bool task = kind == static_cast<uint32_t>(VPIObjectKind::TaskCall) ||
                kind == static_cast<uint32_t>(VPIObjectKind::MethodTaskCall);
    bool function =
        kind == static_cast<uint32_t>(VPIObjectKind::FuncCall) ||
        kind == static_cast<uint32_t>(VPIObjectKind::MethodFuncCall);
    if ((!task && !function) ||
        member.getKind() !=
            static_cast<uint16_t>(task ? VPIObjectKind::Task
                                       : VPIObjectKind::Function) ||
        (binding.getAccess() == 2 && !member.getFlags()))
      return false;
    auto name = fixedNames.find(packed);
    if (name != fixedNames.end() &&
        !namesInterfaceMember(names[binding.getMemberIndex()], name->second))
      return false;
    usedMembers[binding.getMemberIndex()] = true;
    previousCall = binding.getCallID();
    contracts.erase(call);
  }
  return contracts.empty() &&
         std::all_of(usedMembers.begin(), usedMembers.end(),
                     [](bool used) { return used; });
}

bool design::validateLexicalInheritance(
    const Database &database,
    const std::unordered_map<uint32_t, std::string_view> &fixedNames) {
  using namespace talos::reflection;
  using Kind = VPIObjectKind;
  using Rel = VPIRelationKind;
  constexpr uint32_t missing = UINT32_MAX;
  auto relationEndpoint = [](TableKind table, uint32_t index) {
    return (static_cast<uint32_t>(table) << 30) | index;
  };
  auto offsetFor = [&](uint32_t packed) {
    uint64_t offset = 0;
    return packedObjectReferenceOffset(database, packed, offset) ? offset : 0;
  };
  auto kindFor = [&](uint32_t packed) {
    uint64_t offset = offsetFor(packed);
    return offset ? objectReferenceVPIKind(database, offset) : 0u;
  };
  auto capsFor = [&](uint32_t packed) {
    uint64_t offset = offsetFor(packed);
    if (!offset)
      return 0u;
    return isStaticObjectOffset(database, offset)
               ? compactStaticCapabilities(database.data + offset)
           : recordKind(database.data + offset) ==
                   TALOS_RT_DESIGN_RECORD_STATIC_OBJECT
               ? read32(database.data + offset + 4)
               : 0u;
  };
  auto scopeFor = [&](uint32_t packed) {
    uint64_t offset = offsetFor(packed);
    if (!offset)
      return uint64_t{0};
    return isStaticObjectOffset(database, offset)
               ? database.scopes +
                     uint64_t{read32(database.data + offset + 8)} * kScopeSize
               : read64(database.data + offset + 16);
  };
  auto isUnnamed = [&](uint32_t packed) {
    uint64_t offset = offsetFor(packed);
    if (!offset)
      return false;
    uint64_t name = isStaticObjectOffset(database, offset)
                        ? database.strings + read32(database.data + offset + 16)
                        : read64(database.data + offset + 40);
    std::string_view value;
    return getString(database, name, value) && value.empty();
  };
  auto handle = [&](uint32_t packed, uint32_t selector) {
    auto table = unpackTableIndexKind(packed);
    auto index = unpackTableIndex(packed);
    auto position = lowerBoundRelation(database, table, index, selector, false);
    if (position == database.relationCount)
      return missing;
    auto relation = relationAt(database, position);
    return relationMatches(relation, table, index, selector, false)
               ? relation.getTargetIndexAndTable()
               : missing;
  };
  auto iterate = [&](uint32_t packed, uint32_t selector) {
    std::vector<uint32_t> result;
    auto table = unpackTableIndexKind(packed);
    auto index = unpackTableIndex(packed);
    auto position = lowerBoundRelation(database, table, index, selector, true);
    while (position < database.relationCount) {
      auto relation = relationAt(database, position++);
      if (!relationMatches(relation, table, index, selector, true))
        break;
      result.push_back(relation.getTargetIndexAndTable());
    }
    return result;
  };
  auto isLocalParameter = [&](uint32_t packed) {
    for (uint64_t index = 0; index != database.fixedPropertyCount; ++index) {
      const uint8_t *property =
          database.data + database.fixedProperties + index * kFixedPropertySize;
      if (read32(property) == packed && read16(property + 4) == 70)
        return read64(property + 8) != 0;
    }
    return false;
  };
  std::unordered_set<uint32_t> types, assignments, clauses;
  std::unordered_map<uint32_t, uint32_t> assignmentOwners, typeOccurrences,
      clauseOwners;
  for (uint32_t index = 0; index != database.objectCount; ++index) {
    const uint8_t *object =
        database.data + database.objects + uint64_t{index} * kObjectSize;
    if (recordKind(object) != TALOS_RT_DESIGN_RECORD_STATIC_OBJECT)
      continue;
    uint32_t packed = relationEndpoint(TableKind::Object, index);
    uint32_t caps = read32(object + 4), kind = recordVPIKind(object);
    if (kind == static_cast<uint32_t>(Kind::Extends))
      clauses.insert(packed);
    if (!(caps & lexicalInheritanceFlags) &&
        kind != static_cast<uint32_t>(Kind::Extends))
      continue;
    if (read64(object + 48) != 0 || read64(object + 56) != 0 ||
        read64(object + 64) != 0 || read64(object + 72) != 0 ||
        read64(object + 80) != 0)
      return false;
    uint32_t semantic = 0;
    if (findSemanticRootBinding(database, packed, semantic))
      return false;
    if (caps & TALOS_RT_DESIGN_CAP_LEXICAL_CLASS_TYPESPEC) {
      if (kind != static_cast<uint32_t>(Kind::ClassTypespec) ||
          (caps & ~(TALOS_RT_DESIGN_CAP_LEXICAL_CLASS_TYPESPEC |
                    TALOS_RT_DESIGN_CAP_UNAVAILABLE_CLASS_PARAMETERS)) != 0)
        return false;
      auto name = fixedNames.find(packed);
      std::string_view recordName;
      if (name == fixedNames.end() || name->second.empty() ||
          !getString(database, read64(object + 40), recordName) ||
          name->second != recordName)
        return false;
      types.insert(packed);
    } else if (caps &
               (TALOS_RT_DESIGN_CAP_DEFAULT_CLASS_PARAMETER_ASSIGNMENT |
                TALOS_RT_DESIGN_CAP_EXPLICIT_CLASS_PARAMETER_ASSIGNMENT)) {
      bool originalDefault =
          caps & TALOS_RT_DESIGN_CAP_DEFAULT_CLASS_PARAMETER_ASSIGNMENT;
      uint32_t allowed =
          originalDefault
              ? TALOS_RT_DESIGN_CAP_DEFAULT_CLASS_PARAMETER_ASSIGNMENT
              : TALOS_RT_DESIGN_CAP_EXPLICIT_CLASS_PARAMETER_ASSIGNMENT |
                    TALOS_RT_DESIGN_CAP_UNAVAILABLE_CLASS_PARAMETER_RHS;
      if (kind != static_cast<uint32_t>(Kind::ParamAssign) || (caps & ~allowed))
        return false;
      assignments.insert(packed);
    } else if (kind != static_cast<uint32_t>(Kind::Extends) ||
               (caps &
                ~(TALOS_RT_DESIGN_CAP_UNAVAILABLE_CLASS_BASE |
                  TALOS_RT_DESIGN_CAP_UNAVAILABLE_CONSTRUCTOR_ARGUMENTS)) !=
                   0) {
      return false;
    }
  }
  for (uint64_t index = 0; index != database.fixedPropertyCount; ++index) {
    const uint8_t *property =
        database.data + database.fixedProperties + index * kFixedPropertySize;
    uint32_t source = read32(property);
    if ((types.count(source) && read16(property + 4) != 2) ||
        (assignments.count(source) && read16(property + 4) != 21) ||
        (capsFor(source) &
         (TALOS_RT_DESIGN_CAP_UNAVAILABLE_CLASS_BASE |
          TALOS_RT_DESIGN_CAP_UNAVAILABLE_CONSTRUCTOR_ARGUMENTS)))
      return false;
  }
  for (uint64_t index = 0; index != database.relationCount; ++index) {
    auto relation = relationAt(database, index);
    uint32_t packedSource = relation.getSourceKindAndTable();
    auto table = unpackRelationSourceTable(packedSource);
    uint32_t from = relationEndpoint(table, relation.getSourceIndex());
    uint32_t to = relation.getTargetIndexAndTable();
    uint32_t selector = relation.getSelector();
    bool many = relationSourceIsIterate(packedSource);
    if (types.count(from)) {
      bool allowed =
          (!many && (selector == static_cast<uint32_t>(Kind::ClassDefn) ||
                     selector == static_cast<uint32_t>(Rel::ScopeRel) ||
                     selector == static_cast<uint32_t>(Rel::ExtendsRel))) ||
          (many && (selector == static_cast<uint32_t>(Kind::ParamAssign) ||
                    selector == static_cast<uint32_t>(Kind::Parameter)));
      if (!allowed)
        return false;
      if (many && selector == static_cast<uint32_t>(Kind::ParamAssign) &&
          (!assignments.count(to) ||
           !assignmentOwners.emplace(to, from).second))
        return false;
    }
    if (types.count(to)) {
      if (many)
        return false;
      if (selector == static_cast<uint32_t>(Kind::ClassTypespec) &&
          clauses.count(from)) {
        if (!typeOccurrences.emplace(to, from).second)
          return false;
      } else if (!(selector == static_cast<uint32_t>(Rel::ExtendsRel) &&
                   types.count(from)) &&
                 !(selector == static_cast<uint32_t>(Rel::ScopeRel) &&
                   assignments.count(from))) {
        return false;
      }
    }
    if (assignments.count(to) &&
        (!many || selector != static_cast<uint32_t>(Kind::ParamAssign) ||
         !types.count(from)))
      return false;
    if (assignments.count(from) &&
        (many || (selector != static_cast<uint32_t>(Rel::LhsRel) &&
                  selector != static_cast<uint32_t>(Rel::RhsRel) &&
                  selector != static_cast<uint32_t>(Rel::ScopeRel))))
      return false;
    if (clauses.count(to) && !many &&
        selector == static_cast<uint32_t>(Rel::ExtendsRel)) {
      if (kindFor(from) != static_cast<uint32_t>(Kind::ClassDefn) ||
          !clauseOwners.emplace(to, from).second)
        return false;
    }
  }
  for (uint32_t clause : clauses) {
    uint32_t owner = handle(clause, static_cast<uint32_t>(Kind::ClassDefn));
    auto incoming = clauseOwners.find(clause);
    if (incoming == clauseOwners.end() || incoming->second != owner ||
        kindFor(owner) != static_cast<uint32_t>(Kind::ClassDefn) ||
        scopeFor(clause) != scopeFor(owner))
      return false;
    uint32_t base = handle(clause, static_cast<uint32_t>(Kind::ClassTypespec));
    bool unavailable =
        capsFor(clause) & TALOS_RT_DESIGN_CAP_UNAVAILABLE_CLASS_BASE;
    if (unavailable ? base != missing : base == missing)
      return false;
    if ((capsFor(clause) &
         TALOS_RT_DESIGN_CAP_UNAVAILABLE_CONSTRUCTOR_ARGUMENTS) &&
        !iterate(clause, static_cast<uint32_t>(Rel::ArgumentRel)).empty())
      return false;
  }
  std::unordered_map<uint32_t, uint32_t> actualTypeOwners;
  for (uint32_t type : types) {
    uint32_t owner = handle(type, static_cast<uint32_t>(Rel::ScopeRel));
    uint32_t definition = handle(type, static_cast<uint32_t>(Kind::ClassDefn));
    auto occurrence = typeOccurrences.find(type);
    if (kindFor(owner) != static_cast<uint32_t>(Kind::ClassDefn) ||
        kindFor(definition) != static_cast<uint32_t>(Kind::ClassDefn) ||
        owner == definition || scopeFor(type) != scopeFor(owner) ||
        occurrence == typeOccurrences.end() ||
        handle(occurrence->second, static_cast<uint32_t>(Kind::ClassDefn)) !=
            owner)
      return false;
    auto definitionName = fixedNames.find(definition);
    if (definitionName == fixedNames.end() ||
        definitionName->second != fixedNames.at(type))
      return false;
    auto actuals = iterate(type, static_cast<uint32_t>(Kind::ParamAssign));
    auto formals = iterate(definition, static_cast<uint32_t>(Kind::Parameter));
    if (iterate(type, static_cast<uint32_t>(Kind::Parameter)) != formals)
      return false;
    formals.erase(
        std::remove_if(formals.begin(), formals.end(), isLocalParameter),
        formals.end());
    if (capsFor(type) & TALOS_RT_DESIGN_CAP_UNAVAILABLE_CLASS_PARAMETERS) {
      if (!actuals.empty())
        return false;
    } else {
      if (actuals.size() != formals.size())
        return false;
      for (size_t index = 0; index != actuals.size(); ++index) {
        if (scopeFor(actuals[index]) != scopeFor(type) ||
            handle(actuals[index], static_cast<uint32_t>(Rel::ScopeRel)) !=
                type ||
            handle(actuals[index], static_cast<uint32_t>(Rel::LhsRel)) !=
                formals[index])
          return false;
        uint32_t actual = actuals[index];
        uint32_t rhs = handle(actual, static_cast<uint32_t>(Rel::RhsRel));
        uint32_t caps = capsFor(actual);
        if (caps & TALOS_RT_DESIGN_CAP_DEFAULT_CLASS_PARAMETER_ASSIGNMENT) {
          if (rhs !=
              handle(formals[index], static_cast<uint32_t>(Rel::ExprRel)))
            return false;
          continue;
        }
        if (caps & TALOS_RT_DESIGN_CAP_UNAVAILABLE_CLASS_PARAMETER_RHS) {
          if (rhs != missing)
            return false;
          continue;
        }
        if (rhs == missing)
          return false;
        bool typeActual = kindFor(formals[index]) ==
                          static_cast<uint32_t>(Kind::TypeParameter);
        uint32_t rhsKind = kindFor(rhs);
        if (rhsKind == static_cast<uint32_t>(typeActual ? Kind::TypeParameter
                                                        : Kind::Parameter)) {
          auto derivedParameters =
              iterate(owner, static_cast<uint32_t>(Kind::Parameter));
          if (std::find(derivedParameters.begin(), derivedParameters.end(),
                        rhs) == derivedParameters.end() ||
              isLocalParameter(rhs))
            return false;
        } else if (typeActual) {
          if (!vpiObjectSetContains(VPIObjectSetID::ConcreteTypespecObjects,
                                    rhsKind) ||
              (capsFor(rhs) & TALOS_RT_DESIGN_CAP_NAMED_TYPESPEC) ||
              !isUnnamed(rhs) || scopeFor(rhs) != scopeFor(actual) ||
              !actualTypeOwners.emplace(rhs, actual).second)
            return false;
        } else if ((rhsKind != static_cast<uint32_t>(Kind::Constant) &&
                    rhsKind != static_cast<uint32_t>(Kind::Operation)) ||
                   scopeFor(rhs) != scopeFor(actual)) {
          return false;
        }
      }
    }
    uint32_t inheritedClause =
        handle(definition, static_cast<uint32_t>(Rel::ExtendsRel));
    uint32_t expectedBase =
        inheritedClause == missing
            ? missing
            : handle(inheritedClause,
                     static_cast<uint32_t>(Kind::ClassTypespec));
    if (handle(type, static_cast<uint32_t>(Rel::ExtendsRel)) != expectedBase)
      return false;
    std::unordered_set<uint32_t> seen;
    uint32_t cursor = type;
    while (types.count(cursor)) {
      if (!seen.insert(cursor).second)
        return false;
      cursor = handle(cursor, static_cast<uint32_t>(Rel::ExtendsRel));
    }
  }
  for (uint64_t index = 0; index != database.relationCount; ++index) {
    auto relation = relationAt(database, index);
    auto owner = actualTypeOwners.find(relation.getTargetIndexAndTable());
    if (owner == actualTypeOwners.end())
      continue;
    uint32_t source = relationEndpoint(
        unpackRelationSourceTable(relation.getSourceKindAndTable()),
        relation.getSourceIndex());
    bool reverseEnum =
        !relationSourceIsIterate(relation.getSourceKindAndTable()) &&
        relation.getSelector() == static_cast<uint32_t>(Kind::EnumTypespec) &&
        kindFor(source) == static_cast<uint32_t>(Kind::EnumConst);
    if (reverseEnum) {
      auto members =
          iterate(owner->first, static_cast<uint32_t>(Kind::EnumConst));
      if (std::find(members.begin(), members.end(), source) == members.end())
        return false;
    } else if (source != owner->second ||
               relationSourceIsIterate(relation.getSourceKindAndTable()) ||
               relation.getSelector() != static_cast<uint32_t>(Rel::RhsRel)) {
      return false;
    }
  }
  return assignmentOwners.size() == assignments.size();
}
