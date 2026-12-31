//===- FrontendSymbols.cpp - Importer symbols, locations and types --------===//
//
// The importer's type identities, source locations and ranges, array query
// dimensions, typedef layers, stable type and specialization keys, declared
// selections, and symbol paths and references.
//
//===----------------------------------------------------------------------===//

#include "SlangASTImporter.h"

#include "llvm/ADT/Hashing.h"

using namespace mlir;

namespace talos::frontend {

int64_t SlangASTImporter::matchingTypeIdentity(const slang::ast::Type &type) {
  if (auto found = matchingTypeIdentities.find(&type);
      found != matchingTypeIdentities.end())
    return found->second;
  const slang::ast::Type &canonical = type.getCanonicalType();
  // Matching recurses on array elements (6.22.1 f). The sign of a
  // typedef element need not be the sign of its enclosing packed array.
  const auto *element = &canonical;
  while (element->isPackedArray())
    element = &element->getArrayElementType()->getCanonicalType();
  // getFixedRange gives a predefined integer its implicit [width-1:0]
  // bounds, so it shares a key with its matching vector (6.22.1 e).
  auto kind = canonical.isSimpleBitVector()
                  ? slang::ast::SymbolKind::PackedArrayType
                  : canonical.kind;
  slang::ConstantRange range;
  if (canonical.hasFixedRange())
    range = canonical.getFixedRange();
  const std::pair<uint64_t, uint64_t> bucketKey(
      llvm::hash_combine(kind, canonical.getBitWidth(), element->isSigned(),
                         canonical.isFourState()),
      llvm::hash_combine(range.left, range.right));
  auto &bucket = matchingTypeBuckets[bucketKey];
  for (int64_t identity : bucket)
    if (type.isMatching(*matchingTypeRepresentatives[identity])) {
      matchingTypeIdentities.try_emplace(&type, identity);
      return identity;
    }
  matchingTypeRepresentatives.push_back(&type);
  int64_t identity =
      static_cast<int64_t>(matchingTypeRepresentatives.size()) - 1;
  bucket.push_back(identity);
  matchingTypeIdentities.try_emplace(&type, identity);
  return identity;
}

bool SlangASTImporter::isCompilerOwned(slang::SourceLocation location) const {
  if (!location.valid())
    return false;
  return llvm::is_contained(
      compilerBuffers, sourceManager.getFullyExpandedLoc(location).buffer());
}

size_t SlangASTImporter::getColumnNumber(slang::SourceLocation location) const {
  if (!location.valid())
    return 0;
  slang::BufferID buffer = location.buffer();
  if (!buffer)
    return 0;
  auto [it, inserted] = bufferLineIndices.try_emplace(buffer.getId());
  LineIndex &index = it->second;
  if (inserted) {
    std::string_view text = sourceManager.getSourceText(buffer);
    if (!text.empty()) {
      index.starts.push_back(0);
      for (size_t pos = 0, size = text.size(); pos != size; ++pos)
        if (text[pos] == '\n' || text[pos] == '\r')
          index.starts.push_back(pos + 1);
    }
  }
  if (index.starts.empty())
    return sourceManager.getColumnNumber(location);
  const size_t offset = location.offset();
  size_t line = index.cached;
  if (!(index.starts[line] <= offset &&
        (line + 1 == index.starts.size() || offset < index.starts[line + 1]))) {
    auto upper =
        std::upper_bound(index.starts.begin(), index.starts.end(), offset);
    line = upper == index.starts.begin()
               ? 0
               : static_cast<size_t>(upper - index.starts.begin() - 1);
    index.cached = line;
  }
  return offset - index.starts[line] + 1;
}

Location SlangASTImporter::fileLocation(slang::SourceLocation location) const {
  if (!location.valid())
    return UnknownLoc::get(builder.getContext());
  slang::SourceLocation fileLoc = sourceManager.getFullyExpandedLoc(location);
  if (!sourceManager.isFileLoc(fileLoc))
    fileLoc = sourceManager.getFullyOriginalLoc(location);
  if (!fileLoc.valid() || !sourceManager.isFileLoc(fileLoc) ||
      isCompilerOwned(fileLoc))
    return UnknownLoc::get(builder.getContext());
  return FileLineColLoc::get(
      builder.getContext(), sourceManager.getFileName(fileLoc),
      sourceManager.getLineNumber(fileLoc), getColumnNumber(fileLoc));
}

Location
SlangASTImporter::sourceLocation(slang::SourceLocation location) const {
  Location expanded = fileLocation(location);
  if (!location.valid() || !sourceManager.isMacroLoc(location))
    return expanded;
  Location original = fileLocation(sourceManager.getFullyOriginalLoc(location));
  return CallSiteLoc::get(original, expanded);
}

std::optional<TypeAttr>
SlangASTImporter::sourceRangeAttr(slang::SourceRange range,
                                  bool useOriginalLocations) {
  slang::SourceLocation start = range.start();
  slang::SourceLocation end = range.end();
  if (useOriginalLocations) {
    start = sourceManager.getFullyOriginalLoc(start);
    end = sourceManager.getFullyOriginalLoc(end);
  } else {
    start = sourceManager.getFullyExpandedLoc(start);
    end = sourceManager.getFullyExpandedLoc(end);
  }
  if (!start.valid() || !end.valid() || !sourceManager.isFileLoc(start) ||
      !sourceManager.isFileLoc(end) || isCompilerOwned(start) ||
      isCompilerOwned(end))
    return std::nullopt;

  auto type = slangir::SourceRangeType::get(
      builder.getContext(),
      builder.getStringAttr(sourceManager.getFileName(start)),
      static_cast<uint32_t>(sourceManager.getLineNumber(start)),
      static_cast<uint32_t>(getColumnNumber(start)),
      builder.getStringAttr(sourceManager.getFileName(end)),
      static_cast<uint32_t>(sourceManager.getLineNumber(end)),
      static_cast<uint32_t>(getColumnNumber(end)),
      builder.getStringAttr(sourceManager.isMacroLoc(range.start())
                                ? sourceManager.getMacroName(range.start())
                                : std::string_view{}));
  return TypeAttr::get(type);
}

ArrayAttr
SlangASTImporter::macroExpansionStack(slang::SourceLocation location) {
  SmallVector<Attribute> frames;
  while (location.valid() && sourceManager.isMacroLoc(location)) {
    NamedAttrList frame;
    std::string_view name = sourceManager.getMacroName(location);
    if (!name.empty())
      frame.set("name", builder.getStringAttr(name));

    slang::SourceLocation original = sourceManager.getOriginalLoc(location);
    if (std::optional<TypeAttr> definition =
            sourceRangeAttr(slang::SourceRange(original, original),
                            /*useOriginalLocations=*/true))
      frame.set("definition", *definition);

    slang::SourceRange expansion = sourceManager.getExpansionRange(location);
    if (std::optional<TypeAttr> invocation = sourceRangeAttr(expansion))
      frame.set("invocation", *invocation);

    frames.push_back(DictionaryAttr::get(builder.getContext(), frame));
    location = sourceManager.getExpansionLoc(location);
  }
  return builder.getArrayAttr(frames);
}

bool SlangASTImporter::collectArrayQueryDimensions(
    const slang::ast::Type &type, ArrayQueryDimensionInventory &inventory,
    llvm::SmallPtrSetImpl<const slang::ast::Type *> &activeAliases) {
  using SK = slang::ast::SymbolKind;
  if (type.kind == SK::TypeAlias) {
    inventory.sawAlias = true;
    if (!activeAliases.insert(&type).second)
      return false;
    const auto &alias = type.as<slang::ast::TypeAliasType>();
    bool complete = collectArrayQueryDimensions(alias.targetType.getType(),
                                                inventory, activeAliases);
    activeAliases.erase(&type);
    return complete;
  }

  // IEEE 1800-2023 7.4.4, 20.7: the dimensions of a declaration vary less
  // rapidly than those of the type that it names, so they come first.
  SmallVector<ArrayQueryDimension, 4> localUnpacked;
  const slang::ast::Type *element = &type;
  while (true) {
    switch (element->kind) {
    case SK::FixedSizeUnpackedArrayType: {
      const auto &array = element->as<slang::ast::FixedSizeUnpackedArrayType>();
      localUnpacked.push_back(
          {"fixed", true, array.range.left, array.range.right});
      element = &array.elementType;
      continue;
    }
    case SK::DynamicArrayType: {
      const auto &array = element->as<slang::ast::DynamicArrayType>();
      localUnpacked.push_back({"dynamic", true});
      element = &array.elementType;
      continue;
    }
    case SK::AssociativeArrayType: {
      const auto &array = element->as<slang::ast::AssociativeArrayType>();
      if (!array.indexType)
        return false;
      localUnpacked.push_back({"associative", true, 0, 0, array.indexType});
      element = &array.elementType;
      continue;
    }
    case SK::QueueType: {
      const auto &array = element->as<slang::ast::QueueType>();
      localUnpacked.push_back({"queue", true});
      element = &array.elementType;
      continue;
    }
    case SK::DPIOpenArrayType: {
      const auto &array = element->as<slang::ast::DPIOpenArrayType>();
      if (array.isPacked)
        break;
      localUnpacked.push_back({"open", true});
      element = &array.elementType;
      continue;
    }
    default:
      break;
    }
    break;
  }
  if (!localUnpacked.empty()) {
    inventory.unpacked.append(localUnpacked);
    return collectArrayQueryDimensions(*element, inventory, activeAliases);
  }

  SmallVector<ArrayQueryDimension, 2> localPacked;
  element = &type;
  while (element->kind == SK::PackedArrayType ||
         (element->kind == SK::DPIOpenArrayType &&
          element->as<slang::ast::DPIOpenArrayType>().isPacked)) {
    if (element->kind == SK::PackedArrayType) {
      const auto &array = element->as<slang::ast::PackedArrayType>();
      localPacked.push_back(
          {"fixed", false, array.range.left, array.range.right});
      element = &array.elementType;
    } else {
      const auto &array = element->as<slang::ast::DPIOpenArrayType>();
      localPacked.push_back({"open", false});
      element = &array.elementType;
    }
  }
  if (!localPacked.empty()) {
    inventory.packed.append(localPacked);
    return collectArrayQueryDimensions(*element, inventory, activeAliases);
  }

  if (type.kind == SK::StringType) {
    inventory.packed.push_back({"string", false});
    return true;
  }
  if (type.kind == SK::EnumType) {
    uint64_t width = type.getBitWidth();
    if (width)
      inventory.packed.push_back(
          {"fixed", false, static_cast<int64_t>(width - 1), 0});
    return true;
  }
  if (type.kind == SK::PredefinedIntegerType) {
    slang::ConstantRange range = type.getFixedRange();
    inventory.packed.push_back({"fixed", false, range.left, range.right});
    return true;
  }
  if (type.kind == SK::PackedStructType || type.kind == SK::PackedUnionType) {
    uint64_t width = type.getBitWidth();
    if (width)
      inventory.packed.push_back(
          {"fixed", false, static_cast<int64_t>(width - 1), 0});
    return true;
  }
  // A scalar bit / logic / reg and every nonarray unpacked type contribute
  // no query dimension. Any alias layers above them have still been fully
  // inventoried.
  return !type.isArray();
}

ArrayAttr
SlangASTImporter::getArrayQueryDimensions(const slang::ast::Type &type) {
  if (auto found = arrayQueryDimensionCache.find(&type);
      found != arrayQueryDimensionCache.end())
    return found->second;

  ArrayQueryDimensionInventory inventory;
  llvm::SmallPtrSet<const slang::ast::Type *, 4> activeAliases;
  if (!collectArrayQueryDimensions(type, inventory, activeAliases) ||
      !inventory.sawAlias) {
    arrayQueryDimensionCache.try_emplace(&type, ArrayAttr{});
    return {};
  }

  SmallVector<Attribute> dimensions;
  dimensions.reserve(inventory.unpacked.size() + inventory.packed.size());
  auto append = [&](const ArrayQueryDimension &dimension) {
    NamedAttrList descriptor;
    descriptor.set("kind", builder.getStringAttr(dimension.kind));
    descriptor.set("unpacked", builder.getBoolAttr(dimension.unpacked));
    if (dimension.kind == "fixed") {
      descriptor.set("left", builder.getI64IntegerAttr(dimension.left));
      descriptor.set("right", builder.getI64IntegerAttr(dimension.right));
    }
    if (dimension.indexType)
      descriptor.set("index_type", TypeAttr::get(typeConverter.convert(
                                       *dimension.indexType)));
    dimensions.push_back(builder.getDictionaryAttr(descriptor));
  };
  llvm::for_each(inventory.unpacked, append);
  llvm::for_each(inventory.packed, append);
  ArrayAttr result = builder.getArrayAttr(dimensions);
  arrayQueryDimensionCache.try_emplace(&type, result);
  return result;
}

ArrayAttr SlangASTImporter::getVPITypedefLayers(const slang::ast::Type &root) {
  if (auto found = vpiTypedefLayerCache.find(&root);
      found != vpiTypedefLayerCache.end())
    return found->second;

  SmallVector<Attribute> layers;
  SmallVector<int64_t, 8> path;
  llvm::SmallPtrSet<const slang::ast::Type *, 8> active;
  std::function<bool(const slang::ast::Type &)> collect =
      [&](const slang::ast::Type &type) -> bool {
    using SK = slang::ast::SymbolKind;
    if (!active.insert(&type).second)
      return false;
    SmallVector<Attribute, 2> aliases;
    const slang::ast::Type *current = &type;
    while (current->kind == SK::TypeAlias) {
      const auto &alias = current->as<slang::ast::TypeAliasType>();
      // Slang also uses TypeAliasType for a type parameter's effective
      // type. Only a declared typedef contributes a vpiTypedefAlias link
      // (IEEE 1800-2023 37.25, 37.28).
      const auto *scope = alias.getParentScope();
      const auto *syntax = alias.getSyntax();
      const auto *symbol =
          scope &&
                  (!syntax || syntax->kind !=
                                  slang::syntax::SyntaxKind::TypedefDeclaration)
              ? scope->find(alias.name)
              : nullptr;
      if (!symbol || symbol->kind != SK::TypeParameter ||
          &symbol->as<slang::ast::TypeParameterSymbol>().getTypeAlias() !=
              &alias)
        aliases.push_back(getSemanticSymbolReference(alias));
      current = &alias.targetType.getType();
      if (!active.insert(current).second) {
        active.erase(&type);
        return false;
      }
    }
    if (!aliases.empty()) {
      NamedAttrList descriptor;
      descriptor.set("path", builder.getDenseI64ArrayAttr(path));
      descriptor.set("aliases", builder.getArrayAttr(aliases));
      layers.push_back(builder.getDictionaryAttr(descriptor));
    }

    auto descend = [&](int64_t child, const slang::ast::Type &nested) {
      path.push_back(child);
      bool complete = collect(nested);
      path.pop_back();
      return complete;
    };
    bool complete = true;
    switch (current->kind) {
    case SK::EnumType:
      complete = descend(0, current->as<slang::ast::EnumType>().baseType);
      break;
    case SK::PackedArrayType:
      complete =
          descend(0, current->as<slang::ast::PackedArrayType>().elementType);
      break;
    case SK::FixedSizeUnpackedArrayType:
      complete = descend(
          0, current->as<slang::ast::FixedSizeUnpackedArrayType>().elementType);
      break;
    case SK::DynamicArrayType:
      complete =
          descend(0, current->as<slang::ast::DynamicArrayType>().elementType);
      break;
    case SK::DPIOpenArrayType:
      complete =
          descend(0, current->as<slang::ast::DPIOpenArrayType>().elementType);
      break;
    case SK::QueueType:
      complete = descend(0, current->as<slang::ast::QueueType>().elementType);
      break;
    case SK::AssociativeArrayType: {
      const auto &array = current->as<slang::ast::AssociativeArrayType>();
      if (array.indexType)
        complete = descend(0, *array.indexType);
      if (complete)
        complete = descend(1, array.elementType);
      break;
    }
    case SK::PackedStructType:
    case SK::UnpackedStructType:
    case SK::PackedUnionType:
    case SK::UnpackedUnionType: {
      const slang::ast::Scope *scope = nullptr;
      if (current->kind == SK::PackedStructType)
        scope = &current->as<slang::ast::PackedStructType>();
      else if (current->kind == SK::UnpackedStructType)
        scope = &current->as<slang::ast::UnpackedStructType>();
      else if (current->kind == SK::PackedUnionType)
        scope = &current->as<slang::ast::PackedUnionType>();
      else
        scope = &current->as<slang::ast::UnpackedUnionType>();
      for (const slang::ast::FieldSymbol &field :
           scope->membersOfType<slang::ast::FieldSymbol>()) {
        if (!descend(field.fieldIndex, field.getType())) {
          complete = false;
          break;
        }
      }
      break;
    }
    default:
      break;
    }
    // The alias walk inserts every node it crosses; remove the whole chain
    // before returning so a legal repeated type in a sibling field is not
    // mistaken for recursion.
    current = &type;
    active.erase(current);
    while (current->kind == SK::TypeAlias) {
      current = &current->as<slang::ast::TypeAliasType>().targetType.getType();
      active.erase(current);
    }
    return complete;
  };
  if (!collect(root) || layers.empty()) {
    vpiTypedefLayerCache.try_emplace(&root, ArrayAttr{});
    return {};
  }
  ArrayAttr result = builder.getArrayAttr(layers);
  vpiTypedefLayerCache.try_emplace(&root, result);
  return result;
}

void SlangASTImporter::appendDeclaredSelections(const slang::ast::Type &source,
                                                NamedAttrList &attrs) {
  if (!enableUPF || !source.isIntegral() || source.getBitWidth() > 4096)
    return;
  if (auto found = declaredSelectionsCache.find(&source);
      found != declaredSelectionsCache.end()) {
    attrs.set("declared_selection_types", found->second.first);
    attrs.set("declared_selection_signedness", found->second.second);
    return;
  }
  // IEEE 1801-2018 5.4 evaluates HDL selections with the HDL's types.
  // Canonical storage types erase typedef boundaries that affect both row
  // signedness and the bounds of subsequent packed selections. Freeze each
  // legal element-selection stage while Slang's declared types still exist.
  SmallVector<Attribute> types;
  SmallVector<bool> signs;
  slang::ast::TypeProvider provider(selectionTypeAllocator);
  const slang::ast::Type *current = &source;
  bool sign = isWholeTypeSigned(source);
  for (unsigned depth = 0; depth <= 256; ++depth) {
    types.push_back(TypeAttr::get(typeConverter.convert(*current)));
    signs.push_back(sign);
    const auto &type = unwrapTypeAliases(*current);
    if (type.kind == slang::ast::SymbolKind::PackedArrayType) {
      const auto &element = type.as<slang::ast::PackedArrayType>().elementType;
      bool named = element.kind == slang::ast::SymbolKind::TypeAlias;
      current = !named && isWholeTypeSigned(type)
                    ? &element.makeUnsigned(provider)
                    : &element;
      sign = named && isWholeTypeSigned(element);
    } else if (type.isIntegral() && !type.isScalar()) {
      current = type.isFourState() ? &compilation.getLogicType()
                                   : &compilation.getBitType();
      sign = false;
    } else {
      break;
    }
  }
  auto typeArray = builder.getArrayAttr(types);
  auto signArray = builder.getDenseBoolArrayAttr(signs);
  declaredSelectionsCache.try_emplace(&source, typeArray, signArray);
  attrs.set("declared_selection_types", typeArray);
  attrs.set("declared_selection_signedness", signArray);
}

void SlangASTImporter::appendStableTypeIdentity(
    llvm::raw_ostream &stream, const slang::ast::Type &type,
    llvm::SmallPtrSetImpl<const slang::ast::Type *> &active) {
  const slang::ast::Type &canonical = type.getCanonicalType();
  std::string path = canonical.getHierarchicalPath();
  std::string spelling = canonical.toString();
  stream << static_cast<uint32_t>(canonical.kind) << ':' << path.size() << ':'
         << path << ':' << spelling.size() << ':' << spelling;
  if (const auto *scope = canonical.getParentScope())
    if (uint32_t unit =
            compilationUnitOrdinals.lookup(scope->getCompilationUnit()))
      stream << "[unit:" << unit << ']';
  if (!active.insert(&canonical).second)
    return;
  if (const auto *scope = canonical.getParentScope())
    if (const auto *owner = scope->asSymbol().as_if<slang::ast::ClassType>()) {
      stream << "[enclosing-class:";
      appendStableTypeIdentity(stream, *owner, active);
      stream << ']';
    }
  if (const slang::ast::Type *element = canonical.getArrayElementType()) {
    stream << "[element:";
    appendStableTypeIdentity(stream, *element, active);
    stream << ']';
  }
  if (const slang::ast::Type *index = canonical.getAssociativeIndexType()) {
    stream << "[index:";
    appendStableTypeIdentity(stream, *index, active);
    stream << ']';
  }
  if (canonical.kind == slang::ast::SymbolKind::ClassType) {
    const auto &classType = canonical.as<slang::ast::ClassType>();
    for (const slang::ast::Symbol *parameter : classType.genericParameters) {
      stream << "[parameter:" << static_cast<uint32_t>(parameter->kind) << ':';
      if (parameter->kind == slang::ast::SymbolKind::Parameter) {
        const auto &value = parameter->as<slang::ast::ParameterSymbol>();
        std::string valueString = value.getValue().toString(
            std::numeric_limits<slang::bitwidth_t>::max(), true, true);
        stream << valueString.size() << ':' << valueString;
      } else if (parameter->kind == slang::ast::SymbolKind::TypeParameter) {
        const auto &typeParameter =
            parameter->as<slang::ast::TypeParameterSymbol>();
        appendStableTypeIdentity(stream, typeParameter.targetType.getType(),
                                 active);
      }
      stream << ']';
    }
  }
  active.erase(&canonical);
}

std::string SlangASTImporter::getStableSpecializationKey(
    const slang::ast::ClassType &specialization) {
  std::string key;
  llvm::raw_string_ostream stream(key);
  if (specialization.genericClass)
    stream << specialization.genericClass->getHierarchicalPath();
  llvm::SmallPtrSet<const slang::ast::Type *, 8> active;
  for (const slang::ast::Symbol *parameter : specialization.genericParameters) {
    stream << '\0' << static_cast<uint32_t>(parameter->kind) << ':';
    if (parameter->kind == slang::ast::SymbolKind::Parameter) {
      const auto &value = parameter->as<slang::ast::ParameterSymbol>();
      std::string valueString = value.getValue().toString(
          std::numeric_limits<slang::bitwidth_t>::max(), true, true);
      stream << valueString.size() << ':' << valueString;
    } else if (parameter->kind == slang::ast::SymbolKind::TypeParameter) {
      const auto &typeParameter =
          parameter->as<slang::ast::TypeParameterSymbol>();
      appendStableTypeIdentity(stream, typeParameter.targetType.getType(),
                               active);
    }
  }
  return key;
}

ArrayRef<const slang::ast::ClassType *>
SlangASTImporter::orderedSpecializations(
    const slang::ast::GenericClassDefSymbol &generic) {
  auto [entry, inserted] = classSpecializations.try_emplace(&generic);
  if (inserted) {
    // Slang's specialization map has no iteration order. Sorting by
    // exact argument identity also disambiguates nominal arguments that
    // have identical display names in separate compilation units.
    SmallVector<std::pair<std::string, const slang::ast::ClassType *>> keyed;
    llvm::StringMap<unsigned> displayCounts;
    for (const auto &type : generic.specializations()) {
      const auto &specialization = type.as<slang::ast::ClassType>();
      keyed.emplace_back(getStableSpecializationKey(specialization),
                         &specialization);
      ++displayCounts[specialization.getHierarchicalPath()];
    }
    llvm::sort(keyed, [](const auto &lhs, const auto &rhs) {
      return lhs.first < rhs.first;
    });
    entry->second.reserve(keyed.size());
    for (auto [index, alternative] : llvm::enumerate(keyed)) {
      const auto *specialization = alternative.second;
      entry->second.push_back(specialization);
      if (displayCounts.lookup(specialization->getHierarchicalPath()) > 1)
        specializationOrdinals[specialization] = index + 1;
    }
  }
  return entry->second;
}

const slang::ast::Scope *
SlangASTImporter::declarationScope(const slang::ast::Symbol &symbol) {
  const auto *parent = symbol.getParentScope();
  if (parent &&
      parent->asSymbol().kind == slang::ast::SymbolKind::AnonymousProgram)
    return parent->asSymbol().getParentScope();
  return parent;
}

std::string
SlangASTImporter::qualifyClassAndProgramPath(const slang::ast::Symbol &symbol,
                                             std::string &path) {
  using slang::ast::SymbolKind;
  std::string discriminator;
  llvm::raw_string_ostream stream(discriminator);
  for (const auto *current = &symbol; current;) {
    const auto *parent = current->getParentScope();
    if (current->kind == SymbolKind::ClassType) {
      const auto &type = current->as<slang::ast::ClassType>();
      if (type.genericClass) {
        (void)orderedSpecializations(*type.genericClass);
        if (uint32_t ordinal = specializationOrdinals.lookup(&type))
          stream << 's' << ordinal;
      }
    }
    if ((current->kind == SymbolKind::ClassType ||
         current->kind == SymbolKind::GenericClassDef) &&
        ambiguousUnitClassNames.contains(current->name)) {
      const auto *declaring = declarationScope(*current);
      if (declaring)
        if (const auto *unit = declaring->asSymbol()
                                   .as_if<slang::ast::CompilationUnitSymbol>())
          stream << 'u' << compilationUnitOrdinals.lookup(unit);
    }
    if (!parent)
      break;
    // IEEE 1800-2023 24.6. An unnamed program shares the enclosing
    // namespace, including its separator in the authored path.
    if (current != &symbol && current->kind == SymbolKind::AnonymousProgram) {
      if (parent->asSymbol().kind == SymbolKind::CompilationUnit &&
          StringRef(path).starts_with(".")) {
        path.erase(0, 1);
      } else if (parent->asSymbol().kind == SymbolKind::Package) {
        std::string enclosing = parent->asSymbol().getHierarchicalPath();
        StringRef suffix(path);
        if (suffix.consume_front(enclosing) && suffix.starts_with("."))
          path.replace(enclosing.size(), 1, "::");
      }
    }
    current = &parent->asSymbol();
  }
  if (discriminator.empty())
    return {};
  return (privateClassPathPrefix + Twine(discriminator) + ".").str();
}

std::string
SlangASTImporter::getInterfaceMemberPath(const slang::ast::Symbol &symbol) {
  using slang::ast::SymbolKind;
  // A port of a modport without an expression is the item that it names.
  if (const auto *port = symbol.as_if<slang::ast::ModportPortSymbol>();
      port && port->internalSymbol && !port->explicitConnection)
    return getInterfaceMemberPath(*port->internalSymbol);
  const slang::ast::Scope *scope = symbol.getParentScope();
  SymbolKind kind = scope ? scope->asSymbol().kind : SymbolKind::Unknown;
  // The names from the interface to the member, each spelled as IEEE 1800-2023
  // 5.6.1 has it: the static variable b of a subroutine or named block f, the
  // member b and the member \f.b differ (23.6, 25.9).
  if (kind == SymbolKind::InstanceBody || kind == SymbolKind::GenerateBlock ||
      kind == SymbolKind::Subroutine || kind == SymbolKind::StatementBlock)
    if (const slang::ast::InstanceBodySymbol *body =
            scope->getContainingInstance()) {
      std::string path = getSymbolPaths(symbol).authored;
      StringRef member = path;
      if (member.consume_front(getSymbolPaths(*body).authored) &&
          member.consume_front("."))
        return member.str();
    }
  return std::string(symbol.name);
}

std::string SlangASTImporter::getSymbolPath(const slang::ast::Symbol &symbol) {
  return getSymbolPaths(symbol).compiler;
}

SlangASTImporter::SymbolPath
SlangASTImporter::getSymbolPaths(const slang::ast::Symbol &symbol) {
  if (auto found = resolvedSymbolPaths.find(&symbol);
      found != resolvedSymbolPaths.end())
    return found->second;

  if (std::string authored = symbol.getHierarchicalPath(); !authored.empty()) {
    std::string path = qualifyClassAndProgramPath(symbol, authored);
    path += authored;
    // Slang's display paths can omit lexical block and compilation-unit
    // identity. Bind references to an exact symbol and disambiguate the
    // corresponding compiler paths when two declarations share a spelling.
    auto isInCompilationUnit = [](const slang::ast::Symbol &declaration) {
      const auto *scope = declarationScope(declaration);
      return scope &&
             scope->asSymbol().kind == slang::ast::SymbolKind::CompilationUnit;
    };
    bool needsExactPath = symbol.kind == slang::ast::SymbolKind::Variable ||
                          ((symbol.kind == slang::ast::SymbolKind::Subroutine ||
                            symbol.kind == slang::ast::SymbolKind::Net) &&
                           isInCompilationUnit(symbol));
    if (symbol.kind == slang::ast::SymbolKind::FormalArgument)
      if (const auto *scope = symbol.getParentScope())
        needsExactPath =
            scope->asSymbol().kind == slang::ast::SymbolKind::Subroutine &&
            isInCompilationUnit(scope->asSymbol());
    if (symbol.kind == slang::ast::SymbolKind::Iterator) {
      // IEEE 1800-2023 7.12, 23.6: an iterator hides a member of its scope
      // with the same name, but a hierarchical name still denotes the member.
      const slang::ast::Scope *named = symbol.getParentScope();
      while (named &&
             named->asSymbol().kind == slang::ast::SymbolKind::StatementBlock &&
             named->asSymbol().name.empty())
        named = named->asSymbol().getParentScope();
      const slang::ast::Symbol *member =
          named ? named->find(symbol.name) : nullptr;
      if (member && member != &symbol)
        path +=
            (privateShadowPathComponent + Twine(nextShadowedSymbolId++)).str();
    }
    if (needsExactPath) {
      // IEEE 1800-2023 9.3.4: the items of an unnamed block cannot be
      // referenced hierarchically, and the display path omits the block.
      // Such an item never takes the path of a member of the nearest
      // named scope, whichever declaration is visited first.
      const slang::ast::Scope *named = symbol.getParentScope();
      while (named &&
             named->asSymbol().kind == slang::ast::SymbolKind::StatementBlock &&
             named->asSymbol().name.empty())
        named = named->asSymbol().getParentScope();
      bool shadowed = false;
      if (const slang::ast::Symbol *member =
              named && named != symbol.getParentScope()
                  ? named->find(symbol.name)
                  : nullptr;
          member && member != &symbol) {
        shadowed = true;
      } else {
        auto [claimed, inserted] =
            claimedDeclarationPaths.try_emplace(path, &symbol);
        shadowed = !inserted && claimed->second != &symbol;
      }
      if (shadowed)
        path +=
            (privateShadowPathComponent + Twine(nextShadowedSymbolId++)).str();
    }
    return resolvedSymbolPaths
        .try_emplace(&symbol, SymbolPath{std::move(path), std::move(authored)})
        .first->second;
  }

  SymbolPath path;
  if (const auto *parent = symbol.getHierarchicalParent()) {
    const auto &parentSymbol = parent->asSymbol();
    if (&parentSymbol != &symbol)
      path = getSymbolPaths(parentSymbol);
  }
  std::string anonymous = "$anon." + std::to_string(nextAnonymousSymbolId++);
  for (std::string *spelling : {&path.compiler, &path.authored}) {
    if (!spelling->empty())
      *spelling += '.';
    *spelling += anonymous;
  }
  return resolvedSymbolPaths.try_emplace(&symbol, std::move(path))
      .first->second;
}

void SlangASTImporter::setSymbolPath(NamedAttrList &attrs,
                                     const SymbolPath &path,
                                     StringAttr pathName,
                                     StringAttr displayPathName) {
  attrs.set(pathName, builder.getStringAttr(path.compiler));
  if (path.authored != path.compiler)
    attrs.set(displayPathName, builder.getStringAttr(path.authored));
}

void SlangASTImporter::setHierarchicalName(NamedAttrList &attrs,
                                           const SymbolPath &path) {
  setSymbolPath(attrs, path, builder.getStringAttr("hierarchical_name"),
                builder.getStringAttr("display_hierarchical_name"));
}

void SlangASTImporter::addClassSpecializationName(
    NamedAttrList &attrs, const slang::ast::ClassType &type) {
  using namespace slang::ast;
  if (!type.genericClass &&
      type.name.find_first_of(".:") == std::string_view::npos)
    return;
  std::string hierarchy = type.getHierarchicalPath();
  StringRef local(hierarchy);
  if (const Scope *scope = type.getParentScope()) {
    const Symbol &parent = scope->asSymbol();
    if (parent.kind != SymbolKind::CompilationUnit &&
        parent.kind != SymbolKind::Root) {
      if (parent.kind == SymbolKind::AnonymousProgram &&
          local.starts_with(".")) {
        local = local.drop_front();
      } else {
        std::string path = parent.getHierarchicalPath();
        if (!local.consume_front(path) ||
            (!local.consume_front("::") && !local.consume_front(".")))
          return;
      }
    }
  }
  std::string name = local.str();
  if (llvm::any_of(type.genericParameters, [](const Symbol *parameter) {
        const auto *value = parameter->as_if<ParameterSymbol>();
        return value && value->getValue().isString();
      })) {
    TypePrinter original;
    original.appendParameters(type.genericParameters, false);
    std::string parameters = original.toString();
    StringRef className(local);
    if (!className.consume_back(parameters))
      return;
    name = className.str();
    llvm::raw_string_ostream stream(name);
    stream << "#(";
    for (auto [index, parameter] : llvm::enumerate(type.genericParameters)) {
      if (index != 0)
        stream << ',';
      if (const auto *argument = parameter->as_if<TypeParameterSymbol>()) {
        TypePrinter printer;
        printer.append(argument->targetType.getType());
        stream << printer.toString();
        continue;
      }
      const auto &value = parameter->as<ParameterSymbol>().getValue();
      if (!value.isString()) {
        stream << value.toString();
        continue;
      }
      // ConstantValue::toString encloses string values in raw quotes.
      // Preserve the actual string with SystemVerilog literal escapes.
      stream << '"';
      for (unsigned char ch : value.str()) {
        if (ch == '\\' || ch == '"')
          stream << '\\' << char(ch);
        else if (ch < ' ' || ch > '~')
          stream << '\\' << (ch >> 6) << ((ch >> 3) & 7) << (ch & 7);
        else
          stream << char(ch);
      }
      stream << '"';
    }
    stream << ')';
  }
  // The image can derive ordinary local names from the hierarchy. Carry
  // the AST-derived spelling only when a separator would alter the result.
  StringRef full(hierarchy);
  size_t dot = full.rfind('.');
  size_t scope = full.rfind("::");
  size_t start = 0;
  if (scope != StringRef::npos && (dot == StringRef::npos || scope > dot))
    start = scope + 2;
  else if (dot != StringRef::npos)
    start = dot + 1;
  if (full.drop_front(start) != name)
    attrs.set(classVPILocalNameAttr, builder.getStringAttr(name));
}

StringAttr
SlangASTImporter::getInternalSymbolName(const slang::ast::Symbol &symbol) {
  if (auto found = internalSymbolNames.find(&symbol);
      found != internalSymbolNames.end())
    return found->second;

  std::string name = "s" + std::to_string(nextInternalSymbolId++);
  if (!symbol.name.empty()) {
    name += '.';
    name += symbol.name;
  }
  StringAttr attr = builder.getStringAttr(name);
  internalSymbolNames.try_emplace(&symbol, attr);
  return attr;
}

// Slang shares a synthetic instance across uses of one virtual interface
// specialization (IEEE 1800-2023 25.9). Its first use can be in an inactive
// generate arm (directly or nested inside a class or other scope), which
// disappears at elaboration (27.5). Keep the type and its members in a
// surviving scope, both when naming and when importing it.
const slang::ast::Scope *
SlangASTImporter::getImportParent(const slang::ast::Symbol &symbol) {
  const auto *parent = symbol.getHierarchicalParent();
  auto *instance = symbol.as_if<slang::ast::InstanceSymbol>();
  if (auto *body = symbol.as_if<slang::ast::InstanceBodySymbol>())
    instance = body->parentInstance;
  if (!instance || !instance->isInterface() || !parent)
    return parent;
  // Slang's Scope::isUninstantiated() stops at the nearest ClassType,
  // GenerateBlock, or InstanceBody, so a class inside an inactive generate
  // arm reports false even though its enclosing generate arm is erased.
  // Walk all enclosing scopes and lift above the outermost uninstantiated one.
  const slang::ast::Scope *surviving = parent;
  for (const slang::ast::Scope *cursor = parent; cursor;) {
    const slang::ast::Scope *next = cursor->asSymbol().getHierarchicalParent();
    if (cursor->isUninstantiated())
      surviving = next;
    cursor = next == cursor ? nullptr : next;
  }
  // An instance that its scope declares is imported with that scope. The scan
  // is linear in the members, so ask only where the answer matters.
  if (surviving != parent)
    if (const auto *scope = instance->getParentScope())
      for (const auto &member : scope->members())
        if (&member == instance)
          return parent;
  return surviving;
}

SymbolRefAttr
SlangASTImporter::getInternalSymbolReference(const slang::ast::Symbol &symbol) {
  SmallVector<StringAttr, 8> components;
  const slang::ast::Symbol *current = &symbol;
  while (current) {
    components.push_back(getInternalSymbolName(*current));
    const auto *parent = getImportParent(*current);
    if (!parent)
      break;
    const auto &parentSymbol = parent->asSymbol();
    current = &parentSymbol == current ? nullptr : &parentSymbol;
  }
  std::ranges::reverse(components);
  assert(!components.empty());
  SmallVector<FlatSymbolRefAttr, 8> nested;
  for (StringAttr component : ArrayRef(components).drop_front())
    nested.push_back(FlatSymbolRefAttr::get(component));
  return SymbolRefAttr::get(components.front(), nested);
}

SymbolRefAttr
SlangASTImporter::getSemanticSymbolReference(const slang::ast::Symbol &symbol) {
  semanticDependencies.push_back(&symbol);
  return getInternalSymbolReference(symbol);
}

const slang::ast::Scope *SlangASTImporter::getCurrentScope() const {
  return currentScopes.empty() ? nullptr : currentScopes.back();
}

void SlangASTImporter::setSymbolReference(NamedAttrList &attrs,
                                          const slang::ast::Symbol &symbol,
                                          StringAttr referenceName,
                                          StringAttr pathName) {
  attrs.set(pathName, builder.getStringAttr(getSymbolPath(symbol)));
  currentPendingReferences.push_back({&symbol, referenceName});
}

void SlangASTImporter::setSymbolReference(NamedAttrList &attrs,
                                          const slang::ast::Symbol &symbol,
                                          StringAttr referenceName,
                                          StringAttr pathName,
                                          StringAttr displayPathName) {
  setSymbolPath(attrs, getSymbolPaths(symbol), pathName, displayPathName);
  currentPendingReferences.push_back({&symbol, referenceName});
}

} // namespace talos::frontend
