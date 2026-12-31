//===- DesignDatabaseBindings.cpp - Storage and statement bindings --------===//
//
// DatabaseValidator's sections for storage, events, modports, class members,
// frozen values, statements, calls, static objects and definitions.
//
//===----------------------------------------------------------------------===//

#include "DesignDatabaseValidator.h"

using namespace talos::runtime::design;

namespace {

bool validPathTimingPayload(const uint8_t *payload, uint32_t flags,
                            uint64_t width, uint64_t size) {
  using namespace talos::reflection;
  if (flags & pathTimingSDF) {
    if (size < 8 || read64(payload + size - 8) > UINT32_MAX)
      return false;
    size -= 8;
  }
  uint64_t count = width / 64;
  if (width % 64 || count > 12 || !talos::timing::isPathDelayCount(count))
    return false;
  unsigned active =
      1 + bool(flags & pathTimingReject) + bool(flags & pathTimingError);
  bool hasMap = flags & pathTimingCornerMap;
  uint64_t bankSize = count * 8, mapSize = hasMap ? 8 : 0;
  if (size < active * bankSize + mapSize || (size - mapSize) % bankSize ||
      (size - mapSize) / bankSize > 12 ||
      (!hasMap && size != active * bankSize) ||
      ((flags & pathTimingPulseInvariant) &&
       !(flags & pathTimingDelayInvariant) &&
       (!(flags & pathTimingReject) || !(flags & pathTimingError))))
    return false;
  unsigned banks = (size - mapSize) / bankSize;
  auto at = [&](unsigned bank) { return payload + bankSize * bank; };
  for (unsigned bank = 0; bank != banks; ++bank) {
    for (uint64_t offset = 0; offset != bankSize; offset += 8)
      if (read64(at(bank) + offset) > INT64_MAX)
        return false;
    // Active reject and error can be equal to each other in older images.
    for (unsigned other = 0; other != bank; ++other)
      if ((bank >= active || other == 0) &&
          std::memcmp(at(bank), at(other), bankSize) == 0)
        return false;
  }
  auto ordered = [&](unsigned reject, unsigned error) {
    for (uint64_t offset = 0; offset != bankSize; offset += 8)
      if (read64(at(reject) + offset) > read64(at(error) + offset))
        return false;
    return true;
  };
  if (!ordered(pathTimingBankIndex(flags, 1), pathTimingBankIndex(flags, 2)))
    return false;
  if (!hasMap)
    return true;
  uint64_t map = read64(payload + size - mapSize);
  if (map >> 36)
    return false;
  unsigned used = (1u << active) - 1;
  std::array<unsigned, 3> available{};
  bool explicitCorners = false;
  for (unsigned bank = 0; bank != 3; ++bank) {
    bool invariant =
        flags & (bank ? pathTimingPulseInvariant : pathTimingDelayInvariant);
    for (unsigned corner = 0; corner != 3; ++corner) {
      unsigned index = pathTimingCornerIndex(map, bank, corner);
      if (invariant && index != pathTimingBankIndex(flags, bank))
        return false;
      if (index == pathTimingMissingCorner)
        continue;
      if (index >= banks)
        return false;
      used |= 1u << index;
      ++available[bank];
      explicitCorners |= !invariant;
    }
    if (available[bank] && available[bank] != 3)
      return false;
  }
  if (!explicitCorners || used != (1u << banks) - 1 ||
      available[1] != available[2])
    return false;
  if (available[1])
    for (unsigned corner = 0; corner != 3; ++corner)
      if (!ordered(pathTimingCornerIndex(map, 1, corner),
                   pathTimingCornerIndex(map, 2, corner)))
        return false;
  for (unsigned corner = 0; corner != 3; ++corner) {
    bool match = true;
    for (unsigned bank = 0; bank != 3; ++bank)
      if (available[bank])
        match &= std::memcmp(at(pathTimingBankIndex(flags, bank)),
                             at(pathTimingCornerIndex(map, bank, corner)),
                             bankSize) == 0;
    if (match)
      return true;
  }
  return false;
}

bool realSpellingMatchesBits(std::string_view spelling, uint64_t expected) {
  // The string table supplies the NUL terminator. Only spellings containing
  // digit separators need a temporary buffer.
  const char *text = spelling.data();
  std::string digits;
  if (spelling.find('_') != std::string_view::npos) {
    digits.reserve(spelling.size());
    for (char byte : spelling)
      if (byte != '_')
        digits.push_back(byte);
    text = digits.c_str();
  }
  // IEEE 1800-2023 5.7.2. Decode the retained binary64 literal independently
  // of the caller's rounding mode and floating-point exceptions.
  std::fenv_t environment;
  bool saved = std::feholdexcept(&environment) == 0;
  if (saved && std::fesetround(FE_TONEAREST) != 0) {
    std::fesetenv(&environment);
    return false;
  }
  int savedErrno = errno;
  double value = talos_rt_parse_real_in_c_locale(text);
  errno = savedErrno;
  if (saved)
    std::fesetenv(&environment);
  uint64_t bits = 0;
  std::memcpy(&bits, &value, sizeof(bits));
  return bits == expected;
}

} // namespace

bool DatabaseValidator::checkFrameLocals() {
  // Automatic local declarations have immutable source and storage shape,
  // but no allocation until an exact live frame binds an automatic reference.
  std::unordered_map<uint64_t, uint32_t> localCodeUnits;
  if (database.frameLocalBindingCount) {
    for (uint32_t index = 0; index != database.objectCount; ++index) {
      const uint8_t *object =
          database.data + database.objects + uint64_t{index} * kObjectSize;
      if (recordKind(object) != TALOS_RT_DESIGN_RECORD_PROCESS &&
          recordKind(object) != TALOS_RT_DESIGN_RECORD_FUNCTION)
        continue;
      auto [entry, inserted] =
          localCodeUnits.emplace(read64(object + 8), index);
      if (!inserted)
        entry->second = UINT32_MAX;
    }
  }
  std::unordered_map<uint32_t, std::unordered_set<uint32_t>> localOrdinals;
  uint64_t previousLocalID = 0;
  for (uint64_t index = 0; index != database.frameLocalBindingCount; ++index) {
    talos::reflection::FrameLocalBindingView binding(
        database.data + database.frameLocalBindings +
        index * kFrameLocalBindingSize);
    const uint32_t objectIndex = binding.getObjectIndex();
    const uint32_t codeUnitIndex = binding.getOwnerCodeUnitIndex();
    const uint32_t scope = binding.getScopeIndexAndTable();
    if (!binding.getID() || binding.getID() > INT64_MAX ||
        binding.getID() <= previousLocalID ||
        objectIndex >= database.objectCount ||
        codeUnitIndex >= database.objectCount)
      return false;
    previousLocalID = binding.getID();
    const uint8_t *object =
        database.data + database.objects + uint64_t{objectIndex} * kObjectSize;
    const uint8_t *codeUnit = database.data + database.objects +
                              uint64_t{codeUnitIndex} * kObjectSize;
    uint32_t packed = 0;
    if (!talos::reflection::tryPackTableIndex(
            talos::reflection::TableKind::Object, objectIndex, packed) ||
        !frameLocals.count(packed) ||
        !frameLocalOwners.emplace(packed, scope).second ||
        read64(object + 16) != read64(codeUnit + 16))
      return false;
    auto uniqueUnit = localCodeUnits.find(read64(codeUnit + 8));
    if (uniqueUnit == localCodeUnits.end() ||
        uniqueUnit->second != codeUnitIndex)
      return false;
    using talos::reflection::TableKind;
    const uint32_t scopeIndex = talos::reflection::unpackTableIndex(scope);
    switch (talos::reflection::unpackTableIndexKind(scope)) {
    case TableKind::Object:
    case TableKind::StaticObject: {
      uint32_t source = 0;
      uint64_t sourceOffset = 0;
      if (!findCallableSource(database, codeUnitIndex, source, sourceOffset) ||
          source != scope)
        return false;
      break;
    }
    case TableKind::Statement: {
      if (scopeIndex >= database.statementCount)
        return false;
      const uint8_t *statement = database.data + database.statements +
                                 uint64_t{scopeIndex} * kStatementSize;
      if (read32(statement + 8) != codeUnitIndex ||
          !(read16(statement + 38) & TALOS_RT_DESIGN_STATEMENT_SCOPE))
        return false;
      break;
    }
    default:
      return false;
    }
    auto name = fixedNames.find(packed);
    if (name == fixedNames.end() || name->second.empty() ||
        !localNames[scope].insert(name->second).second ||
        !localOrdinals[scope].insert(binding.getOrdinal()).second)
      return false;
  }
  if (frameLocalOwners.size() != frameLocals.size())
    return false;
  for (const auto &[scope, ordinals] : localOrdinals)
    for (uint32_t ordinal = 0; ordinal != ordinals.size(); ++ordinal)
      if (!ordinals.count(ordinal))
        return false;
  return true;
}

bool DatabaseValidator::checkValueLayouts() {
  // Each value layout owns a complete pairing between one semantic value
  // graph and exact normalized storage. Legacy mailbox rows share the proof,
  // but never overlap a common-owner group.
  using LayoutOwnerKind = talos::reflection::ValueLayoutOwnerKind;
  struct ValueLayout {
    uint32_t root = UINT32_MAX;
    uint32_t physicalRoot = UINT32_MAX;
    bool legacy = false;
    std::unordered_map<uint32_t, uint32_t> pairs;
  };
  std::unordered_map<uint64_t, ValueLayout> valueLayouts;
  auto ownerKey = [](LayoutOwnerKind kind, uint32_t index) {
    return (uint64_t{static_cast<uint32_t>(kind)} << 32) | index;
  };
  auto mailboxRoot = [&](uint32_t owner, uint32_t &root) {
    auto canonical = canonicalClassRoots.find(owner);
    if (canonical == canonicalClassRoots.end())
      return false;
    const uint8_t *mailbox = semanticRecord(canonical->second);
    if ((read32(mailbox) & UINT32_C(0xff)) != TALOS_RT_DESIGN_SEMANTIC_MAILBOX)
      return false;
    root = read32(database.data + database.semanticTypeEdges +
                  uint64_t{read32(mailbox + 4)} * kSemanticTypeEdgeSize);
    return true;
  };
  std::unordered_set<uint32_t> classFieldLayoutOwners;
  for (uint64_t index = 0; index != database.classMemberBindingCount; ++index) {
    talos::reflection::ClassMemberBindingView binding(
        database.data + database.classMemberBindings +
        index * kClassMemberBindingSize);
    if ((binding.getFlags() & 2) == 0)
      classFieldLayoutOwners.insert(binding.getMemberIndexAndTable());
  }
  auto reflectedRoot = [&](uint32_t owner, ValueLayout &layout) {
    if (mailboxRoot(owner, layout.root))
      return true;
    uint64_t offset = 0;
    if (!packedObjectReferenceOffset(database, owner, offset) ||
        !isObjectOffset(database, offset) ||
        !findSemanticRootBinding(database, owner, layout.root))
      return false;
    const uint8_t *record = database.data + offset;
    if (recordKind(record) != TALOS_RT_DESIGN_RECORD_STORAGE &&
        !(recordKind(record) == TALOS_RT_DESIGN_RECORD_STATIC_OBJECT &&
          (classFieldLayoutOwners.count(owner) || frameLocals.count(owner))))
      return false;
    const uint64_t physical = read64(record + 48);
    if (!isTypeOffset(database, physical))
      return false;
    layout.physicalRoot =
        static_cast<uint32_t>((physical - database.types) / kTypeSize);
    return true;
  };
  uint64_t previousBoxID = 0;
  for (uint64_t index = 0; index != database.boxTypeBindingCount; ++index) {
    talos::reflection::BoxTypeBindingView binding(
        database.data + database.boxTypeBindings + index * kBoxTypeBindingSize);
    if (binding.getID() == 0 || binding.getID() > INT64_MAX ||
        binding.getID() <= previousBoxID ||
        binding.getSemanticTypeIndex() >= database.semanticTypeCount ||
        binding.getPhysicalTypeIndex() >= database.typeCount)
      return false;
    auto &layout =
        valueLayouts[ownerKey(LayoutOwnerKind::BoxDescriptor, index)];
    layout.root = binding.getSemanticTypeIndex();
    layout.physicalRoot = binding.getPhysicalTypeIndex();
    previousBoxID = binding.getID();
  }
  uint64_t previousMailboxElement = 0;
  for (uint64_t index = 0; index != database.mailboxElementBindingCount;
       ++index) {
    talos::reflection::MailboxElementBindingView binding(
        database.data + database.mailboxElementBindings +
        index * kMailboxElementBindingSize);
    const uint32_t owner = binding.getTypespecIndexAndTable();
    const uint32_t semantic = binding.getSemanticTypeIndex();
    const uint32_t physical = binding.getPhysicalTypeIndex();
    const uint64_t key = (uint64_t{owner} << 32) | semantic;
    auto &layout =
        valueLayouts[ownerKey(LayoutOwnerKind::ReflectedObject, owner)];
    if ((index && key <= previousMailboxElement) ||
        semantic >= database.semanticTypeCount ||
        physical >= database.typeCount || !mailboxRoot(owner, layout.root))
      return false;
    layout.legacy = true;
    layout.pairs.emplace(semantic, physical);
    previousMailboxElement = key;
  }
  std::tuple<uint32_t, uint32_t, uint32_t> previousValueElement{};
  for (uint64_t index = 0; index != database.valueElementBindingCount;
       ++index) {
    talos::reflection::ValueElementBindingView binding(
        database.data + database.valueElementBindings +
        index * kValueElementBindingSize);
    const uint32_t encodedKind = binding.getOwnerKind();
    if (!talos::reflection::isValidValueLayoutOwnerKind(
            static_cast<LayoutOwnerKind>(encodedKind)))
      return false;
    const auto kind = static_cast<LayoutOwnerKind>(encodedKind);
    const uint32_t owner = binding.getOwnerIndex();
    const uint32_t semantic = binding.getSemanticTypeIndex();
    const uint32_t physical = binding.getPhysicalTypeIndex();
    const auto key = std::make_tuple(encodedKind, owner, semantic);
    if ((index && key <= previousValueElement) ||
        semantic >= database.semanticTypeCount ||
        physical >= database.typeCount ||
        (kind == LayoutOwnerKind::BoxDescriptor &&
         owner >= database.boxTypeBindingCount))
      return false;
    auto &layout = valueLayouts[ownerKey(kind, owner)];
    if (layout.legacy || (layout.root == UINT32_MAX &&
                          (kind != LayoutOwnerKind::ReflectedObject ||
                           !reflectedRoot(owner, layout))))
      return false;
    layout.pairs.emplace(semantic, physical);
    previousValueElement = key;
  }
  for (const auto &entry : valueLayouts) {
    const auto &layout = entry.second;
    const auto &layouts = layout.pairs;
    auto root = layouts.find(layout.root);
    if (!layout.legacy &&
        (root == layouts.end() || (layout.physicalRoot != UINT32_MAX &&
                                   root->second != layout.physicalRoot)))
      return false;
    std::vector<uint32_t> work{layout.root};
    std::unordered_set<uint32_t> visited;
    std::unordered_set<uint32_t> voidMembers;
    while (!work.empty()) {
      const uint32_t semanticIndex = work.back();
      work.pop_back();
      // Enumeration constants use their total packed width. Executable enum
      // storage can scalarize a composite source base; it has no layout view.
      if (layout.legacy && (read32(semanticRecord(semanticIndex)) &
                            UINT32_C(0xff)) == TALOS_RT_DESIGN_SEMANTIC_ENUM)
        continue;
      if (!visited.insert(semanticIndex).second)
        continue;
      auto binding = layouts.find(semanticIndex);
      if (binding == layouts.end())
        return false;
      const uint8_t *semantic = semanticRecord(semanticIndex);
      const uint8_t *physical = database.data + database.types +
                                uint64_t{binding->second} * kTypeSize;
      const uint32_t semanticKind = read32(semantic) & UINT32_C(0xff);
      const uint32_t physicalKind = read32(physical + 4) & UINT32_C(0xff);
      const uint32_t physicalFlags = read32(physical + 4) >> 8;
      const bool fourState =
          (read32(semantic) & TALOS_RT_DESIGN_SEMANTIC_FOUR_STATE) != 0 &&
          (read32(semantic) & TALOS_RT_DESIGN_SEMANTIC_PROJECTED) == 0;
      const bool physicalFourState =
          (physicalFlags & TALOS_RT_DESIGN_TYPE_FOUR_STATE) != 0;
      const bool physicalPacked =
          (physicalFlags & TALOS_RT_DESIGN_TYPE_PACKED) != 0;
      const uint32_t first = read32(semantic + 4);
      const uint32_t count = read32(semantic + 8);
      auto childEdge = [&](uint32_t ordinal) {
        return database.data + database.semanticTypeEdges +
               uint64_t{first + ordinal} * kSemanticTypeEdgeSize;
      };
      auto matchesChildPhysical = [&](uint32_t ordinal, uint64_t offset) {
        const uint32_t childIndex = read32(childEdge(ordinal));
        const uint8_t *childSemantic = semanticRecord(childIndex);
        if (layout.legacy && (read32(childSemantic) & UINT32_C(0xff)) ==
                                 TALOS_RT_DESIGN_SEMANTIC_ENUM) {
          uint64_t width = 0;
          const uint8_t *childPhysical = database.data + offset;
          const uint32_t flags = read32(childPhysical + 4) >> 8;
          return semanticPackedBitWidth(database, childIndex, &width) ==
                     TALOS_RT_OK &&
                 read64(childPhysical + 8) == width &&
                 (flags & TALOS_RT_DESIGN_TYPE_PACKED) != 0 &&
                 ((flags & TALOS_RT_DESIGN_TYPE_FOUR_STATE) != 0) ==
                     ((read32(childSemantic) &
                       TALOS_RT_DESIGN_SEMANTIC_FOUR_STATE) != 0 &&
                      (read32(childSemantic) &
                       TALOS_RT_DESIGN_SEMANTIC_PROJECTED) == 0);
        }
        auto child = layouts.find(childIndex);
        return child != layouts.end() &&
               offset == database.types + uint64_t{child->second} * kTypeSize;
      };
      for (uint32_t ordinal = 0;
           semanticKind != TALOS_RT_DESIGN_SEMANTIC_ENUM && ordinal != count;
           ++ordinal) {
        // Integral associative keys similarly normalize to the runtime lookup
        // domain. Their copied values use descriptor width, never field layout.
        const uint32_t childKind =
            read32(semanticRecord(read32(childEdge(ordinal)))) & UINT32_C(0xff);
        const bool integral =
            (childKind >= TALOS_RT_DESIGN_SEMANTIC_GENERIC_INTEGRAL &&
             childKind <= TALOS_RT_DESIGN_SEMANTIC_TIME) ||
            childKind == TALOS_RT_DESIGN_SEMANTIC_PACKED_ARRAY ||
            childKind == TALOS_RT_DESIGN_SEMANTIC_PACKED_STRUCT ||
            childKind == TALOS_RT_DESIGN_SEMANTIC_PACKED_UNION;
        if (childKind == TALOS_RT_DESIGN_SEMANTIC_VOID) {
          if ((semanticKind != TALOS_RT_DESIGN_SEMANTIC_PACKED_UNION &&
               semanticKind != TALOS_RT_DESIGN_SEMANTIC_UNPACKED_UNION) ||
              (read32(semantic) & TALOS_RT_DESIGN_SEMANTIC_TAGGED) == 0)
            return false;
          voidMembers.insert(read32(childEdge(ordinal)));
        }
        uint64_t keyWidth = 0;
        if (semanticKind == TALOS_RT_DESIGN_SEMANTIC_ASSOC_ARRAY &&
            ordinal == 0 && integral &&
            semanticPackedBitWidth(database, read32(childEdge(ordinal)),
                                   &keyWidth) == TALOS_RT_OK)
          continue;
        work.push_back(read32(childEdge(ordinal)));
      }
      switch (semanticKind) {
      case TALOS_RT_DESIGN_SEMANTIC_ENUM: {
        uint64_t width = 0;
        if (!physicalPacked || physicalFourState != fourState ||
            semanticPackedBitWidth(database, semanticIndex, &width) !=
                TALOS_RT_OK ||
            width == 0 || read64(physical + 8) != width)
          return false;
        break;
      }
      case TALOS_RT_DESIGN_SEMANTIC_PACKED_ARRAY:
      case TALOS_RT_DESIGN_SEMANTIC_UNPACKED_ARRAY:
        if (physicalKind != TALOS_RT_DESIGN_TYPE_ARRAY ||
            physicalPacked !=
                (semanticKind == TALOS_RT_DESIGN_SEMANTIC_PACKED_ARRAY) ||
            physicalFourState != fourState ||
            readI64(physical + 16) != readI64(semantic + 32) ||
            readI64(physical + 24) != readI64(semantic + 40) ||
            !matchesChildPhysical(0, read64(physical + 32)))
          return false;
        break;
      case TALOS_RT_DESIGN_SEMANTIC_PACKED_STRUCT:
      case TALOS_RT_DESIGN_SEMANTIC_UNPACKED_STRUCT:
      case TALOS_RT_DESIGN_SEMANTIC_PACKED_UNION:
      case TALOS_RT_DESIGN_SEMANTIC_UNPACKED_UNION: {
        const bool packed =
            semanticKind == TALOS_RT_DESIGN_SEMANTIC_PACKED_STRUCT ||
            semanticKind == TALOS_RT_DESIGN_SEMANTIC_PACKED_UNION;
        const bool isUnion =
            semanticKind == TALOS_RT_DESIGN_SEMANTIC_PACKED_UNION ||
            semanticKind == TALOS_RT_DESIGN_SEMANTIC_UNPACKED_UNION;
        const bool tagged =
            (read32(semantic) & TALOS_RT_DESIGN_SEMANTIC_TAGGED) != 0;
        if (physicalKind != (isUnion ? TALOS_RT_DESIGN_TYPE_UNION
                                     : TALOS_RT_DESIGN_TYPE_STRUCT) ||
            physicalPacked != packed || physicalFourState != fourState ||
            ((physicalFlags & TALOS_RT_DESIGN_TYPE_TAGGED) != 0) != tagged ||
            // An unpacked union's semantic record has no tag bits (checked
            // with the semantic types); its tagged storage keeps its own tag,
            // including the inactive state.
            ((packed || !isUnion) &&
             read64(physical + 56) != read64(semantic + 56)) ||
            read64(physical + 48) != count ||
            (packed && read64(physical + 8) != read64(semantic + 48)))
          return false;
        for (uint32_t ordinal = 0; ordinal != count; ++ordinal) {
          const uint8_t *field = database.data + read64(physical + 40) +
                                 uint64_t{ordinal} * kTypeSize;
          const uint8_t *edge = childEdge(ordinal);
          std::string_view physicalName, semanticName;
          if (!matchesChildPhysical(ordinal, read64(field + 32)) ||
              !getString(database, read64(field + 72), physicalName) ||
              !getRelativeString(read32(edge + 12), semanticName) ||
              physicalName != semanticName ||
              (packed && read64(field + 64) != read64(edge + 16)))
            return false;
        }
        break;
      }
      case TALOS_RT_DESIGN_SEMANTIC_GENERIC_INTEGRAL:
      case TALOS_RT_DESIGN_SEMANTIC_BIT:
      case TALOS_RT_DESIGN_SEMANTIC_LOGIC:
      case TALOS_RT_DESIGN_SEMANTIC_REG:
      case TALOS_RT_DESIGN_SEMANTIC_BYTE:
      case TALOS_RT_DESIGN_SEMANTIC_SHORT_INT:
      case TALOS_RT_DESIGN_SEMANTIC_INT:
      case TALOS_RT_DESIGN_SEMANTIC_LONG_INT:
      case TALOS_RT_DESIGN_SEMANTIC_INTEGER:
      case TALOS_RT_DESIGN_SEMANTIC_TIME:
      case TALOS_RT_DESIGN_SEMANTIC_SHORT_REAL:
      case TALOS_RT_DESIGN_SEMANTIC_REAL:
      case TALOS_RT_DESIGN_SEMANTIC_REALTIME: {
        const bool real = semanticKind == TALOS_RT_DESIGN_SEMANTIC_SHORT_REAL ||
                          semanticKind == TALOS_RT_DESIGN_SEMANTIC_REAL ||
                          semanticKind == TALOS_RT_DESIGN_SEMANTIC_REALTIME;
        uint64_t width = 0;
        if (physicalKind != TALOS_RT_DESIGN_TYPE_SCALAR ||
            physicalPacked == real || physicalFourState != fourState ||
            !semanticBitWidth(database, semanticIndex, width) || width == 0 ||
            read64(physical + 8) != width)
          return false;
        break;
      }
      case TALOS_RT_DESIGN_SEMANTIC_VOID:
        if (voidMembers.count(semanticIndex) == 0 ||
            physicalKind != TALOS_RT_DESIGN_TYPE_SCALAR || !physicalPacked ||
            physicalFourState || read64(physical + 8) != 1)
          return false;
        break;
      case TALOS_RT_DESIGN_SEMANTIC_STRING:
      case TALOS_RT_DESIGN_SEMANTIC_CHANDLE:
      case TALOS_RT_DESIGN_SEMANTIC_DYNAMIC_ARRAY:
      case TALOS_RT_DESIGN_SEMANTIC_QUEUE:
      case TALOS_RT_DESIGN_SEMANTIC_ASSOC_ARRAY:
      case TALOS_RT_DESIGN_SEMANTIC_CLASS:
      case TALOS_RT_DESIGN_SEMANTIC_VIRTUAL_INTERFACE:
      case TALOS_RT_DESIGN_SEMANTIC_EVENT:
      case TALOS_RT_DESIGN_SEMANTIC_PROCESS:
      case TALOS_RT_DESIGN_SEMANTIC_COVERGROUP:
      case TALOS_RT_DESIGN_SEMANTIC_MAILBOX:
      case TALOS_RT_DESIGN_SEMANTIC_SEMAPHORE:
      case TALOS_RT_DESIGN_SEMANTIC_UNTYPED:
        if (physicalKind != TALOS_RT_DESIGN_TYPE_SCALAR || physicalPacked ||
            physicalFourState || read64(physical + 8) != 64)
          return false;
        break;
      default:
        return false;
      }
    }
    // A reachable graph can share nodes, but cannot hide unrelated bindings.
    if (visited.size() != layouts.size())
      return false;
  }

  for (uint32_t local : frameLocals)
    if (!valueLayouts.count(ownerKey(LayoutOwnerKind::ReflectedObject, local)))
      return false;
  return true;
}

bool DatabaseValidator::checkEventsAndModports() {
  uint32_t previousEvent = 0;
  for (uint64_t index = 0; index != database.eventBindingCount; ++index) {
    talos::reflection::EventBindingView binding(
        database.data + database.eventBindings + index * kEventBindingSize);
    uint32_t event = binding.getEventIndexAndTable();
    uint64_t offset = 0;
    if ((index && event <= previousEvent) || binding.getReserved() != 0 ||
        binding.getEventID() > INT64_MAX ||
        !packedObjectReferenceOffset(database, event, offset) ||
        objectReferenceVPIKind(database, offset) !=
            static_cast<uint32_t>(talos::reflection::VPIObjectKind::NamedEvent))
      return false;
    // Static anchors have no state storage, class receiver, or mutable cell.
    if (!isStaticObjectOffset(database, offset) &&
        (!isObjectOffset(database, offset) ||
         recordKind(database.data + offset) !=
             TALOS_RT_DESIGN_RECORD_STATIC_OBJECT))
      return false;
    boundEvents.insert(event);
    previousEvent = event;
  }

  std::unordered_set<uint32_t> boundModports;
  std::unordered_map<uint32_t, std::unordered_set<std::string_view>>
      modportNames;
  uint32_t previousModport = 0;
  for (uint64_t index = 0; index != database.modportBindingCount; ++index) {
    talos::reflection::ModportBindingView binding(
        database.data + database.modportBindings + index * kModportBindingSize);
    uint32_t modport = binding.getModportIndexAndTable();
    uint32_t scope = binding.getScopeIndex();
    uint64_t offset = 0;
    std::string_view name;
    if ((index && modport <= previousModport) || binding.getReserved() != 0 ||
        scope >= database.scopeCount ||
        !packedObjectReferenceOffset(database, modport, offset) ||
        objectReferenceVPIKind(database, offset) !=
            static_cast<uint32_t>(talos::reflection::VPIObjectKind::Modport) ||
        !getRelativeString(binding.getName(), name) || name.empty() ||
        database.data[database.strings + binding.getName() - 1] != 0 ||
        !modportNames[scope].insert(name).second)
      return false;
    uint64_t scopeOffset = database.scopes + uint64_t{scope} * kScopeSize;
    if (recordVPIKind(database.data + scopeOffset) !=
        static_cast<uint32_t>(talos::reflection::VPIObjectKind::Interface))
      return false;
    if (isStaticObjectOffset(database, offset)) {
      if (read32(database.data + offset + 8) != scope)
        return false;
    } else if (!isObjectOffset(database, offset) ||
               recordKind(database.data + offset) !=
                   TALOS_RT_DESIGN_RECORD_STATIC_OBJECT ||
               read64(database.data + offset + 16) != scopeOffset) {
      return false;
    }
    previousModport = modport;
    boundModports.insert(modport);
    modportParents.insert((uint64_t{scope} << 32) | modport);
  }
  auto modportHasBinding = [&](talos::reflection::TableKind table,
                               uint32_t index, uint32_t kind) {
    uint32_t packed = 0;
    return kind != static_cast<uint32_t>(
                       talos::reflection::VPIObjectKind::Modport) ||
           (talos::reflection::tryPackTableIndex(table, index, packed) &&
            boundModports.count(packed) != 0);
  };
  for (uint32_t index = 0; index != database.objectCount; ++index)
    if (!modportHasBinding(talos::reflection::TableKind::Object, index,
                           recordVPIKind(database.data + database.objects +
                                         uint64_t{index} * kObjectSize)))
      return false;
  for (uint32_t index = 0; index != database.staticObjectCount; ++index)
    if (!modportHasBinding(talos::reflection::TableKind::StaticObject, index,
                           read16(database.data + database.staticObjects +
                                  uint64_t{index} * kStaticObjectSize + 28)))
      return false;
  return true;
}

bool DatabaseValidator::checkEventArrays() {
  // The lexical array owns the public identity; a checked binding keeps its
  // executable cells private. Physical and semantic dimensions are checked
  // against the relation-index shape in checkRelationIndex(), after that
  // inventory is validated.
  uint32_t previousEventArray = 0;
  for (uint64_t index = 0; index != database.eventArrayStorageBindingCount;
       ++index) {
    talos::reflection::EventArrayStorageBindingView binding(
        database.data + database.eventArrayStorageBindings +
        index * kEventArrayStorageBindingSize);
    const uint32_t array = binding.getArrayIndexAndTable();
    uint64_t arrayOffset = 0;
    if ((index && array <= previousEventArray) ||
        talos::reflection::unpackTableIndexKind(array) !=
            talos::reflection::TableKind::Object ||
        !packedObjectReferenceOffset(database, array, arrayOffset) ||
        recordKind(database.data + arrayOffset) !=
            TALOS_RT_DESIGN_RECORD_STATIC_OBJECT ||
        objectReferenceVPIKind(database, arrayOffset) !=
            static_cast<uint32_t>(
                talos::reflection::VPIObjectKind::NamedEventArray) ||
        read64(database.data + arrayOffset + 48) != 0 ||
        binding.getStorageIndex() >= database.objectCount)
      return false;
    const uint64_t storageOffset =
        database.objects + uint64_t{binding.getStorageIndex()} * kObjectSize;
    const uint8_t *storage = database.data + storageOffset;
    // The private backing retains its physical array classification. The
    // public declaration above carries the named-event-array identity.
    if (recordKind(storage) != TALOS_RT_DESIGN_RECORD_STORAGE ||
        recordVPIKind(storage) !=
            static_cast<uint32_t>(talos::reflection::VPIObjectKind::ArrayVar) ||
        read64(storage + 16) != read64(database.data + arrayOffset + 16) ||
        !isTypeOffset(database, read64(storage + 48)) ||
        !eventBackingStorage.insert(storageOffset).second)
      return false;
    eventArrayStorage.emplace(array, storageOffset);
    previousEventArray = array;
  }
  return true;
}

bool DatabaseValidator::checkClassMembers() {
  uint32_t previousMember = 0;
  for (uint64_t index = 0; index != database.classMemberBindingCount; ++index) {
    talos::reflection::ClassMemberBindingView binding(
        database.data + database.classMemberBindings +
        index * kClassMemberBindingSize);
    uint32_t member = binding.getMemberIndexAndTable();
    uint32_t owner = binding.getOwnerIndexAndTable();
    auto canonical = canonicalClassTypes.find(binding.getClassID());
    uint64_t memberOffset = 0, ownerOffset = 0;
    std::string_view memberName;
    if ((index && member <= previousMember) || binding.getFlags() > 3 ||
        boundEvents.count(member) != 0 ||
        eventArrayStorage.count(member) != 0 ||
        canonical == canonicalClassTypes.end() ||
        !packedObjectReferenceOffset(database, member, memberOffset) ||
        !packedObjectReferenceOffset(database, owner, ownerOffset) ||
        !getRelativeString(binding.getName(), memberName) || memberName.empty())
      return false;
    previousMember = member;
    uint32_t canonicalRoot = canonicalClassRoots.at(canonical->second);
    const uint8_t *classType = database.data + database.semanticTypes +
                               uint64_t{canonicalRoot} * kSemanticTypeSize;
    if (owner != canonical->second && owner != read32(classType + 16))
      return false;
    uint32_t kind = objectReferenceVPIKind(database, memberOffset);
    const auto *scopeEdge = talos::reflection::findVPITraversal(
        kind,
        static_cast<uint32_t>(talos::reflection::VPIRelationKind::ScopeRel),
        talos::reflection::VPITraversalMode::Handle);
    if (scopeEdge &&
        talos::reflection::vpiObjectSetContains(
            scopeEdge->targets, objectReferenceVPIKind(database, ownerOffset)))
      classMemberParents.insert((uint64_t{owner} << 32) | member);
    bool isStatic = (binding.getFlags() & 1) != 0;
    bool isMethod = (binding.getFlags() & 2) != 0;
    bool hasStorage = binding.getStorageIndexAndTable() != UINT32_MAX;
    bool hasEvent = binding.getEventID() != UINT64_MAX;
    if (isMethod) {
      if ((kind !=
               static_cast<uint32_t>(talos::reflection::VPIObjectKind::Task) &&
           kind != static_cast<uint32_t>(
                       talos::reflection::VPIObjectKind::Function)) ||
          hasStorage || hasEvent || binding.getByteOffset() != UINT64_MAX)
        return false;
      continue;
    }
    uint32_t semanticRoot = UINT32_MAX;
    bool dataVariable = talos::reflection::vpiObjectSetContains(
        talos::reflection::VPIObjectSetID::DataVariableObjects, kind);
    bool namedEvent = kind == static_cast<uint32_t>(
                                  talos::reflection::VPIObjectKind::NamedEvent);
    bool namedEventArray =
        kind == static_cast<uint32_t>(
                    talos::reflection::VPIObjectKind::NamedEventArray);
    if ((!dataVariable && !namedEvent && !namedEventArray) ||
        !isObjectOffset(database, memberOffset) ||
        recordKind(database.data + memberOffset) !=
            TALOS_RT_DESIGN_RECORD_STATIC_OBJECT ||
        read64(database.data + memberOffset + 48) == 0 ||
        !findSemanticRootBinding(database, member, semanticRoot) ||
        (isStatic
             ? binding.getByteOffset() != UINT64_MAX || hasStorage == hasEvent
             : binding.getByteOffset() < sizeof(void *) ||
                   binding.getByteOffset() == UINT64_MAX || hasStorage ||
                   hasEvent) ||
        (hasEvent && !namedEvent))
      return false;
    if (hasStorage) {
      uint64_t storageOffset = 0;
      if (!packedObjectReferenceOffset(
              database, binding.getStorageIndexAndTable(), storageOffset) ||
          !isObjectOffset(database, storageOffset) ||
          recordKind(database.data + storageOffset) !=
              TALOS_RT_DESIGN_RECORD_STORAGE ||
          read64(database.data + storageOffset + 48) !=
              read64(database.data + memberOffset + 48))
        return false;
      if (eventBackingStorage.count(storageOffset) != 0)
        return false;
      classBackingStorage.insert(storageOffset);
    }
    boundClassFields.insert(member);
  }
  return true;
}

bool DatabaseValidator::checkLexicalVariables() {
  // Variables with lexical owners retain their storage
  // identity. Both directions of their lexical ownership must agree.
  for (uint32_t index = 0; index != database.objectCount; ++index) {
    uint64_t offset = database.objects + uint64_t{index} * kObjectSize;
    const uint8_t *object = database.data + offset;
    if (recordKind(object) != TALOS_RT_DESIGN_RECORD_STORAGE)
      continue;
    bool marked =
        (read32(object + 4) & TALOS_RT_DESIGN_CAP_LEXICAL_ANCHOR) != 0;
    bool delegated =
        classBackingStorage.count(offset) || eventBackingStorage.count(offset);
    if (delegated && !marked)
      return false;
    if (marked && !delegated) {
      // A static named event of a task or function is storage of the module
      // that its subroutine owns lexically, like a static variable there.
      uint32_t packed = 0;
      if ((read32(object + 4) & TALOS_RT_DESIGN_CAP_INTERNAL) ||
          (!talos::reflection::vpiObjectSetContains(
               talos::reflection::VPIObjectSetID::DataVariableObjects,
               recordVPIKind(object)) &&
           recordVPIKind(object) !=
               static_cast<uint32_t>(
                   talos::reflection::VPIObjectKind::NamedEvent)) ||
          !talos::reflection::tryPackTableIndex(
              talos::reflection::TableKind::Object, index, packed))
        return false;
      lexicalVariableStorage.insert(packed);
    }
  }
  // Variable kinds newly admitted to the immutable table are class
  // declarations, never synthetic executable storage. Existing source-only
  // kinds (including named events and their arrays) retain their lexical
  // inventory representation without requiring a class-member binding.
  for (uint32_t index = 0; index != database.objectCount; ++index) {
    const uint8_t *object =
        database.data + database.objects + uint64_t{index} * kObjectSize;
    if (recordKind(object) != TALOS_RT_DESIGN_RECORD_STATIC_OBJECT ||
        !talos::reflection::vpiObjectSetContains(
            talos::reflection::VPIObjectSetID::DataVariableObjects,
            recordVPIKind(object)) ||
        talos::reflection::vpiObjectSetContains(
            talos::reflection::VPIObjectSetID::StaticImageObjects,
            recordVPIKind(object)))
      continue;
    uint32_t packed = 0;
    if (!talos::reflection::tryPackTableIndex(
            talos::reflection::TableKind::Object, index, packed) ||
        (!boundClassFields.count(packed) &&
         !sourceClassProperties.count(packed) && !frameLocals.count(packed)))
      return false;
  }
  return true;
}

bool DatabaseValidator::checkFrozenValues() {
  // Validate the hash-consed immutable value pool once. Query-time lookup is
  // then one binary search over sparse source bindings and one indexed load.
  frozenValueReferenced = std::vector<uint8_t>(database.frozenValueCount, 0);
  std::unordered_map<uint64_t, std::vector<uint32_t>> frozenValueKeys;
  uint64_t nextFrozenPayload = 0;
  for (uint64_t index = 0; index != database.frozenValueCount; ++index) {
    const uint8_t *record =
        database.data + database.frozenValues + index * kFrozenValueSize;
    uint32_t kindAndFlags = read32(record);
    uint32_t reserved = read32(record + 4);
    uint64_t bitWidth = read64(record + 8);
    uint64_t payloadOffset = read64(record + 16);
    uint64_t payloadSize = read64(record + 24);
    using namespace talos::reflection;
    if (payloadOffset != nextFrozenPayload ||
        !validRange(payloadOffset, payloadSize, 1,
                    database.frozenValuePayloadSize))
      return false;
    nextFrozenPayload += payloadSize;
    const uint8_t *payload =
        database.data + database.frozenValuePayload + payloadOffset;
    bool floatingLiteral = isVPIFloatingLiteral(kindAndFlags);
    std::string_view spelling;
    if (floatingLiteral) {
      bool timeLiteral = kindAndFlags == uint32_t(FrozenValueKind::TimeLiteral);
      if (bitWidth != 64 || payloadSize != 8 || !reserved ||
          !getRelativeString(reserved, spelling) ||
          database.data[database.strings + reserved - 1] != 0 ||
          !(timeLiteral ? isVPITimeLiteralSpelling(spelling)
                        : isVPIRealLiteralSpelling(spelling)))
        return false;
      uint64_t value = read64(payload);
      constexpr uint64_t exponent = UINT64_C(0x7ff0000000000000);
      // A positive overflowing real can encode infinity. No unsigned
      // literal denotes NaN, and a time literal must be finite.
      if ((value >> 63) || ((value & exponent) == exponent &&
                            (timeLiteral || value != exponent)))
        return false;
      if (!timeLiteral && !realSpellingMatchesBits(spelling, value))
        return false;
    } else if (kindAndFlags == uint32_t(FrozenValueKind::Real)) {
      if (reserved || (bitWidth != 32 && bitWidth != 64) ||
          payloadSize != bitWidth / 8)
        return false;
    } else if (kindAndFlags == uint32_t(FrozenValueKind::String)) {
      if (reserved || payloadSize > UINT64_MAX / 8 ||
          bitWidth != payloadSize * 8)
        return false;
    } else if (isVPIUdpTableEntry(kindAndFlags)) {
      bool sequential = kindAndFlags & udpTableSequential;
      if (reserved || payloadSize % 2 || payloadSize / 2 > INT32_MAX ||
          payloadSize < (sequential ? 6u : 4u) || bitWidth != payloadSize * 8)
        return false;
      unsigned transitions = 0;
      for (uint64_t i = 0; i < payloadSize; i += 2) {
        uint8_t first = payload[i], second = payload[i + 1];
        auto level = [](uint8_t ch) {
          return ch == '0' || ch == '1' || ch == 'x' || ch == 'X';
        };
        auto pattern = [&](uint8_t ch) {
          return level(ch) || ch == '?' || ch == 'b' || ch == 'B';
        };
        if (i + 2 == payloadSize) {
          if (second || !(level(first) || (sequential && first == '-')))
            return false;
        } else if (sequential && i + 4 == payloadSize) {
          if (second || !pattern(first))
            return false;
        } else if (second) {
          if (!sequential || !pattern(first) || !pattern(second) ||
              ++transitions > 1)
            return false;
        } else if (!pattern(first)) {
          if (!sequential ||
              std::string_view("*rRfFpPnN").find(first) ==
                  std::string_view::npos ||
              ++transitions > 1)
            return false;
        }
      }
    } else if (isVPIPathTiming(kindAndFlags)) {
      if (reserved ||
          !validPathTimingPayload(payload, kindAndFlags, bitWidth, payloadSize))
        return false;
    } else if (isVPITimingCheckLimits(kindAndFlags) ||
               isVPIPrimitiveTiming(kindAndFlags)) {
      bool corners = kindAndFlags & timingCheckActiveMask;
      unsigned writePhase = (kindAndFlags & timingCheckWritePhaseMask) >>
                            timingCheckWritePhaseShift;
      unsigned bank =
          (kindAndFlags & timingCheckActiveMask) >> timingCheckActiveShift;
      if ((writePhase && (!(database.profile & TALOS_RT_DESIGN_PROFILE_WRITE) ||
                          (bank && writePhase != bank))) ||
          (!writePhase && (kindAndFlags & timingCheckWriteAllCorners)))
        return false;
      if (reserved ||
          (bitWidth != 64 && bitWidth != 128 &&
           !(isVPIPrimitiveTiming(kindAndFlags) && bitWidth == 192)) ||
          (corners && (kindAndFlags & timingCheckLimitsInvariant)) ||
          payloadSize != bitWidth / 8 * (corners ? 3 : 1))
        return false;
      if (writePhase || isVPIPrimitiveTiming(kindAndFlags)) {
        bool allCorners = isVPIPrimitiveTiming(kindAndFlags) ||
                          (kindAndFlags & timingCheckWriteAllCorners);
        if ((kindAndFlags & timingCheckWriteAllCorners) && !bank &&
            !(kindAndFlags & timingCheckLimitsInvariant))
          return false;
        uint64_t bytes = bitWidth / 8;
        const uint8_t *values =
            allCorners || !bank ? payload : payload + (bank - 1) * bytes;
        uint64_t length = allCorners ? payloadSize : bytes;
        for (uint64_t i = 0; i != length; i += 8)
          if (read64(values + i) >> 63)
            return false;
      }
    } else {
      if (reserved ||
          (kindAndFlags & frozenValueKindMask) !=
              uint32_t(FrozenValueKind::Packed) ||
          (kindAndFlags &
           ~(frozenValueKindMask | frozenValueSigned | frozenValueFourState)) ||
          !bitWidth || bitWidth > UINT64_MAX - 7)
        return false;
      uint64_t planeBytes = (bitWidth + 7) / 8;
      if (planeBytes > UINT64_MAX / 2 || payloadSize != planeBytes * 2)
        return false;
      bool anyUnknown = false;
      for (uint64_t byte = 0; byte != planeBytes; ++byte)
        anyUnknown |= payload[planeBytes + byte] != 0;
      if (anyUnknown && !(kindAndFlags & frozenValueFourState))
        return false;
      unsigned tail = static_cast<unsigned>(bitWidth % 8);
      if (tail != 0) {
        uint8_t paddingMask =
            static_cast<uint8_t>(~((uint16_t{1} << tail) - 1));
        if ((payload[planeBytes - 1] & paddingMask) != 0 ||
            (payload[payloadSize - 1] & paddingMask) != 0)
          return false;
      }
    }
    uint64_t key = nameHash(payload, payloadSize) ^
                   (uint64_t{kindAndFlags} << 32) ^ bitWidth;
    if (floatingLiteral)
      key ^= nameHash(reinterpret_cast<const uint8_t *>(spelling.data()),
                      spelling.size());
    std::vector<uint32_t> &bucket = frozenValueKeys[key];
    for (uint32_t candidate : bucket) {
      const uint8_t *other = database.data + database.frozenValues +
                             uint64_t{candidate} * kFrozenValueSize;
      if (read32(other) != kindAndFlags || read64(other + 8) != bitWidth ||
          read64(other + 24) != payloadSize ||
          std::memcmp(database.data + database.frozenValuePayload +
                          read64(other + 16),
                      payload, payloadSize) != 0)
        continue;
      std::string_view otherSpelling;
      if (!floatingLiteral ||
          (getRelativeString(read32(other + 4), otherSpelling) &&
           spelling == otherSpelling))
        return false;
    }
    bucket.push_back(static_cast<uint32_t>(index));
  }
  if (nextFrozenPayload != database.frozenValuePayloadSize)
    return false;
  uint32_t previousFrozenSource = 0;
  for (uint64_t index = 0; index != database.frozenValueBindingCount; ++index) {
    const uint8_t *binding = database.data + database.frozenValueBindings +
                             index * kFrozenValueBindingSize;
    uint32_t packedSource = read32(binding);
    uint32_t valueIndex = read32(binding + 4);
    uint64_t objectOffset = 0;
    if (packedSource == UINT32_MAX ||
        (index != 0 && packedSource <= previousFrozenSource) ||
        !packedObjectReferenceOffset(database, packedSource, objectOffset) ||
        unresolvedValueParameters.count(packedSource) != 0 ||
        valueIndex >= database.frozenValueCount)
      return false;
    using namespace talos::reflection;
    auto objectKind =
        VPIObjectKind(objectReferenceVPIKind(database, objectOffset));
    previousFrozenSource = packedSource;
    frozenValueReferenced[valueIndex] = 1;
    const uint8_t *record = database.data + database.frozenValues +
                            uint64_t{valueIndex} * kFrozenValueSize;
    uint32_t kindAndFlags = read32(record);
    if (objectKind == VPIObjectKind::TableEntry ||
        isVPIUdpTableEntry(kindAndFlags)) {
      if (objectKind != VPIObjectKind::TableEntry ||
          !isStaticObjectOffset(database, objectOffset) ||
          !isVPIUdpTableEntry(kindAndFlags))
        return false;
      continue;
    }
    if (objectKind == VPIObjectKind::ModPath || isVPIPathTiming(kindAndFlags)) {
      if (objectKind != VPIObjectKind::ModPath ||
          !isStaticObjectOffset(database, objectOffset) ||
          !isVPIPathTiming(kindAndFlags))
        return false;
      continue;
    }
    if (objectKind == VPIObjectKind::Tchk ||
        isVPITimingCheckLimits(kindAndFlags)) {
      uint32_t semanticRoot = 0;
      if (objectKind != VPIObjectKind::Tchk ||
          !isStaticObjectOffset(database, objectOffset) ||
          !isVPITimingCheckLimits(kindAndFlags) ||
          findSemanticRootBinding(database, packedSource, semanticRoot) ||
          read64(record + 8) != vpiTimingCheckLimitCount(
                                    read16(database.data + objectOffset + 30)) *
                                    64)
        return false;
      if ((kindAndFlags & timingCheckWritePhaseMask) &&
          (!vpiTimingCheckSupportsWrite(
               read16(database.data + objectOffset + 30) &
               timingCheckTypeMask) ||
           read64(database.data + objectOffset) > UINT32_MAX ||
           (read64(database.data + objectOffset) & 3)))
        return false;
      continue;
    }
    if (isVPIPrimitiveTiming(kindAndFlags)) {
      bool writable = (kindAndFlags & timingCheckWritePhaseMask) != 0;
      uint32_t semanticRoot = 0;
      if (objectKind != VPIObjectKind::Gate ||
          !isObjectOffset(database, objectOffset) ||
          recordKind(database.data + objectOffset) !=
              TALOS_RT_DESIGN_RECORD_STATIC_OBJECT ||
          writable != (unprovenPrimitiveWrites.erase(objectOffset) != 0) ||
          findSemanticRootBinding(database, packedSource, semanticRoot))
        return false;
      continue;
    }
    bool attribute = objectKind == VPIObjectKind::Attribute;
    bool specparam = objectKind == VPIObjectKind::SpecParam;
    if (!attribute && !specparam && objectKind != VPIObjectKind::Parameter &&
        objectKind != VPIObjectKind::EnumConst &&
        sourceExpressionConstants.count(packedSource) == 0)
      return false;
    uint32_t semanticRoot = 0;
    if (!findSemanticRootBinding(database, packedSource, semanticRoot))
      return false;
    const uint8_t *semantic = database.data + database.semanticTypes +
                              uint64_t{semanticRoot} * kSemanticTypeSize;
    uint32_t semanticFlags = read32(semantic);
    uint32_t semanticKind = semanticFlags & 0xff;
    if ((attribute || specparam) &&
        kindAndFlags == uint32_t(FrozenValueKind::String)) {
      if (semanticKind != TALOS_RT_DESIGN_SEMANTIC_STRING)
        return false;
      continue;
    }
    if ((attribute || specparam) &&
        kindAndFlags == uint32_t(FrozenValueKind::Real)) {
      uint64_t width = semanticKind == TALOS_RT_DESIGN_SEMANTIC_SHORT_REAL ? 32
                       : semanticKind == TALOS_RT_DESIGN_SEMANTIC_REAL ||
                               semanticKind == TALOS_RT_DESIGN_SEMANTIC_REALTIME
                           ? 64
                           : 0;
      if (!width || width != read64(record + 8))
        return false;
      continue;
    }
    if ((kindAndFlags & frozenValueKindMask) !=
        uint32_t(FrozenValueKind::Packed))
      return false;
    bool isEnum = objectKind == VPIObjectKind::EnumConst;
    if (isEnum) {
      if ((semanticFlags & UINT32_C(0xff)) != TALOS_RT_DESIGN_SEMANTIC_ENUM)
        return false;
      frozenEnumConstants.insert(packedSource);
    }
    if (sourceExpressionConstants.count(packedSource) != 0) {
      if (read32(semantic + 8) != 0 || read32(semantic + 12) != UINT32_MAX)
        return false;
      switch (semanticFlags & UINT32_C(0xff)) {
      case TALOS_RT_DESIGN_SEMANTIC_GENERIC_INTEGRAL:
      case TALOS_RT_DESIGN_SEMANTIC_BIT:
      case TALOS_RT_DESIGN_SEMANTIC_LOGIC:
      case TALOS_RT_DESIGN_SEMANTIC_REG:
      case TALOS_RT_DESIGN_SEMANTIC_BYTE:
      case TALOS_RT_DESIGN_SEMANTIC_SHORT_INT:
      case TALOS_RT_DESIGN_SEMANTIC_INT:
      case TALOS_RT_DESIGN_SEMANTIC_LONG_INT:
      case TALOS_RT_DESIGN_SEMANTIC_INTEGER:
      case TALOS_RT_DESIGN_SEMANTIC_TIME:
        break;
      default:
        return false;
      }
    }
    uint64_t semanticWidth = 0;
    // Packed parameters occupy the complete vector, not just the outer
    // dimension (IEEE 1800-2023 7.4.1). Enum-typed parameters also need their
    // base width even though their object kind is not EnumConst.
    if (semanticPackedBitWidth(database, semanticRoot, &semanticWidth) !=
            TALOS_RT_OK ||
        semanticWidth != read64(record + 8) ||
        ((semanticFlags & TALOS_RT_DESIGN_SEMANTIC_SIGNED) != 0) !=
            ((kindAndFlags & talos::reflection::frozenValueSigned) != 0) ||
        ((semanticFlags & TALOS_RT_DESIGN_SEMANTIC_FOUR_STATE) != 0) !=
            ((kindAndFlags & talos::reflection::frozenValueFourState) != 0))
      return false;
  }
  for (uint32_t index = 0; index != database.staticObjectCount; ++index) {
    const uint8_t *object = database.data + database.staticObjects +
                            uint64_t{index} * kStaticObjectSize;
    if (read16(object + 28) ==
            static_cast<uint32_t>(talos::reflection::VPIObjectKind::PrimTerm) ||
        read16(object + 28) ==
            static_cast<uint32_t>(
                talos::reflection::VPIObjectKind::Operation) ||
        read16(object + 28) ==
            static_cast<uint32_t>(talos::reflection::VPIObjectKind::RefObj) ||
        !talos::reflection::findVPIValuePolicy(read16(object + 28)) ||
        (read16(object + 30) & (TALOS_RT_DESIGN_CAP_UNRESOLVED_VALUE_PARAMETER |
                                TALOS_RT_DESIGN_CAP_ASSERTION_LOCAL)) != 0)
      continue;
    uint32_t packedSource = 0;
    VPIFrozenValue value{};
    if (!talos::reflection::tryPackTableIndex(
            talos::reflection::TableKind::StaticObject, index, packedSource) ||
        !findFrozenValue(database, packedSource, value))
      return false;
  }
  for (uint32_t index = 0; index != database.objectCount; ++index) {
    const uint8_t *object =
        database.data + database.objects + uint64_t{index} * kObjectSize;
    if (recordKind(object) != TALOS_RT_DESIGN_RECORD_STATIC_OBJECT ||
        recordVPIKind(object) !=
            static_cast<uint32_t>(
                talos::reflection::VPIObjectKind::Parameter) ||
        (read32(object + 4) & TALOS_RT_DESIGN_CAP_UNRESOLVED_VALUE_PARAMETER) !=
            0)
      continue;
    uint32_t packed = 0;
    VPIFrozenValue value{};
    if (!talos::reflection::tryPackTableIndex(
            talos::reflection::TableKind::Object, index, packed) ||
        !findFrozenValue(database, packed, value))
      return false;
  }
  for (uint32_t constant : sourceExpressionConstants) {
    VPIFrozenValue value{};
    if (!findFrozenValue(database, constant, value))
      return false;
  }
  return true;
}

bool DatabaseValidator::checkStatements() {
  parentState = std::vector<uint8_t>(database.statementCount, 0);
  siteMasks = std::vector<uint8_t>(database.statementCount, 0);
  uint64_t previousStatementID = 0;
  for (uint64_t index = 0; index != database.statementCount; ++index) {
    const uint8_t *statement =
        database.data + database.statements + index * kStatementSize;
    uint64_t id = read64(statement);
    uint32_t ownerIndex = read32(statement + 8);
    uint32_t scopeIndex = read32(statement + 12);
    uint32_t parentIndex = read32(statement + 16);
    uint32_t sourceFile = read32(statement + 20);
    uint32_t name = read32(statement + 24);
    uint32_t line = read32(statement + 28);
    uint32_t column = read32(statement + 32);
    uint16_t vpiKind = read16(statement + 36);
    uint16_t flags = read16(statement + 38);
    if (id == 0 || (index != 0 && id <= previousStatementID) ||
        scopeIndex >= database.scopeCount ||
        (parentIndex != UINT32_MAX && parentIndex >= database.statementCount) ||
        (flags & ~(TALOS_RT_DESIGN_STATEMENT_PROTECTED |
                   TALOS_RT_DESIGN_STATEMENT_SCOPE |
                   talos::reflection::statementAssertionTimingMask |
                   talos::reflection::statementEventBlockingMask |
                   talos::reflection::statementJoinTypeMask |
                   talos::reflection::statementGeneratedScope)) != 0)
      return false;
    previousStatementID = id;
    using namespace talos::reflection;
    if ((flags & statementAssertionTimingMask) &&
        (!(flags & statementAssertionTimingKnown) ||
         !vpiObjectSetContains(VPIObjectSetID::ImmediateAssertionObjects,
                               vpiKind) ||
         ((flags & statementAssertionFinal) &&
          !(flags & statementAssertionDeferred))))
      return false;
    if ((flags & statementEventBlockingMask) &&
        (!(flags & statementEventBlockingKnown) ||
         vpiKind != uint16_t(VPIObjectKind::EventStmt)))
      return false;
    if ((flags & statementJoinTypeMask) &&
        !vpiObjectSetContains(VPIObjectSetID::ForkObjects, vpiKind))
      return false;
    const auto *kind = talos::reflection::findVPIObjectKind(vpiKind);
    if (!kind || kind->role != talos::reflection::VPIObjectRole::Concrete ||
        (kind->families & talos::reflection::vpiFamilyMask(
                              talos::reflection::VPIObjectFamily::Statement)) ==
            0)
      return false;
    bool scopeOwned =
        (kind->families &
         talos::reflection::vpiFamilyMask(
             talos::reflection::VPIObjectFamily::ScopeOwnedStatement)) != 0;
    if (scopeOwned != (ownerIndex == UINT32_MAX))
      return false;
    bool scopeCapable =
        (kind->families & talos::reflection::vpiFamilyMask(
                              talos::reflection::VPIObjectFamily::Scope)) != 0;
    bool isScope = (flags & TALOS_RT_DESIGN_STATEMENT_SCOPE) != 0;
    std::string_view kindName(kind->apiName);
    bool namedScope = kindName == "vpiNamedBegin" || kindName == "vpiNamedFork";
    bool requiresScope =
        namedScope ||
        vpiKind == static_cast<uint16_t>(
                       talos::reflection::VPIObjectKind::ForeachStmt);
    if ((isScope && !scopeCapable) || (requiresScope && !isScope))
      return false;
    if (!scopeOwned) {
      if (ownerIndex >= database.objectCount)
        return false;
      const uint8_t *owner =
          database.data + database.objects + uint64_t{ownerIndex} * kObjectSize;
      uint32_t ownerKind = recordKind(owner);
      if (ownerKind != TALOS_RT_DESIGN_RECORD_PROCESS &&
          ownerKind != TALOS_RT_DESIGN_RECORD_FUNCTION)
        return false;
      if (read64(owner + 16) !=
          database.scopes + uint64_t{scopeIndex} * kScopeSize)
        return false;
    }
    if ((sourceFile == 0 && (line != 0 || column != 0)) ||
        (sourceFile != 0 && (line == 0 || column == 0)))
      return false;
    std::string_view text;
    if (sourceFile != 0 && !getRelativeString(sourceFile, text))
      return false;
    if (name != 0 && !getRelativeString(name, text))
      return false;
    bool named = kind && (std::string_view(kind->apiName) == "vpiNamedBegin" ||
                          std::string_view(kind->apiName) == "vpiNamedFork");
    bool loopScope =
        isScope &&
        (vpiKind ==
             static_cast<uint16_t>(talos::reflection::VPIObjectKind::For) ||
         vpiKind == static_cast<uint16_t>(
                        talos::reflection::VPIObjectKind::ForeachStmt));
    const bool immediateAssertion = talos::reflection::vpiObjectSetContains(
        talos::reflection::VPIObjectSetID::ImmediateAssertionObjects, vpiKind);
    if ((named && name == 0) ||
        (name != 0 &&
         ((!named && !loopScope && !immediateAssertion) || text.empty())))
      return false;
    if (flags & statementGeneratedScope) {
      TableKind table;
      uint32_t lexical = 0;
      if (!effectiveStatementScope(database, index, table, lexical))
        return false;
    }
  }
  return true;
}

bool DatabaseValidator::checkCallSites() {
  if (database.threadOriginBindingCount || database.callSiteBindingCount) {
    // IDs belong to a shared executable code-unit namespace. Legacy images
    // without origin bindings retain their existing per-record-kind checks.
    std::unordered_map<uint64_t, uint64_t> codeUnits;
    for (uint64_t index = 0; index != database.objectCount; ++index) {
      const uint64_t offset = database.objects + index * kObjectSize;
      const uint8_t *record = database.data + offset;
      if (recordKind(record) != TALOS_RT_DESIGN_RECORD_PROCESS &&
          recordKind(record) != TALOS_RT_DESIGN_RECORD_FUNCTION)
        continue;
      auto [entry, inserted] = codeUnits.emplace(read64(record + 8), offset);
      if (!inserted)
        entry->second = 0;
    }
    const auto *originEdge = talos::reflection::findVPITraversal(
        static_cast<uint32_t>(talos::reflection::VPIObjectKind::Thread),
        static_cast<uint32_t>(talos::reflection::VPIRelationKind::OriginRel),
        talos::reflection::VPITraversalMode::Handle);
    uint64_t previous = 0;
    for (uint64_t index = 0; index != database.threadOriginBindingCount;
         ++index) {
      talos::reflection::ThreadOriginBindingView binding(
          database.data + database.threadOriginBindings +
          index * kThreadOriginBindingSize);
      const uint64_t codeUnitID = binding.getCodeUnitID();
      auto codeUnit = codeUnits.find(codeUnitID);
      if (!codeUnitID || codeUnitID > INT64_MAX ||
          (index && codeUnitID <= previous) || binding.getReserved() ||
          binding.getStatementIndex() >= database.statementCount ||
          codeUnit == codeUnits.end() || !codeUnit->second)
        return false;
      const uint8_t *record = database.data + codeUnit->second;
      const uint8_t *statement =
          database.data + database.statements +
          uint64_t{binding.getStatementIndex()} * kStatementSize;
      const uint32_t owner = read32(statement + 8);
      if (owner == UINT32_MAX ||
          read64(record + 16) !=
              database.scopes + uint64_t{read32(statement + 12)} * kScopeSize ||
          (codeUnit->second !=
               database.objects + uint64_t{owner} * kObjectSize &&
           !(read32(record + 4) & TALOS_RT_DESIGN_CAP_INTERNAL)) ||
          !originEdge ||
          !talos::reflection::vpiObjectSetContains(originEdge->targets,
                                                   read16(statement + 36)))
        return false;
      previous = codeUnitID;
    }
    previous = 0;
    uint32_t nextUserTaskSlot = 0;
    for (uint64_t index = 0; index != database.callSiteBindingCount; ++index) {
      talos::reflection::CallSiteBindingView binding(
          database.data + database.callSiteBindings +
          index * kCallSiteBindingSize);
      uint64_t id = binding.getID();
      uint32_t packed = binding.getObjectIndexAndTable();
      uint32_t owner = binding.getOwnerCodeUnitIndex();
      bool userTask =
          binding.getFlags() & talos::reflection::callSiteUserSystemTask;
      if (!id || id > INT64_MAX || (index && id <= previous) ||
          owner >= database.objectCount || !callObjects.insert(packed).second ||
          (binding.getFlags() &
           ~(UINT32_C(7) | talos::reflection::callSiteSequenceMatchItem |
             talos::reflection::callSiteUserSystemTask)) ||
          ((binding.getFlags() & 6) && !(binding.getFlags() & 1)) ||
          ((binding.getFlags() & 6) == 6) ||
          binding.getReserved() != (userTask ? nextUserTaskSlot++ : 0))
        return false;
      const uint64_t ownerOffset =
          database.objects + uint64_t{owner} * kObjectSize;
      const uint8_t *codeUnit = database.data + ownerOffset;
      auto found = codeUnits.find(read64(codeUnit + 8));
      if (found == codeUnits.end() || found->second != ownerOffset)
        return false;
      using talos::reflection::TableKind;
      uint32_t target = talos::reflection::unpackTableIndex(packed);
      uint32_t kind = 0;
      switch (talos::reflection::unpackTableIndexKind(packed)) {
      case TableKind::Statement: {
        if (target >= database.statementCount)
          return false;
        const uint8_t *statement = database.data + database.statements +
                                   uint64_t{target} * kStatementSize;
        if (read32(statement + 8) != owner)
          return false;
        kind = read16(statement + 36);
        break;
      }
      case TableKind::Object: {
        if (target >= database.objectCount)
          return false;
        const uint8_t *object =
            database.data + database.objects + uint64_t{target} * kObjectSize;
        if (recordKind(object) != TALOS_RT_DESIGN_RECORD_STATIC_OBJECT ||
            read64(object + 16) != read64(codeUnit + 16) ||
            read64(object + 48) || read64(object + 56) || read64(object + 80))
          return false;
        kind = recordVPIKind(object);
        break;
      }
      default:
        return false;
      }
      using Kind = talos::reflection::VPIObjectKind;
      switch (static_cast<Kind>(kind)) {
      case Kind::TaskCall:
      case Kind::FuncCall:
      case Kind::MethodTaskCall:
      case Kind::MethodFuncCall:
      case Kind::SysTaskCall:
      case Kind::SysFuncCall:
        break;
      default:
        return false;
      }
      if (userTask && kind != static_cast<uint32_t>(Kind::SysTaskCall))
        return false;
      if ((binding.getFlags() & 1) &&
          kind != static_cast<uint32_t>(Kind::MethodFuncCall) &&
          kind != static_cast<uint32_t>(Kind::MethodTaskCall) &&
          kind != static_cast<uint32_t>(Kind::FuncCall) &&
          kind != static_cast<uint32_t>(Kind::TaskCall))
        return false;
      if (binding.getFlags() & talos::reflection::callSiteSequenceMatchItem) {
        if (talos::reflection::unpackTableIndexKind(packed) !=
                TableKind::Object ||
            !talos::reflection::isVPIMatchCall(kind))
          return false;
        unclaimedMatchCalls.insert(packed);
      } else if (talos::reflection::unpackTableIndexKind(packed) ==
                     TableKind::Object &&
                 talos::reflection::isVPIFunctionCall(kind)) {
        operandCalls.insert(packed);
      }
      uint32_t initializer = 0;
      if (findInitializerSource(database, read64(codeUnit + 8), initializer) &&
          talos::reflection::unpackTableIndexKind(packed) ==
              TableKind::Statement)
        return false;
      callOwners.emplace(packed, owner);
      previous = id;
    }
  }
  return true;
}

bool DatabaseValidator::checkStatementParents() {
  // Every full static call is owned by an explicit occurrence binding. The
  // general static-kind allowance must not admit forged unbound call records.
  for (uint32_t index = 0; index != database.objectCount; ++index) {
    const uint8_t *object =
        database.data + database.objects + uint64_t{index} * kObjectSize;
    if (recordKind(object) != TALOS_RT_DESIGN_RECORD_STATIC_OBJECT ||
        !talos::reflection::vpiObjectSetContains(
            talos::reflection::VPIObjectSetID::TaskFunctionCallObjects,
            recordVPIKind(object)))
      continue;
    uint32_t packed = 0;
    if (!talos::reflection::tryPackTableIndex(
            talos::reflection::TableKind::Object, index, packed))
      return false;
    if (callObjects.count(packed) == 0)
      return false;
  }
  struct ParentWorkItem {
    uint32_t index;
    bool finish;
  };
  std::vector<ParentWorkItem> parentWorklist;
  auto validateParent = [&](uint32_t root) {
    parentWorklist.clear();
    parentWorklist.push_back({root, false});
    while (!parentWorklist.empty()) {
      ParentWorkItem item = parentWorklist.back();
      parentWorklist.pop_back();
      if (item.finish) {
        parentState[item.index] = 2;
        continue;
      }
      if (parentState[item.index] == 1)
        return false;
      if (parentState[item.index] == 2)
        continue;
      parentState[item.index] = 1;
      parentWorklist.push_back({item.index, true});
      const uint8_t *statement = database.data + database.statements +
                                 uint64_t{item.index} * kStatementSize;
      uint32_t parent = read32(statement + 16);
      if (parent == UINT32_MAX)
        continue;
      const uint8_t *parentStatement = database.data + database.statements +
                                       uint64_t{parent} * kStatementSize;
      if (read32(parentStatement + 8) != read32(statement + 8) ||
          read32(parentStatement + 12) != read32(statement + 12))
        return false;
      parentWorklist.push_back({parent, false});
    }
    return true;
  };
  for (uint32_t index = 0; index != database.statementCount; ++index)
    if (parentState[index] != 2 && !validateParent(index))
      return false;
  return true;
}

bool DatabaseValidator::checkStaticObjects() {
  uint64_t previousStaticObjectID = 0;
  for (uint64_t index = 0; index != database.staticObjectCount; ++index) {
    const uint8_t *object =
        database.data + database.staticObjects + index * kStaticObjectSize;
    uint64_t id = read64(object);
    uint32_t scopeIndex = read32(object + 8);
    uint32_t sourceFile = read32(object + 12);
    uint32_t name = read32(object + 16);
    uint32_t line = read32(object + 20);
    uint32_t column = read32(object + 24);
    uint16_t vpiKind = read16(object + 28);
    uint16_t flags = read16(object + 30);
    uint16_t supportedFlags = parameterSourceFlags;
    using namespace talos::reflection;
    bool assertionFormal = isVPIAssertionFormal(vpiKind);
    bool clockingIO = vpiKind == uint32_t(VPIObjectKind::ClockingIODecl);
    if (vpiKind == uint32_t(VPIObjectKind::Attribute)) {
      ++attributeCount;
      supportedFlags = attributeOnDefinition;
      if (!name || scopeIndex == UINT32_MAX ||
          !staticObjectSemanticRoots[index] || line > INT32_MAX)
        return false;
    }
    if (isVPIClockingObject(vpiKind)) {
      supportedFlags |= clockingEdgeMask;
      if (!validClockingEdgeFlags(flags))
        return false;
    }
    if (vpiKind == uint32_t(VPIObjectKind::SpecParam)) {
      if (!name || flags || scopeIndex >= database.scopeCount ||
          !staticObjectSemanticRoots[index])
        return false;
      uint32_t instance = recordVPIKind(database.data + database.scopes +
                                        uint64_t{scopeIndex} * kScopeSize);
      if (instance != uint32_t(VPIObjectKind::Module) &&
          instance != uint32_t(VPIObjectKind::Interface))
        return false;
      specparams.try_emplace(index, 0);
    }
    if (vpiKind == uint32_t(VPIObjectKind::ModPath) ||
        vpiKind == uint32_t(VPIObjectKind::PathTerm)) {
      bool path = vpiKind == uint32_t(VPIObjectKind::ModPath);
      supportedFlags = path ? modulePathFlagMask : pathTermFlagMask;
      if (name || scopeIndex >= database.scopeCount ||
          staticObjectSemanticRoots[index] ||
          (path && ((flags & 3) == 3 || ((flags >> 2) & 3) == 3)))
        return false;
      if (path)
        modulePaths.try_emplace(index);
      else
        pathTerms.try_emplace(index);
    }
    if (vpiKind == uint32_t(VPIObjectKind::Tchk) ||
        vpiKind == uint32_t(VPIObjectKind::TchkTerm)) {
      bool check = vpiKind == uint32_t(VPIObjectKind::Tchk);
      supportedFlags = check ? timingCheckFlags : timingCheckEdgeMask;
      if (name || scopeIndex >= database.scopeCount ||
          staticObjectSemanticRoots[index] ||
          recordVPIKind(database.data + database.scopes +
                        uint64_t{scopeIndex} * kScopeSize) !=
              uint32_t(VPIObjectKind::Module))
        return false;
      if (check) {
        if (!vpiTimingCheckLayout(flags & timingCheckTypeMask) ||
            ((flags & timingCheckArgumentsUnavailable) &&
             (flags & timingCheckHasNotifier)))
          return false;
        timingChecks.try_emplace(index);
      } else {
        timingTerms.try_emplace(index);
      }
    }
    bool assertionLocal = flags & TALOS_RT_DESIGN_CAP_ASSERTION_LOCAL;
    if (assertionLocal !=
        vpiObjectSetContains(VPIObjectSetID::DataVariableObjects, vpiKind))
      return false;
    if (assertionLocal) {
      if (flags != TALOS_RT_DESIGN_CAP_ASSERTION_LOCAL || name == 0 ||
          scopeIndex == UINT32_MAX || !staticObjectSemanticRoots[index])
        return false;
      supportedFlags |= TALOS_RT_DESIGN_CAP_ASSERTION_LOCAL;
    }
    if (vpiKind == uint32_t(VPIObjectKind::IODecl)) {
      supportedFlags |= staticIODirectionMask;
      if (!name || scopeIndex == UINT32_MAX ||
          !staticObjectSemanticRoots[index] || flags > kVPIIODirectionRef)
        return false;
    }
    if (assertionFormal) {
      supportedFlags |= assertionFormalDirectionMask;
      if (name == 0 || !isVPIAssertionFormalDirection(
                           vpiKind, decodeAssertionFormalDirection(flags)))
        return false;
    }
    if (clockingIO) {
      ++clockingIOCount;
      supportedFlags |= assertionFormalDirectionMask;
      uint32_t direction = decodeAssertionFormalDirection(flags);
      if (name == 0 || scopeIndex == UINT32_MAX ||
          !isVPIClockingIODirection(direction) ||
          (!(direction & 1) && (clockingEdgeField(flags, 651) & 3)) ||
          (!(direction & 2) && (clockingEdgeField(flags, 652) & 3)))
        return false;
    }
    bool isPropertyInstance = vpiKind == uint32_t(VPIObjectKind::PropertyInst);
    propertyInstanceCount += isPropertyInstance;
    assertionOccurrenceCount +=
        isPropertyInstance ||
        vpiKind == uint32_t(VPIObjectKind::PropertySpec) || assertionFormal ||
        assertionLocal;
    if (!assertionFormal && !clockingIO &&
        (flags & concurrentAssertionPropertyMask)) {
      if (!vpiObjectSetContains(VPIObjectSetID::ConcurrentAssertionObjects,
                                vpiKind) ||
          ((flags & assertionClockInferredBits.value) &&
           !(flags & assertionClockInferredBits.known)) ||
          ((flags & assertionCoverSequenceBits.value) &&
           !(flags & assertionCoverSequenceBits.known)) ||
          ((flags & assertionCoverSequenceBits.known) &&
           vpiKind != uint32_t(VPIObjectKind::Cover)))
        return false;
      supportedFlags |= concurrentAssertionPropertyMask;
    }
    if (vpiKind ==
        static_cast<uint32_t>(talos::reflection::VPIObjectKind::Parameter))
      supportedFlags |= TALOS_RT_DESIGN_CAP_PARAMETER_EXPLICIT_RANGE;
    if ((index != 0 && id <= previousStaticObjectID) ||
        (scopeIndex != UINT32_MAX && scopeIndex >= database.scopeCount) ||
        (flags & ~supportedFlags) != 0 ||
        !validParameterSourceFlags(vpiKind, flags) ||
        (sourceFile == 0 && (line != 0 || column != 0)) ||
        (sourceFile != 0 && (line == 0 || column == 0)))
      return false;
    previousStaticObjectID = id;
    const auto *kind = talos::reflection::findVPIObjectKind(vpiKind);
    if (!kind ||
        !talos::reflection::hasVPIObjectRepresentation(
            vpiKind, talos::reflection::VPIObjectRepresentation::StaticImage))
      return false;
    std::string_view text;
    if ((sourceFile != 0 && !getRelativeString(sourceFile, text)) ||
        (name != 0 && !getRelativeString(name, text)))
      return false;
    if (vpiKind == uint32_t(VPIObjectKind::Attribute) &&
        database.data[database.strings + name - 1] != 0)
      return false;
  }
  return true;
}

bool DatabaseValidator::checkDefinitions() {
  boundDefinitions = std::vector<bool>(database.definitionCount, false);
  uint32_t nextDefinitionMember = 0;
  uint32_t nextDefinitionMemberRelation = 0;
  uint32_t nextDefinitionMemberRelationTarget = 0;
  for (uint64_t index = 0; index != database.definitionCount; ++index) {
    const uint8_t *definition =
        database.data + database.definitions + index * kDefinitionSize;
    uint16_t kind = read16(definition);
    uint16_t flags = read16(definition + 2);
    uint32_t name = read32(definition + 4);
    uint32_t file = read32(definition + 8);
    uint32_t line = read32(definition + 12);
    uint32_t firstMember = read32(definition + 16);
    uint32_t memberCount = read32(definition + 20);
    uint32_t firstRelation = read32(definition + 24);
    uint32_t relationCount = read32(definition + 28);
    using Kind = talos::reflection::VPIObjectKind;
    bool primitive = kind == static_cast<uint16_t>(Kind::Gate) ||
                     kind == static_cast<uint16_t>(Kind::Switch);
    using namespace talos::reflection;
    bool udp = kind == uint16_t(Kind::UdpDefn);
    const auto *primitiveType =
        primitive ? findVPIBuiltinPrimitive(flags) : nullptr;
    uint16_t netType = definitionDefaultNetType(flags);
    uint16_t drive = definitionUnconnectedDrive(flags);
    if ((primitive ? !primitiveType || primitiveType->objectKind != kind ||
                         file != 0 || line != 0 || memberCount != 0 ||
                         relationCount != 0
         : udp ? !isVPIUdpPrimitive(flags) || file || line || memberCount ||
                     relationCount
               : !vpiObjectSetContains(
                     VPIObjectSetID::DefinitionInstanceObjects, kind) ||
                     (flags & ~definitionDirectiveMask) ||
                     (netType && !findVPIIntegerPropertyValue(13, netType)) ||
                     (drive && !findVPIIntegerPropertyValue(14, drive))) ||
        name == 0 || line > INT32_MAX || (file == 0) != (line == 0) ||
        (memberCount != 0 && firstMember != nextDefinitionMember) ||
        firstMember > database.definitionMemberCount ||
        memberCount > database.definitionMemberCount - firstMember ||
        firstRelation != nextDefinitionMemberRelation ||
        firstRelation > database.definitionMemberRelationCount ||
        relationCount > database.definitionMemberRelationCount - firstRelation)
      return false;
    std::string_view text;
    if (!getRelativeString(name, text) || text.empty() ||
        (primitive && text != primitiveType->sourceName) ||
        (file != 0 && !getRelativeString(file, text)))
      return false;

    std::unordered_set<std::string_view> memberNames;
    for (uint32_t ordinal = 0; ordinal != memberCount; ++ordinal) {
      const uint8_t *member =
          database.data + database.definitionMembers +
          uint64_t{firstMember + ordinal} * kDefinitionMemberSize;
      uint32_t memberName = read32(member);
      uint32_t memberFile = read32(member + 4);
      uint32_t memberLine = read32(member + 8);
      uint32_t memberColumn = read32(member + 12);
      uint16_t memberKind = read16(member + 16);
      uint16_t memberFlags = read16(member + 18);
      const auto *descriptor = talos::reflection::findVPIObjectKind(memberKind);
      if (!descriptor ||
          descriptor->role != talos::reflection::VPIObjectRole::Concrete ||
          (memberKind == uint32_t(Kind::ParamAssign) ? memberName != 0
                                                     : memberName == 0) ||
          memberLine > INT32_MAX ||
          (memberFile == 0 ? memberLine != 0 || memberColumn != 0
                           : memberLine == 0 || memberColumn == 0) ||
          (memberKind == uint16_t(Kind::ParamAssign)
               ? (kind != uint16_t(Kind::Module) &&
                  kind != uint16_t(Kind::Interface)) ||
                     (memberFlags &
                      ~(kDefinitionAssignmentNamed | kDefinitionAssignmentType |
                        kDefinitionAssignmentDefault |
                        kDefinitionParameterDefaultUnavailable |
                        kDefinitionParameterOriginalDefault)) != 0 ||
                     bool(memberFlags &
                          kDefinitionParameterDefaultUnavailable) ==
                         bool(memberFlags &
                              kDefinitionParameterOriginalDefault) ||
                     ((memberFlags & kDefinitionAssignmentDefault) &&
                      (!(memberFlags & kDefinitionAssignmentNamed) ||
                       !(memberFlags & kDefinitionParameterDefaultUnavailable)))
           : memberKind == static_cast<uint16_t>(Kind::IODecl) ? memberFlags > 6
           : memberKind == static_cast<uint16_t>(Kind::Parameter)
               ? (memberFlags &
                  ~(kDefinitionParameterLocal | kDefinitionParameterRange |
                    kDefinitionParameterDefaultUnavailable |
                    kDefinitionParameterOriginalDefault)) != 0
           : memberKind == static_cast<uint16_t>(Kind::TypeParameter)
               ? (memberFlags & ~(kDefinitionParameterLocal |
                                  kDefinitionParameterDefaultUnavailable |
                                  kDefinitionParameterOriginalDefault)) != 0
               : true) ||
          ((memberFlags & kDefinitionParameterDefaultUnavailable) &&
           (memberFlags & kDefinitionParameterOriginalDefault)) ||
          (memberName && (!getRelativeString(memberName, text) ||
                          text.empty() || !memberNames.insert(text).second)) ||
          (memberFile != 0 && !getRelativeString(memberFile, text)))
        return false;
    }

    uint16_t previousSelector = 0;
    for (uint32_t ordinal = 0; ordinal != relationCount; ++ordinal) {
      const uint8_t *relation =
          database.data + database.definitionMemberRelations +
          uint64_t{firstRelation + ordinal} * kDefinitionMemberRelationSize;
      uint16_t selector = read16(relation);
      uint16_t relationFlags = read16(relation + 2);
      uint32_t firstTarget = read32(relation + 4);
      uint32_t targetCount = read32(relation + 8);
      auto *edge = talos::reflection::findVPITraversal(
          kind, selector, talos::reflection::VPITraversalMode::Iterate);
      if (relationFlags != 0 || targetCount == 0 ||
          (ordinal != 0 && selector <= previousSelector) ||
          firstTarget != nextDefinitionMemberRelationTarget ||
          firstTarget > database.definitionMemberRelationTargetCount ||
          targetCount >
              database.definitionMemberRelationTargetCount - firstTarget ||
          !edge || !isDefinitionMemberInventory(*edge))
        return false;
      previousSelector = selector;
      uint32_t expectedCount = 0;
      for (uint32_t memberOrdinal = 0; memberOrdinal != memberCount;
           ++memberOrdinal) {
        const uint8_t *member =
            database.data + database.definitionMembers +
            uint64_t{firstMember + memberOrdinal} * kDefinitionMemberSize;
        expectedCount += talos::reflection::vpiObjectSetContains(
            edge->targets, read16(member + 16));
      }
      if (targetCount != expectedCount)
        return false;
      uint32_t previousTarget = 0;
      for (uint32_t targetOrdinal = 0; targetOrdinal != targetCount;
           ++targetOrdinal) {
        const uint8_t *target = database.data +
                                database.definitionMemberRelationTargets +
                                uint64_t{firstTarget + targetOrdinal} *
                                    kDefinitionMemberRelationTargetSize;
        uint32_t memberIndex = read32(target);
        if (memberIndex < firstMember ||
            memberIndex - firstMember >= memberCount ||
            (targetOrdinal != 0 && memberIndex <= previousTarget))
          return false;
        const uint8_t *member = database.data + database.definitionMembers +
                                uint64_t{memberIndex} * kDefinitionMemberSize;
        if (!talos::reflection::vpiObjectSetContains(edge->targets,
                                                     read16(member + 16)))
          return false;
        previousTarget = memberIndex;
      }
      nextDefinitionMemberRelationTarget += targetCount;
    }
    auto [firstEdge, lastEdge] = traversalRange(kind);
    for (auto it = firstEdge; it != lastEdge; ++it) {
      const auto &edge = *it;
      if (!isDefinitionMemberInventory(edge))
        continue;
      bool expected = false, found = false;
      for (uint32_t ordinal = 0; ordinal != memberCount; ++ordinal)
        expected |= talos::reflection::vpiObjectSetContains(
            edge.targets,
            read16(database.data + database.definitionMembers +
                   uint64_t{firstMember + ordinal} * kDefinitionMemberSize +
                   16));
      for (uint32_t ordinal = 0; ordinal != relationCount; ++ordinal)
        found |= read16(database.data + database.definitionMemberRelations +
                        uint64_t{firstRelation + ordinal} *
                            kDefinitionMemberRelationSize) == edge.selector;
      if (expected != found)
        return false;
    }
    nextDefinitionMember += memberCount;
    nextDefinitionMemberRelation += relationCount;
  }
  if (nextDefinitionMember != database.definitionMemberCount ||
      nextDefinitionMemberRelation != database.definitionMemberRelationCount ||
      nextDefinitionMemberRelationTarget !=
          database.definitionMemberRelationTargetCount)
    return false;

  uint32_t nextSpecializationBinding = 0;
  for (uint32_t index = 0; index != database.definitionSpecializationCount;
       ++index) {
    const uint8_t *specialization =
        database.data + database.definitionSpecializations +
        uint64_t{index} * kDefinitionSpecializationSize;
    uint32_t definitionIndex = read32(specialization);
    uint32_t firstBinding = read32(specialization + 4);
    uint32_t bindingCount = read32(specialization + 8);
    if (definitionIndex >= database.definitionCount ||
        firstBinding != nextSpecializationBinding ||
        firstBinding > database.definitionSpecializationBindingCount ||
        bindingCount >
            database.definitionSpecializationBindingCount - firstBinding)
      return false;
    const uint8_t *definition = database.data + database.definitions +
                                uint64_t{definitionIndex} * kDefinitionSize;
    uint32_t firstMember = read32(definition + 16);
    uint32_t memberCount = read32(definition + 20);
    // Built-in primitive definitions have no effective-type specialization.
    uint32_t expectedBindings = 0;
    for (uint32_t ordinal = 0; ordinal != memberCount; ++ordinal)
      expectedBindings += !definitionAssignment(
          database.data + database.definitionMembers +
          uint64_t{firstMember + ordinal} * kDefinitionMemberSize);
    if (!talos::reflection::vpiObjectSetContains(
            talos::reflection::VPIObjectSetID::DefinitionInstanceObjects,
            read16(definition)) ||
        bindingCount != expectedBindings)
      return false;
    uint32_t previousMember = 0;
    for (uint32_t ordinal = 0; ordinal != bindingCount; ++ordinal) {
      const uint8_t *binding = database.data +
                               database.definitionSpecializationBindings +
                               uint64_t{firstBinding + ordinal} *
                                   kDefinitionSpecializationBindingSize;
      uint32_t memberIndex = read32(binding);
      uint32_t semanticType = read32(binding + 4);
      if (memberIndex < firstMember ||
          memberIndex - firstMember >= memberCount ||
          semanticType >= database.semanticTypeCount ||
          definitionAssignment(database.data + database.definitionMembers +
                               uint64_t{memberIndex} * kDefinitionMemberSize) ||
          (ordinal != 0 && memberIndex <= previousMember))
        return false;
      previousMember = memberIndex;
    }
    nextSpecializationBinding += bindingCount;
  }
  if (nextSpecializationBinding !=
      database.definitionSpecializationBindingCount)
    return false;

  for (uint32_t index = 0;
       index != database.definitionSpecializationBindingCount; ++index) {
    const uint8_t *binding =
        database.data + database.definitionSpecializationBindings +
        uint64_t{index} * kDefinitionSpecializationBindingSize;
    const uint8_t *member = database.data + database.definitionMembers +
                            uint64_t{read32(binding)} * kDefinitionMemberSize;
    if (read16(member + 16) !=
        static_cast<uint16_t>(talos::reflection::VPIObjectKind::Parameter))
      continue;
    if (nextParameterValue == database.definitionParameterValueCount)
      return false;
    const uint8_t *valueBinding =
        database.data + database.definitionParameterValues +
        uint64_t{nextParameterValue++} * kDefinitionParameterValueSize;
    uint32_t valueIndex = read32(valueBinding + 4);
    if (read32(valueBinding) != index ||
        valueIndex >= database.frozenValueCount)
      return false;
    uint32_t semanticIndex = read32(binding + 4);
    const uint8_t *semantic = database.data + database.semanticTypes +
                              uint64_t{semanticIndex} * kSemanticTypeSize;
    uint32_t semanticFlags = read32(semantic);
    if ((read16(member + 18) & (UINT16_C(1) << 9)) &&
        ((semanticFlags & UINT32_C(0xff)) !=
             TALOS_RT_DESIGN_SEMANTIC_PACKED_ARRAY ||
         !(semanticFlags & TALOS_RT_DESIGN_SEMANTIC_HAS_RANGE)))
      return false;
    using talos::reflection::FrozenValueKind;
    auto expectedKind = FrozenValueKind::Packed;
    switch (semanticFlags & UINT32_C(0xff)) {
    case TALOS_RT_DESIGN_SEMANTIC_SHORT_REAL:
    case TALOS_RT_DESIGN_SEMANTIC_REAL:
    case TALOS_RT_DESIGN_SEMANTIC_REALTIME:
      expectedKind = FrozenValueKind::Real;
      break;
    case TALOS_RT_DESIGN_SEMANTIC_GENERIC_INTEGRAL:
    case TALOS_RT_DESIGN_SEMANTIC_BIT:
    case TALOS_RT_DESIGN_SEMANTIC_LOGIC:
    case TALOS_RT_DESIGN_SEMANTIC_REG:
    case TALOS_RT_DESIGN_SEMANTIC_BYTE:
    case TALOS_RT_DESIGN_SEMANTIC_SHORT_INT:
    case TALOS_RT_DESIGN_SEMANTIC_INT:
    case TALOS_RT_DESIGN_SEMANTIC_LONG_INT:
    case TALOS_RT_DESIGN_SEMANTIC_INTEGER:
    case TALOS_RT_DESIGN_SEMANTIC_TIME:
    case TALOS_RT_DESIGN_SEMANTIC_ENUM:
    case TALOS_RT_DESIGN_SEMANTIC_PACKED_ARRAY:
    case TALOS_RT_DESIGN_SEMANTIC_PACKED_STRUCT:
    case TALOS_RT_DESIGN_SEMANTIC_PACKED_UNION:
      break;
    default:
      return false;
    }
    const uint8_t *value = database.data + database.frozenValues +
                           uint64_t{valueIndex} * kFrozenValueSize;
    uint64_t width = 0;
    if ((read32(value) & talos::reflection::frozenValueKindMask) !=
            uint32_t(expectedKind) ||
        semanticPackedBitWidth(database, semanticIndex, &width) !=
            TALOS_RT_OK ||
        width != read64(value + 8) ||
        ((semanticFlags & TALOS_RT_DESIGN_SEMANTIC_SIGNED) != 0) !=
            ((read32(value) & talos::reflection::frozenValueSigned) != 0) ||
        ((semanticFlags & TALOS_RT_DESIGN_SEMANTIC_FOUR_STATE) != 0) !=
            ((read32(value) & talos::reflection::frozenValueFourState) != 0))
      return false;
    frozenValueReferenced[valueIndex] = 1;
  }
  return true;
}

bool DatabaseValidator::checkExpressions() {
  std::vector<std::pair<uint32_t, uint32_t>> attributeTargets;
  attributeTargets.reserve(database.expressionAttributeCount);
  std::pair<uint32_t, uint32_t> previousAttributeOwner{};
  uint32_t previousAttributeObject = 0;
  for (uint32_t index = 0; index != database.expressionAttributeCount;
       ++index) {
    auto entry = expressionAttributeAt(database, index);
    std::pair owner{entry.getRoot(), entry.getNode()};
    const uint8_t *root = expressionRoot(database, entry.getRoot());
    const uint8_t *recipe = root ? expressionTemplate(database, root) : nullptr;
    const uint8_t *node =
        recipe ? expressionNode(database, recipe, entry.getNode()) : nullptr;
    uint32_t scope = 0;
    using Kind = talos::reflection::VPIObjectKind;
    if ((index && owner < previousAttributeOwner) || !node ||
        isDefinitionDefault(root) ||
        read16(node) != uint32_t(Kind::Operation) ||
        entry.getObject() >= database.staticObjectCount ||
        !expressionContext(database, root, scope))
      return false;
    const uint8_t *object = database.data + database.staticObjects +
                            uint64_t{entry.getObject()} * kStaticObjectSize;
    if (read16(object + 28) != uint32_t(Kind::Attribute) ||
        read32(object + 8) != scope ||
        (read16(object + 30) & talos::reflection::attributeOnDefinition))
      return false;
    previousAttributeOwner = owner;
    attributeTargets.emplace_back(read32(root + 4), entry.getNode());
    uint32_t row = read32(database.data + database.expressionAttributeReverse +
                          uint64_t{index} * sizeof(uint32_t));
    if (row >= database.expressionAttributeCount)
      return false;
    uint32_t attribute = expressionAttributeAt(database, row).getObject();
    if (index && attribute <= previousAttributeObject)
      return false;
    previousAttributeObject = attribute;
  }
  std::sort(attributeTargets.begin(), attributeTargets.end());
  if (!unprovenPrimitiveWrites.empty())
    return false;
  if (!validateExpressions(database, frozenValueReferenced, unclaimedMatchCalls,
                           operandCalls, assertionLexicalUses,
                           lexicalCallScopes, letFormalProofs, attributeTargets,
                           specifyTermSignals, primitiveDelayArities))
    return false;
  // A flagged match-item call is the item of exactly one projection.
  if (!unclaimedMatchCalls.empty())
    return false;
  if (nextParameterValue != database.definitionParameterValueCount ||
      std::find(frozenValueReferenced.begin(), frozenValueReferenced.end(),
                uint8_t{0}) != frozenValueReferenced.end())
    return false;
  return true;
}

bool DatabaseValidator::checkDefinitionBindings() {
  uint32_t previousDefinitionSource = 0;
  uint32_t nextDefinitionMemberEndpoint = 0;
  uint64_t fixedPropertyIndex = 0;
  for (uint64_t index = 0; index != database.definitionBindingCount; ++index) {
    const uint8_t *binding = database.data + database.definitionBindings +
                             index * kDefinitionBindingSize;
    uint32_t packedSource = read32(binding);
    uint32_t definitionIndex = read32(binding + 4);
    uint32_t specializationIndex = read32(binding + 8);
    uint32_t firstMemberEndpoint = read32(binding + 12);
    auto table = talos::reflection::unpackTableIndexKind(packedSource);
    uint32_t sourceIndex = talos::reflection::unpackTableIndex(packedSource);
    if ((index != 0 && packedSource <= previousDefinitionSource) ||
        (table == talos::reflection::TableKind::Scope
             ? sourceIndex >= database.scopeCount
             : table != talos::reflection::TableKind::Object ||
                   sourceIndex >= database.objectCount) ||
        definitionIndex >= database.definitionCount ||
        firstMemberEndpoint != nextDefinitionMemberEndpoint ||
        (specializationIndex != UINT32_MAX &&
         specializationIndex >= database.definitionSpecializationCount))
      return false;
    previousDefinitionSource = packedSource;
    bool primitive = table == talos::reflection::TableKind::Object;
    const uint8_t *source =
        database.data + (primitive ? database.objects : database.scopes) +
        uint64_t{sourceIndex} * (primitive ? kObjectSize : kScopeSize);
    const uint8_t *definition = database.data + database.definitions +
                                uint64_t{definitionIndex} * kDefinitionSize;
    using Kind = talos::reflection::VPIObjectKind;
    uint32_t sourceKind = recordVPIKind(source);
    uint32_t definitionKind = read16(definition);
    bool udpInstance = sourceKind == uint32_t(Kind::Udp) &&
                       definitionKind == uint32_t(Kind::UdpDefn);
    if (primitive &&
        (recordKind(source) != TALOS_RT_DESIGN_RECORD_STATIC_OBJECT ||
         (sourceKind != uint32_t(Kind::Gate) &&
          sourceKind != uint32_t(Kind::Switch) &&
          sourceKind != uint32_t(Kind::UdpDefn) && !udpInstance) ||
         specializationIndex != UINT32_MAX))
      return false;
    uint32_t memberCount = read32(definition + 20);
    uint32_t endpointCount = definitionEndpointCount(database, definition);
    for (uint32_t ordinal = 0; ordinal != read32(definition + 28); ++ordinal) {
      const uint8_t *group = database.data +
                             database.definitionMemberRelations +
                             uint64_t{read32(definition + 24) + ordinal} *
                                 kDefinitionMemberRelationSize;
      sharedMemberInventories.insert((uint64_t{packedSource} << 16) |
                                     read16(group));
    }
    if (firstMemberEndpoint > database.definitionMemberEndpointCount ||
        endpointCount >
            database.definitionMemberEndpointCount - firstMemberEndpoint)
      return false;
    if (sourceKind != definitionKind && !udpInstance)
      return false;
    if (specializationIndex == UINT32_MAX && read32(definition + 20) != 0)
      return false;
    if (specializationIndex != UINT32_MAX) {
      const uint8_t *specialization =
          database.data + database.definitionSpecializations +
          uint64_t{specializationIndex} * kDefinitionSpecializationSize;
      if (read32(specialization) != definitionIndex)
        return false;
    }
    const auto *exprEdge = talos::reflection::findVPITraversal(
        static_cast<uint32_t>(talos::reflection::VPIObjectKind::IODecl),
        static_cast<uint32_t>(talos::reflection::VPIRelationKind::ExprRel),
        talos::reflection::VPITraversalMode::Handle);
    const auto *refActualEdge = talos::reflection::findVPITraversal(
        static_cast<uint32_t>(talos::reflection::VPIObjectKind::RefObj),
        static_cast<uint32_t>(talos::reflection::VPIRelationKind::ActualRel),
        talos::reflection::VPITraversalMode::Handle);
    uint32_t endpointOrdinal = 0;
    std::unordered_set<uint32_t> assignmentTargets;
    for (uint32_t ordinal = 0; ordinal != memberCount; ++ordinal) {
      const uint8_t *member =
          database.data + database.definitionMembers +
          uint64_t{read32(definition + 16) + ordinal} * kDefinitionMemberSize;
      if (!definitionAssignment(member) &&
          read16(member + 16) !=
              static_cast<uint16_t>(talos::reflection::VPIObjectKind::IODecl))
        continue;
      const uint8_t *endpoint =
          database.data + database.definitionMemberEndpoints +
          uint64_t{firstMemberEndpoint + endpointOrdinal++} *
              kDefinitionMemberEndpointSize;
      uint32_t packedTarget = read32(endpoint);
      if (definitionAssignment(member)) {
        if (primitive || packedTarget >= database.expressionBoundMemberCount ||
            !assignmentTargets.insert(packedTarget).second)
          return false;
        const uint8_t *pair =
            database.data + database.expressionBoundMembers +
            uint64_t{packedTarget} * kExpressionBoundMemberSize;
        uint32_t childScope = 0, childMember = 0;
        const uint8_t *target = nullptr;
        if (!virtualMemberForCursor(
                database,
                virtualToken(kVirtualMemberTag, read32(pair), read32(pair + 4)),
                childScope, childMember, target) ||
            read16(target + 16) != definitionSourceKind(member) ||
            (read16(target + 18) & kDefinitionParameterLocal) ||
            read64(database.data + database.scopes +
                   uint64_t{childScope} * kScopeSize + 16) !=
                database.scopes + uint64_t{sourceIndex} * kScopeSize)
          return false;
        continue;
      }
      if (packedTarget == UINT32_MAX)
        continue;
      auto targetTable = talos::reflection::unpackTableIndexKind(packedTarget);
      uint64_t targetOffset = 0;
      if (!exprEdge || targetTable != talos::reflection::TableKind::Object ||
          !packedObjectReferenceOffset(database, packedTarget, targetOffset))
        return false;
      const uint8_t *target = database.data + targetOffset;
      uint32_t targetRecordKind = recordKind(target);
      if (targetRecordKind != TALOS_RT_DESIGN_RECORD_STORAGE &&
          targetRecordKind != TALOS_RT_DESIGN_RECORD_NET)
        return false;
      uint32_t targetType = recordVPIKind(target);
      uint16_t direction = read16(member + 18);
      if (direction == kVPIIODirectionRef) {
        uint32_t memberSemanticType = 0;
        uint64_t memberBitWidth = 0;
        if (targetRecordKind != TALOS_RT_DESIGN_RECORD_STORAGE ||
            !refActualEdge ||
            !talos::reflection::vpiObjectSetContains(
                exprEdge->targets,
                static_cast<uint32_t>(
                    talos::reflection::VPIObjectKind::RefObj)) ||
            !talos::reflection::vpiObjectSetContains(refActualEdge->targets,
                                                     targetType) ||
            !findDefinitionMemberSemanticRoot(database, specializationIndex,
                                              read32(definition + 16) + ordinal,
                                              memberSemanticType) ||
            memberSemanticType >= database.semanticTypeCount)
          return false;
        // A type that is not packed has no width in bits to compare.
        talos_rt_status width = semanticPackedBitWidth(
            database, memberSemanticType, &memberBitWidth);
        if (width != TALOS_RT_EOF &&
            (width != TALOS_RT_OK || read64(target + 56) != memberBitWidth))
          return false;
      } else if (!talos::reflection::vpiObjectSetContains(exprEdge->targets,
                                                          targetType)) {
        return false;
      }
      if (direction != kVPIIODirectionRef &&
          read64(target + 16) !=
              database.scopes + uint64_t{sourceIndex} * kScopeSize)
        return false;
      bool virtualInterface =
          targetType ==
          static_cast<uint32_t>(
              talos::reflection::VPIObjectKind::VirtualInterfaceVar);
      if (virtualInterface ? direction != 0 && direction != kVPIIODirectionRef
                           : (direction < 1 || direction > 3) &&
                                 direction != kVPIIODirectionRef)
        return false;
    }
    nextDefinitionMemberEndpoint += endpointCount;
    while (fixedPropertyIndex != database.fixedPropertyCount) {
      const uint8_t *property = database.data + database.fixedProperties +
                                fixedPropertyIndex * kFixedPropertySize;
      uint32_t propertySource = read32(property);
      if (propertySource < packedSource) {
        ++fixedPropertyIndex;
        continue;
      }
      if (propertySource != packedSource)
        break;
      uint16_t selector = read16(property + 4);
      if (selector == 9 || selector == 15 || selector == 16 ||
          (primitive ? selector == 33 : selector == 13 || selector == 14))
        return false;
      ++fixedPropertyIndex;
    }
    if (primitive)
      primitiveTypes.emplace(packedSource, read16(definition + 2));
    boundDefinitions[definitionIndex] = true;
  }
  if (database.definitionCount != 0 &&
      std::find(boundDefinitions.begin(), boundDefinitions.end(), false) !=
          boundDefinitions.end())
    return false;
  if (nextDefinitionMemberEndpoint != database.definitionMemberEndpointCount)
    return false;
  return true;
}

bool DatabaseValidator::checkMemberInstances() {
  uint32_t nextMemberInstanceTarget = 0;
  uint32_t previousBinding = 0;
  uint32_t previousMemberAndFlags = 0;
  uint16_t previousInstanceSelector = 0;
  uint16_t previousInstanceMode = 0;
  std::unordered_set<uint32_t> memberInstanceTargets;
  for (uint32_t index = 0;
       index != database.definitionMemberInstanceRelationCount; ++index) {
    const uint8_t *relation =
        database.data + database.definitionMemberInstanceRelations +
        uint64_t{index} * kDefinitionMemberInstanceRelationSize;
    uint32_t bindingIndex = read32(relation);
    uint32_t memberAndFlags = read32(relation + 4);
    uint16_t selector = read16(relation + 8);
    uint16_t modeAndFlags = read16(relation + 10);
    uint32_t firstTarget = read32(relation + 12);
    uint32_t targetCount = read32(relation + 16);
    bool ordered = index == 0 || previousBinding < bindingIndex ||
                   (previousBinding == bindingIndex &&
                    (previousMemberAndFlags < memberAndFlags ||
                     (previousMemberAndFlags == memberAndFlags &&
                      (previousInstanceSelector < selector ||
                       (previousInstanceSelector == selector &&
                        previousInstanceMode < modeAndFlags)))));
    if (!ordered || bindingIndex >= database.definitionBindingCount ||
        (memberAndFlags & kVirtualRefObjectFlag) == 0 ||
        (memberAndFlags & ~(kVirtualRefObjectFlag - 1)) !=
            kVirtualRefObjectFlag ||
        modeAndFlags > 1 || firstTarget != nextMemberInstanceTarget ||
        targetCount == 0 ||
        firstTarget > database.definitionMemberInstanceRelationTargetCount ||
        targetCount >
            database.definitionMemberInstanceRelationTargetCount - firstTarget)
      return false;
    uint32_t memberIndex = memberAndFlags & ~kVirtualRefObjectFlag;
    const uint8_t *binding = database.data + database.definitionBindings +
                             uint64_t{bindingIndex} * kDefinitionBindingSize;
    uint32_t packedSource = read32(binding);
    uint32_t sourceScopeIndex =
        talos::reflection::unpackTableIndex(packedSource);
    if (talos::reflection::unpackTableIndexKind(packedSource) !=
            talos::reflection::TableKind::Scope ||
        sourceScopeIndex >= database.scopeCount)
      return false;
    uint64_t sourceScopeOffset =
        database.scopes + uint64_t{sourceScopeIndex} * kScopeSize;
    uint32_t definitionIndex = read32(binding + 4);
    if (definitionIndex >= database.definitionCount)
      return false;
    const uint8_t *definition = database.data + database.definitions +
                                uint64_t{definitionIndex} * kDefinitionSize;
    uint32_t firstMember = read32(definition + 16);
    uint32_t memberCount = read32(definition + 20);
    if (memberIndex < firstMember || memberIndex - firstMember >= memberCount)
      return false;
    uint32_t endpointIndex = read32(binding + 12) +
                             definitionEndpointCount(database, definition,
                                                     memberIndex - firstMember);
    if (endpointIndex >= database.definitionMemberEndpointCount)
      return false;
    // The endpoint may be absent (UINT32_MAX): a ref obj for an element or a
    // member of an aggregate has no actual object to name.
    const uint8_t *member = database.data + database.definitionMembers +
                            uint64_t{memberIndex} * kDefinitionMemberSize;
    const auto *edge = talos::reflection::findVPITraversal(
        static_cast<uint32_t>(talos::reflection::VPIObjectKind::RefObj),
        selector,
        modeAndFlags == 0 ? talos::reflection::VPITraversalMode::Handle
                          : talos::reflection::VPITraversalMode::Iterate);
    if (read16(member + 16) !=
            static_cast<uint16_t>(talos::reflection::VPIObjectKind::IODecl) ||
        read16(member + 18) != kVPIIODirectionRef || !edge ||
        edge->automaticRelation != talos::reflection::VPIAutomaticRelation::
                                       DefinitionMemberInstanceRelation)
      return false;
    memberInstanceTargets.clear();
    memberInstanceTargets.reserve(targetCount);
    for (uint32_t ordinal = 0; ordinal != targetCount; ++ordinal) {
      const uint8_t *target = database.data +
                              database.definitionMemberInstanceRelationTargets +
                              uint64_t{firstTarget + ordinal} *
                                  kDefinitionMemberInstanceRelationTargetSize;
      uint32_t packedTarget = read32(target);
      uint64_t targetOffset = 0;
      if (talos::reflection::unpackTableIndexKind(packedTarget) !=
              talos::reflection::TableKind::Object ||
          !packedObjectReferenceOffset(database, packedTarget, targetOffset))
        return false;
      const uint8_t *object = database.data + targetOffset;
      if (recordKind(object) != TALOS_RT_DESIGN_RECORD_PORT ||
          recordVPIKind(object) !=
              static_cast<uint32_t>(talos::reflection::VPIObjectKind::Port) ||
          !talos::reflection::vpiObjectSetContains(edge->targets,
                                                   recordVPIKind(object)))
        return false;
      uint64_t targetScopeOffset = read64(object + 16);
      if (selector ==
          static_cast<uint16_t>(talos::reflection::VPIObjectKind::Port)) {
        if (targetScopeOffset != sourceScopeOffset)
          return false;
      } else if (selector ==
                 static_cast<uint16_t>(
                     talos::reflection::VPIRelationKind::PortInstRel)) {
        if (targetScopeOffset == sourceScopeOffset)
          return false;
        bool descendant = false;
        uint64_t current = targetScopeOffset;
        for (uint64_t depth = 0; depth != database.scopeCount; ++depth) {
          if (!isScopeOffset(database, current))
            return false;
          current = read64(database.data + current + 16);
          if (current == sourceScopeOffset) {
            descendant = true;
            break;
          }
          if (current == 0)
            break;
        }
        if (!descendant)
          return false;
      }
      if (!memberInstanceTargets.insert(packedTarget).second)
        return false;
    }
    previousBinding = bindingIndex;
    previousMemberAndFlags = memberAndFlags;
    previousInstanceSelector = selector;
    previousInstanceMode = modeAndFlags;
    nextMemberInstanceTarget += targetCount;
  }
  if (nextMemberInstanceTarget !=
      database.definitionMemberInstanceRelationTargetCount)
    return false;
  if (database.definitionMemberInstanceRelationInverseCount !=
      database.definitionMemberInstanceRelationTargetCount)
    return false;
  std::vector<uint8_t> inverseTargets(
      database.definitionMemberInstanceRelationTargetCount, 0);
  uint32_t previousInversePort = 0;
  uint32_t previousInverseTarget = 0;
  for (uint32_t index = 0;
       index != database.definitionMemberInstanceRelationInverseCount;
       ++index) {
    const uint8_t *inverse =
        database.data + database.definitionMemberInstanceRelationInverses +
        uint64_t{index} * kDefinitionMemberInstanceRelationInverseSize;
    uint32_t targetIndex = read32(inverse);
    if (targetIndex >= database.definitionMemberInstanceRelationTargetCount ||
        inverseTargets[targetIndex] != 0)
      return false;
    const uint8_t *target =
        database.data + database.definitionMemberInstanceRelationTargets +
        uint64_t{targetIndex} * kDefinitionMemberInstanceRelationTargetSize;
    uint32_t packedPort = read32(target);
    if (index != 0 && std::tie(packedPort, targetIndex) <=
                          std::tie(previousInversePort, previousInverseTarget))
      return false;
    uint32_t low = 0;
    uint32_t high =
        static_cast<uint32_t>(database.definitionMemberInstanceRelationCount);
    while (low != high) {
      uint32_t middle = low + (high - low) / 2;
      const uint8_t *relation =
          database.data + database.definitionMemberInstanceRelations +
          uint64_t{middle} * kDefinitionMemberInstanceRelationSize;
      uint32_t first = read32(relation + 12);
      uint32_t count = read32(relation + 16);
      if (targetIndex >= first + count)
        low = middle + 1;
      else
        high = middle;
    }
    if (low == database.definitionMemberInstanceRelationCount)
      return false;
    const uint8_t *relation =
        database.data + database.definitionMemberInstanceRelations +
        uint64_t{low} * kDefinitionMemberInstanceRelationSize;
    uint32_t first = read32(relation + 12);
    uint16_t reverseSelector = read16(relation + 8);
    const auto *reverseEdge = talos::reflection::findVPITraversal(
        static_cast<uint32_t>(talos::reflection::VPIObjectKind::RefObj),
        reverseSelector, talos::reflection::VPITraversalMode::Iterate);
    uint32_t forwardSelector = reverseEdge ? reverseEdge->inverseSelector : 0;
    const auto *forwardEdge = talos::reflection::findVPITraversal(
        static_cast<uint32_t>(talos::reflection::VPIObjectKind::Port),
        forwardSelector, talos::reflection::VPITraversalMode::Handle);
    uint64_t connectionKey = (uint64_t{packedPort} << 16) | forwardSelector;
    if (targetIndex < first || forwardSelector == 0 ||
        forwardSelector > UINT16_MAX || !forwardEdge ||
        !talos::reflection::vpiObjectSetContains(
            forwardEdge->targets,
            static_cast<uint32_t>(talos::reflection::VPIObjectKind::RefObj)) ||
        !inverseConnectionKeys.insert(connectionKey).second)
      return false;
    inverseTargets[targetIndex] = 1;
    previousInversePort = packedPort;
    previousInverseTarget = targetIndex;
  }
  return true;
}

bool DatabaseValidator::checkStatementSites() {
  uint64_t previousSiteID = 0;
  for (uint64_t index = 0; index != database.statementSiteCount; ++index) {
    const uint8_t *site =
        database.data + database.statementSites + index * kStatementSiteSize;
    uint64_t id = read64(site);
    uint32_t statementIndex = read32(site + 8);
    uint16_t phase = read16(site + 12);
    if (id == 0 || (index != 0 && id <= previousSiteID) ||
        statementIndex >= database.statementCount || read16(site + 14) != 0)
      return false;
    previousSiteID = id;
    const uint8_t *statement = database.data + database.statements +
                               uint64_t{statementIndex} * kStatementSize;
    uint16_t kind = read16(statement + 36);
    auto callbackPhase =
        static_cast<talos::reflection::VPIStatementCallbackPhase>(phase);
    if (!talos::reflection::isVPIStatementCallbackPhase(kind, callbackPhase) ||
        phase >= 8 || (siteMasks[statementIndex] & (uint8_t{1} << phase)) != 0)
      return false;
    siteMasks[statementIndex] |= uint8_t{1} << phase;
  }
  for (uint32_t index = 0; index != database.statementCount; ++index) {
    const uint8_t *statement =
        database.data + database.statements + uint64_t{index} * kStatementSize;
    const auto *callback =
        talos::reflection::findVPIStatementCallback(read16(statement + 36));
    uint8_t expectedMask = callback ? callback->phaseMask : 0;
    if (siteMasks[index] != expectedMask)
      return false;
  }
  return true;
}
