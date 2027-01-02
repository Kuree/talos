//===- GeneratedDesignDatabaseDumpTest.cpp - Dump encoded design database -===//

#include "talos/Analysis/ManagedClassLayoutAnalysis.h"
#include "talos/Conversion/SimulationToBytecode.h"
#include "talos/Dialect/Schedule/ScheduleDialect.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Reflection/DesignReflection.h"
#include "talos/Reflection/VPIAssertionExpressionSlots.h"
#include "talos/Reflection/VPIObjectModel.h"
#include "talos/Runtime/Runtime.h"
#include "talos/Runtime/StableHash.h"

#include "../lib/RuntimeInternal.h"

#include "gtest/gtest.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlow.h"
#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/DialectRegistry.h"
#include "mlir/Parser/Parser.h"

#include "llvm/ADT/STLExtras.h"
#include "llvm/IR/DataLayout.h"

#include "sv_vpi_user.h"
#include "vpi_user.h"

#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

#include "VPITestSupport.h"

namespace {

using namespace talos::reflection;

bool validRange(uint64_t offset, uint64_t count, uint64_t stride,
                uint64_t imageSize) {
  return offset <= imageSize && count <= (imageSize - offset) / stride;
}

bool isRecordOffset(uint64_t offset, uint64_t base, uint64_t count,
                    uint64_t stride) {
  return offset >= base && (offset - base) % stride == 0 &&
         (offset - base) / stride < count;
}

bool stringAt(const uint8_t *image, uint64_t stringOffset, uint64_t stringSize,
              uint64_t offset, std::string &result) {
  if (offset < stringOffset || offset - stringOffset >= stringSize)
    return false;
  const char *begin = reinterpret_cast<const char *>(image + offset);
  const void *end = std::memchr(begin, 0, stringSize - (offset - stringOffset));
  if (!end)
    return false;
  result.assign(begin, static_cast<const char *>(end));
  return true;
}

bool relativeStringAt(const uint8_t *image, uint64_t stringOffset,
                      uint64_t stringSize, uint64_t relative,
                      std::string &result) {
  if (relative > std::numeric_limits<uint64_t>::max() - stringOffset)
    return false;
  return stringAt(image, stringOffset, stringSize, stringOffset + relative,
                  result);
}

std::string hex(uint64_t value) {
  static constexpr char digits[] = "0123456789abcdef";
  if (value == 0)
    return "0";
  std::string result;
  while (value != 0) {
    result.push_back(digits[value & 0xf]);
    value >>= 4;
  }
  return std::string(result.rbegin(), result.rend());
}

void put16(std::vector<uint8_t> &bytes, size_t offset, uint16_t value) {
  ASSERT_LE(offset + 2, bytes.size());
  for (unsigned index = 0; index != 2; ++index)
    bytes[offset + index] = static_cast<uint8_t>(value >> (index * 8));
}

void put32(std::vector<uint8_t> &bytes, size_t offset, uint32_t value) {
  ASSERT_LE(offset + 4, bytes.size());
  for (unsigned byte = 0; byte != 4; ++byte)
    bytes[offset + byte] = static_cast<uint8_t>(value >> (byte * 8));
}

void put64(std::vector<uint8_t> &bytes, size_t offset, uint64_t value) {
  ASSERT_LE(offset + 8, bytes.size());
  for (unsigned byte = 0; byte != 8; ++byte)
    bytes[offset + byte] = static_cast<uint8_t>(value >> (byte * 8));
}

uint64_t imageChecksum(const std::vector<uint8_t> &bytes) {
  uint64_t hash = talos_stable_image_checksum(bytes.data(), bytes.size(), 32);
  return hash;
}

} // namespace

TEST(GeneratedDesignDatabase, Dump) {
  const char *inputPath = std::getenv("TALOS_TEST_INPUT");
  const char *outputPath = std::getenv("TALOS_TEST_OUTPUT");
  const char *vpiProfile = std::getenv("TALOS_TEST_VPI");
  ASSERT_NE(inputPath, nullptr) << "TALOS_TEST_INPUT is required";
  ASSERT_NE(outputPath, nullptr) << "TALOS_TEST_OUTPUT is required";

  mlir::DialectRegistry registry;
  registry.insert<mlir::arith::ArithDialect, mlir::cf::ControlFlowDialect,
                  talos::schedule::ScheduleDialect,
                  talos::sim::TalosSimulationDialect>();
  mlir::MLIRContext context(registry);
  mlir::OwningOpRef<mlir::ModuleOp> module =
      mlir::parseSourceFile<mlir::ModuleOp>(inputPath, &context);
  ASSERT_TRUE(module) << "failed to parse " << inputPath;

  llvm::SmallVector<talos::sim::SimDesignOp> designs;
  module->walk(
      [&](talos::sim::SimDesignOp design) { designs.push_back(design); });
  ASSERT_EQ(designs.size(), 1u);
  talos::SimulationBytecodeOptions options;
  options.vpi = vpiProfile ? vpiProfile : "read";
  mlir::FailureOr<talos::EncodedSimulationDesign> encoded =
      talos::encodeSimulationDesign(designs.front(), options);
  ASSERT_TRUE(mlir::succeeded(encoded));
  ASSERT_FALSE(encoded->designDatabase.empty());

  const talos_rt_execution_descriptor_v1 execution{
      TALOS_RT_VERSION,
      encoded->executionFlags,
      0,
      encoded->bytecode.data(),
      encoded->bytecode.size(),
      encoded->designDatabase.data(),
      encoded->designDatabase.size(),
      encoded->stateBitCount,
      0,
      nullptr,
      0,
      0,
      0,
      nullptr,
      0,
      nullptr,
      0};
  ASSERT_EQ(talos_rt_v1_design_validate(&execution), TALOS_RT_OK);
  ASSERT_NE(execution.design_database, nullptr);
  ASSERT_GE(execution.design_database_size,
            static_cast<uint64_t>(HeaderLayout.size));

  const uint8_t *image = execution.design_database;
  const uint64_t imageSize = execution.design_database_size;
  const HeaderView header(image);
  std::ofstream output(outputPath, std::ios::out | std::ios::trunc);
  ASSERT_TRUE(output) << "failed to open " << outputPath;

  ASSERT_TRUE(validRange(header.getScopeOffset(), header.getScopeCount(),
                         ScopeLayout.size, imageSize));
  ASSERT_TRUE(validRange(header.getObjectOffset(), header.getObjectCount(),
                         ObjectLayout.size, imageSize));
  ASSERT_TRUE(validRange(header.getTypeOffset(), header.getTypeCount(),
                         TypeLayout.size, imageSize));
  ASSERT_TRUE(validRange(header.getStringOffset(), header.getStringSize(), 1,
                         imageSize));
  ASSERT_TRUE(validRange(header.getStatementOffset(),
                         header.getStatementCount(), StatementLayout.size,
                         imageSize));
  ASSERT_TRUE(validRange(header.getStatementSiteOffset(),
                         header.getStatementSiteCount(),
                         StatementSiteLayout.size, imageSize));
  ASSERT_TRUE(validRange(header.getRelationOffset(), header.getRelationCount(),
                         RelationLayout.size, imageSize));

  uint64_t semanticTypeOffset = 0, semanticTypeCount = 0;
  uint64_t semanticEdgeOffset = 0, semanticEdgeCount = 0;
  uint64_t semanticRootBindingOffset = 0, semanticRootBindingCount = 0;
  uint64_t classTypeBindingOffset = 0, classTypeBindingCount = 0;
  uint64_t relationIndexOffset = 0, relationIndexCount = 0;
  uint64_t relationIndexDimensionOffset = 0, relationIndexDimensionCount = 0;
  uint64_t relationIndexKeyOffset = 0, relationIndexKeyCount = 0;
  uint64_t relationIndexMemberOffset = 0, relationIndexMemberCount = 0;
  uint64_t fixedPropertyOffset = 0, fixedPropertyCount = 0;
  uint64_t resolvedNetRunOffset = 0, resolvedNetRunCount = 0;
  uint64_t netDelayRunOffset = 0, netDelayRunCount = 0;
  uint64_t staticObjectOffset = 0, staticObjectCount = 0;
  uint64_t definitionOffset = 0, definitionCount = 0;
  uint64_t definitionBindingOffset = 0, definitionBindingCount = 0;
  uint64_t definitionMemberOffset = 0, definitionMemberCount = 0;
  uint64_t definitionMemberRelationOffset = 0,
           definitionMemberRelationCount = 0;
  uint64_t definitionMemberRelationTargetOffset = 0,
           definitionMemberRelationTargetCount = 0;
  uint64_t definitionSpecializationOffset = 0,
           definitionSpecializationCount = 0;
  uint64_t definitionSpecializationBindingOffset = 0,
           definitionSpecializationBindingCount = 0;
  uint64_t definitionMemberEndpointOffset = 0,
           definitionMemberEndpointCount = 0;
  uint64_t definitionMemberInstanceRelationOffset = 0,
           definitionMemberInstanceRelationCount = 0;
  uint64_t definitionMemberInstanceRelationTargetOffset = 0,
           definitionMemberInstanceRelationTargetCount = 0;
  uint64_t definitionMemberInstanceRelationInverseOffset = 0,
           definitionMemberInstanceRelationInverseCount = 0;
  if (header.getReserved() != 0) {
    const uint64_t directoryOffset = header.getReserved();
    ASSERT_TRUE(validRange(directoryOffset, 1, SemanticDirectoryLayout.size,
                           imageSize));
    const SemanticDirectoryView directory(image + directoryOffset);
    semanticTypeOffset = directory.getSemanticTypeOffset();
    semanticTypeCount = directory.getSemanticTypeCount();
    semanticEdgeOffset = directory.getSemanticTypeEdgeOffset();
    semanticEdgeCount = directory.getSemanticTypeEdgeCount();
    semanticRootBindingOffset = directory.getSemanticRootBindingOffset();
    semanticRootBindingCount = directory.getSemanticRootBindingCount();
    classTypeBindingOffset = directory.getClassTypeBindingOffset();
    classTypeBindingCount = directory.getClassTypeBindingCount();
    relationIndexOffset = directory.getRelationIndexOffset();
    relationIndexCount = directory.getRelationIndexCount();
    relationIndexDimensionOffset = directory.getRelationIndexDimensionOffset();
    relationIndexDimensionCount = directory.getRelationIndexDimensionCount();
    relationIndexKeyOffset = directory.getRelationIndexKeyOffset();
    relationIndexKeyCount = directory.getRelationIndexKeyCount();
    relationIndexMemberOffset = directory.getRelationIndexMemberOffset();
    relationIndexMemberCount = directory.getRelationIndexMemberCount();
    fixedPropertyOffset = directory.getFixedPropertyOffset();
    fixedPropertyCount = directory.getFixedPropertyCount();
    resolvedNetRunOffset = directory.getResolvedNetRunOffset();
    resolvedNetRunCount = directory.getResolvedNetRunCount();
    netDelayRunOffset = directory.getNetDelayRunOffset();
    netDelayRunCount = directory.getNetDelayRunCount();
    staticObjectOffset = directory.getStaticObjectOffset();
    staticObjectCount = directory.getStaticObjectCount();
    definitionOffset = directory.getDefinitionOffset();
    definitionCount = directory.getDefinitionCount();
    definitionBindingOffset = directory.getDefinitionBindingOffset();
    definitionBindingCount = directory.getDefinitionBindingCount();
    definitionMemberOffset = directory.getDefinitionMemberOffset();
    definitionMemberCount = directory.getDefinitionMemberCount();
    definitionMemberRelationOffset =
        directory.getDefinitionMemberRelationOffset();
    definitionMemberRelationCount =
        directory.getDefinitionMemberRelationCount();
    definitionMemberRelationTargetOffset =
        directory.getDefinitionMemberRelationTargetOffset();
    definitionMemberRelationTargetCount =
        directory.getDefinitionMemberRelationTargetCount();
    definitionSpecializationOffset =
        directory.getDefinitionSpecializationOffset();
    definitionSpecializationCount =
        directory.getDefinitionSpecializationCount();
    definitionSpecializationBindingOffset =
        directory.getDefinitionSpecializationBindingOffset();
    definitionSpecializationBindingCount =
        directory.getDefinitionSpecializationBindingCount();
    definitionMemberEndpointOffset =
        directory.getDefinitionMemberEndpointOffset();
    definitionMemberEndpointCount =
        directory.getDefinitionMemberEndpointCount();
    definitionMemberInstanceRelationOffset =
        directory.getDefinitionMemberInstanceRelationOffset();
    definitionMemberInstanceRelationCount =
        directory.getDefinitionMemberInstanceRelationCount();
    definitionMemberInstanceRelationTargetOffset =
        directory.getDefinitionMemberInstanceRelationTargetOffset();
    definitionMemberInstanceRelationTargetCount =
        directory.getDefinitionMemberInstanceRelationTargetCount();
    definitionMemberInstanceRelationInverseOffset =
        directory.getDefinitionMemberInstanceRelationInverseOffset();
    definitionMemberInstanceRelationInverseCount =
        directory.getDefinitionMemberInstanceRelationInverseCount();
  }

#define ASSERT_SECTION_RANGE(Offset, Count, Layout)                            \
  ASSERT_TRUE(validRange((Offset), (Count), (Layout).size, imageSize))         \
      << "invalid " << (Layout).name << " section"
  ASSERT_SECTION_RANGE(semanticTypeOffset, semanticTypeCount,
                       SemanticTypeLayout);
  ASSERT_SECTION_RANGE(semanticEdgeOffset, semanticEdgeCount,
                       SemanticTypeEdgeLayout);
  ASSERT_SECTION_RANGE(semanticRootBindingOffset, semanticRootBindingCount,
                       SemanticRootBindingLayout);
  ASSERT_SECTION_RANGE(classTypeBindingOffset, classTypeBindingCount,
                       ClassTypeBindingLayout);
  ASSERT_SECTION_RANGE(relationIndexOffset, relationIndexCount,
                       RelationIndexLayout);
  ASSERT_SECTION_RANGE(relationIndexDimensionOffset,
                       relationIndexDimensionCount,
                       RelationIndexDimensionLayout);
  ASSERT_SECTION_RANGE(relationIndexKeyOffset, relationIndexKeyCount,
                       RelationIndexKeyLayout);
  ASSERT_SECTION_RANGE(relationIndexMemberOffset, relationIndexMemberCount,
                       RelationIndexMemberLayout);
  ASSERT_SECTION_RANGE(fixedPropertyOffset, fixedPropertyCount,
                       FixedPropertyLayout);
  ASSERT_SECTION_RANGE(resolvedNetRunOffset, resolvedNetRunCount,
                       ResolvedNetRunLayout);
  ASSERT_SECTION_RANGE(netDelayRunOffset, netDelayRunCount, NetDelayRunLayout);
  ASSERT_SECTION_RANGE(staticObjectOffset, staticObjectCount,
                       StaticObjectLayout);
  ASSERT_SECTION_RANGE(definitionOffset, definitionCount, DefinitionLayout);
  ASSERT_SECTION_RANGE(definitionBindingOffset, definitionBindingCount,
                       DefinitionBindingLayout);
  ASSERT_SECTION_RANGE(definitionMemberOffset, definitionMemberCount,
                       DefinitionMemberLayout);
  ASSERT_SECTION_RANGE(definitionMemberRelationOffset,
                       definitionMemberRelationCount,
                       DefinitionMemberRelationLayout);
  ASSERT_SECTION_RANGE(definitionMemberRelationTargetOffset,
                       definitionMemberRelationTargetCount,
                       DefinitionMemberRelationTargetLayout);
  ASSERT_SECTION_RANGE(definitionSpecializationOffset,
                       definitionSpecializationCount,
                       DefinitionSpecializationLayout);
  ASSERT_SECTION_RANGE(definitionSpecializationBindingOffset,
                       definitionSpecializationBindingCount,
                       DefinitionSpecializationBindingLayout);
  ASSERT_SECTION_RANGE(definitionMemberEndpointOffset,
                       definitionMemberEndpointCount,
                       DefinitionMemberEndpointLayout);
  ASSERT_SECTION_RANGE(definitionMemberInstanceRelationOffset,
                       definitionMemberInstanceRelationCount,
                       DefinitionMemberInstanceRelationLayout);
  ASSERT_SECTION_RANGE(definitionMemberInstanceRelationTargetOffset,
                       definitionMemberInstanceRelationTargetCount,
                       DefinitionMemberInstanceRelationTargetLayout);
  ASSERT_SECTION_RANGE(definitionMemberInstanceRelationInverseOffset,
                       definitionMemberInstanceRelationInverseCount,
                       DefinitionMemberInstanceRelationInverseLayout);
#undef ASSERT_SECTION_RANGE

  std::unordered_map<uint64_t, std::string> scopeNames;
  std::vector<std::string> scopeIndexNames;
  for (uint64_t index = 0; index != header.getScopeCount(); ++index) {
    const uint64_t offset = header.getScopeOffset() + index * ScopeLayout.size;
    const ScopeView scope(image + offset);
    std::string name;
    ASSERT_TRUE(stringAt(image, header.getStringOffset(),
                         header.getStringSize(), scope.getName(), name));
    scopeNames.emplace(offset, name);
    scopeIndexNames.push_back(name);
    output << "scope name=" << name << " kind="
           << static_cast<uint32_t>(unpackRecordKind(scope.getKindAndVPIKind()))
           << " vpi_kind=" << unpackRecordKindPayload(scope.getKindAndVPIKind())
           << " caps=0x" << hex(scope.getCaps()) << " id=" << scope.getID()
           << '\n';
  }

  std::vector<std::string> objectIndexNames;
  for (uint64_t index = 0; index != header.getObjectCount(); ++index) {
    const ObjectView object(image + header.getObjectOffset() +
                            index * ObjectLayout.size);
    std::string name;
    ASSERT_TRUE(stringAt(image, header.getStringOffset(),
                         header.getStringSize(), object.getName(), name));
    objectIndexNames.push_back(name);

    uint32_t typeKind = 0, typeFlags = 0;
    uint32_t elementKind = 0, elementFlags = 0;
    uint64_t elementWidth = 0;
    int64_t elementLeft = 0, elementRight = 0;
    uint32_t childKind = 0, childFlags = 0;
    uint64_t childWidth = 0;
    if (object.getType() != 0) {
      ASSERT_TRUE(isRecordOffset(object.getType(), header.getTypeOffset(),
                                 header.getTypeCount(), TypeLayout.size));
      const TypeView type(image + object.getType());
      typeKind = type.getKindAndFlags() & UINT32_C(0xff);
      typeFlags = type.getKindAndFlags() >> 8;
      if (type.getElement() != 0) {
        ASSERT_TRUE(isRecordOffset(type.getElement(), header.getTypeOffset(),
                                   header.getTypeCount(), TypeLayout.size));
        const TypeView element(image + type.getElement());
        elementKind = element.getKindAndFlags() & UINT32_C(0xff);
        elementFlags = element.getKindAndFlags() >> 8;
        elementWidth = element.getWidth();
        elementLeft = element.getLeft();
        elementRight = element.getRight();
        if (element.getElement() != 0) {
          ASSERT_TRUE(isRecordOffset(element.getElement(),
                                     header.getTypeOffset(),
                                     header.getTypeCount(), TypeLayout.size));
          const TypeView child(image + element.getElement());
          childKind = child.getKindAndFlags() & UINT32_C(0xff);
          childFlags = child.getKindAndFlags() >> 8;
          childWidth = child.getWidth();
        }
      }
    }
    auto owner = scopeNames.find(object.getOwner());
    const std::string_view ownerName =
        owner == scopeNames.end() ? std::string_view("?") : owner->second;
    const uint32_t ordinal =
        (object.getCaps() & TALOS_RT_DESIGN_CAP_PORT_ORDINAL_MASK) >>
        TALOS_RT_DESIGN_CAP_PORT_ORDINAL_SHIFT;
    output << "object name=" << name << " kind="
           << static_cast<uint32_t>(
                  unpackRecordKind(object.getKindAndVPIKind()))
           << " vpi_kind="
           << unpackRecordKindPayload(object.getKindAndVPIKind()) << " caps=0x"
           << hex(object.getCaps()) << " id=" << object.getID()
           << " scope=" << ownerName << " width=" << object.getWidth()
           << " range=[" << object.getLeft() << ':' << object.getRight()
           << "] state=" << object.getStateOffset() << " type_kind=" << typeKind
           << " type_flags=0x" << hex(typeFlags) << " port_ordinal=" << ordinal
           << " element_kind=" << elementKind << " element_flags=0x"
           << hex(elementFlags) << " element_width=" << elementWidth
           << " element_range=[" << elementLeft << ':' << elementRight
           << "] child_kind=" << childKind << " child_flags=0x"
           << hex(childFlags) << " child_width=" << childWidth << '\n';
  }

  std::vector<std::string> staticObjectIndexNames;
  for (uint64_t index = 0; index != staticObjectCount; ++index) {
    const StaticObjectView object(image + staticObjectOffset +
                                  index * StaticObjectLayout.size);
    std::string name;
    if (object.getName() != 0) {
      ASSERT_TRUE(relativeStringAt(image, header.getStringOffset(),
                                   header.getStringSize(), object.getName(),
                                   name));
    } else {
      name = "static#" + std::to_string(object.getID());
    }
    staticObjectIndexNames.push_back(name);
    ASSERT_LT(object.getScopeIndex(), scopeIndexNames.size());
    output << "static_object name=" << name
           << " vpi_kind=" << object.getVPIKind() << " id=" << object.getID()
           << " scope=" << scopeIndexNames[object.getScopeIndex()] << '\n';
  }

  constexpr uint32_t semanticFlagsMask =
      TALOS_RT_DESIGN_SEMANTIC_SIGNED | TALOS_RT_DESIGN_SEMANTIC_FOUR_STATE |
      TALOS_RT_DESIGN_SEMANTIC_HAS_RANGE | TALOS_RT_DESIGN_SEMANTIC_TAGGED |
      TALOS_RT_DESIGN_SEMANTIC_SOFT | TALOS_RT_DESIGN_SEMANTIC_WILDCARD_INDEX;
  for (uint64_t index = 0; index != semanticTypeCount; ++index) {
    const SemanticTypeView type(image + semanticTypeOffset +
                                index * SemanticTypeLayout.size);
    std::string name, modport;
    if (type.getName() != 0) {
      ASSERT_TRUE(relativeStringAt(image, header.getStringOffset(),
                                   header.getStringSize(), type.getName(),
                                   name));
    }
    if (type.getModport() != 0) {
      ASSERT_TRUE(relativeStringAt(image, header.getStringOffset(),
                                   header.getStringSize(), type.getModport(),
                                   modport));
    }
    output << "semantic_type index=" << index
           << " kind=" << (type.getKindAndFlags() & UINT32_C(0xff))
           << " flags=0x" << hex(type.getKindAndFlags() & semanticFlagsMask)
           << " public_vpi_kind="
           << ((type.getKindAndFlags() &
                TALOS_RT_DESIGN_SEMANTIC_PUBLIC_VPI_KIND_MASK) >>
               TALOS_RT_DESIGN_SEMANTIC_PUBLIC_VPI_KIND_SHIFT)
           << " first_edge=" << type.getFirstEdge()
           << " edge_count=" << type.getEdgeCount()
           << " alias=" << type.getAliasObjectIndexAndTable()
           << " identity=" << type.getIdentityTargetIndexAndTable()
           << " name=" << name << " modport=" << modport
           << " queue_bound=" << type.getQueueBound() << " range=["
           << type.getLeft() << ':' << type.getRight()
           << "] bit_width=" << type.getBitWidth()
           << " tag_bits=" << type.getTagBits() << '\n';
  }

  for (uint64_t index = 0; index != semanticEdgeCount; ++index) {
    const SemanticTypeEdgeView edge(image + semanticEdgeOffset +
                                    index * SemanticTypeEdgeLayout.size);
    std::string name;
    if (edge.getName() != 0) {
      ASSERT_TRUE(relativeStringAt(image, header.getStringOffset(),
                                   header.getStringSize(), edge.getName(),
                                   name));
    }
    output << "semantic_edge index=" << index << " child=" << edge.getChild()
           << " role=" << (edge.getRoleAndFlags() & UINT32_C(0xff))
           << " flags=0x" << hex(edge.getRoleAndFlags() >> 8)
           << " ordinal=" << edge.getOrdinal() << " name=" << name
           << " packed_offset=" << edge.getPackedOffset() << '\n';
  }

  for (uint64_t index = 0; index != semanticRootBindingCount; ++index) {
    const SemanticRootBindingView root(image + semanticRootBindingOffset +
                                       index * SemanticRootBindingLayout.size);
    const uint32_t packed = root.getObjectIndexAndTable();
    const size_t table = static_cast<size_t>(unpackTableIndexKind(packed));
    const uint32_t object = unpackTableIndex(packed);
    ASSERT_TRUE(table == static_cast<size_t>(TableKind::Object) ||
                table == static_cast<size_t>(TableKind::StaticObject));
    const std::vector<std::string> &names =
        table == static_cast<size_t>(TableKind::Object)
            ? objectIndexNames
            : staticObjectIndexNames;
    ASSERT_LT(object, names.size());
    output << "semantic_root source_table=" << table << " object=" << object
           << " object_name=" << names[object]
           << " semantic_type=" << root.getSemanticType() << '\n';
  }

  for (uint64_t index = 0; index != classTypeBindingCount; ++index) {
    ClassTypeBindingView binding(image + classTypeBindingOffset +
                                 index * ClassTypeBindingLayout.size);
    uint32_t packed = binding.getTypespecIndexAndTable();
    size_t table = static_cast<size_t>(unpackTableIndexKind(packed));
    uint32_t target = unpackTableIndex(packed);
    ASSERT_TRUE(table == static_cast<size_t>(TableKind::Object) ||
                table == static_cast<size_t>(TableKind::StaticObject));
    const auto &names = table == static_cast<size_t>(TableKind::Object)
                            ? objectIndexNames
                            : staticObjectIndexNames;
    ASSERT_LT(target, names.size());
    output << "class_type_binding class_id=" << binding.getClassID()
           << " typespec_table=" << table << " typespec=" << target
           << " typespec_name=" << names[target] << '\n';
  }

  for (uint64_t index = 0; index != relationIndexCount; ++index) {
    const RelationIndexView relationIndex(image + relationIndexOffset +
                                          index * RelationIndexLayout.size);
    ASSERT_LT(relationIndex.getObjectIndex(), objectIndexNames.size());
    output << "relation_index index=" << index
           << " object=" << relationIndex.getObjectIndex() << " object_name="
           << objectIndexNames[relationIndex.getObjectIndex()]
           << " first_dimension=" << relationIndex.getFirstDimension()
           << " dimension_count=" << relationIndex.getDimensionCount()
           << " flags=0x" << hex(relationIndex.getFlags())
           << " first_key=" << relationIndex.getFirstKey()
           << " first_ordinal_key=" << relationIndex.getFirstOrdinalKey()
           << '\n';
  }

  for (uint64_t index = 0; index != relationIndexDimensionCount; ++index) {
    const RelationIndexDimensionView dimension(
        image + relationIndexDimensionOffset +
        index * RelationIndexDimensionLayout.size);
    output << "relation_index_dimension index=" << index << " range=["
           << dimension.getLeft() << ':' << dimension.getRight() << "]\n";
  }

  for (uint64_t index = 0; index != relationIndexKeyCount; ++index) {
    const RelationIndexKeyView key(image + relationIndexKeyOffset +
                                   index * RelationIndexKeyLayout.size);
    output << "relation_index_key index=" << index
           << " value=" << key.getIndex() << " ordinal=" << key.getOrdinal()
           << '\n';
  }

  for (uint64_t index = 0; index != relationIndexMemberCount; ++index) {
    const RelationIndexMemberView member(image + relationIndexMemberOffset +
                                         index *
                                             RelationIndexMemberLayout.size);
    output << "relation_index_member index=" << index << " target_table="
           << static_cast<uint32_t>(
                  unpackTableIndexKind(member.getTargetIndexAndTable()))
           << " target=" << unpackTableIndex(member.getTargetIndexAndTable())
           << " relation_index=" << member.getRelationIndex()
           << " ordinal=" << member.getOrdinal() << '\n';
  }

  std::vector<std::string> statementIndexNames;
  for (uint64_t index = 0; index != header.getStatementCount(); ++index) {
    const StatementView statement(image + header.getStatementOffset() +
                                  index * StatementLayout.size);
    std::string source, name;
    if (statement.getSourceFile() != 0) {
      ASSERT_TRUE(relativeStringAt(image, header.getStringOffset(),
                                   header.getStringSize(),
                                   statement.getSourceFile(), source));
    }
    if (statement.getName() != 0) {
      ASSERT_TRUE(relativeStringAt(image, header.getStringOffset(),
                                   header.getStringSize(), statement.getName(),
                                   name));
    }
    statementIndexNames.push_back(
        name.empty() ? "statement#" + std::to_string(statement.getID()) : name);
    output << "statement id=" << statement.getID()
           << " owner=" << statement.getOwnerObjectIndex()
           << " scope=" << statement.getScopeIndex()
           << " parent=" << statement.getParentIndex()
           << " type=" << statement.getVPIKind() << " flags=0x"
           << hex(statement.getFlags()) << " source=" << source << ':'
           << statement.getSourceLine() << ':' << statement.getSourceColumn()
           << " name=" << name << '\n';
  }

  for (uint64_t index = 0; index != fixedPropertyCount; ++index) {
    const FixedPropertyView property(image + fixedPropertyOffset +
                                     index * FixedPropertyLayout.size);
    std::string value;
    switch (property.getKindAndFlags()) {
    case 0:
      value = property.getPayload() ? "true" : "false";
      break;
    case 1:
    case 2:
      value = std::to_string(static_cast<int64_t>(property.getPayload()));
      break;
    case 3:
      ASSERT_TRUE(stringAt(image, header.getStringOffset(),
                           header.getStringSize(), property.getPayload(),
                           value));
      break;
    default:
      value = "invalid(" + std::to_string(property.getPayload()) + ')';
      break;
    }
    output << "fixed_property source_table="
           << static_cast<uint32_t>(
                  unpackTableIndexKind(property.getSourceIndexAndTable()))
           << " source=" << unpackTableIndex(property.getSourceIndexAndTable())
           << " selector=" << property.getSelector()
           << " kind=" << property.getKindAndFlags() << " value=" << value
           << '\n';
  }

  std::vector<std::string> definitionNames;
  std::vector<uint32_t> memberDefinitions(
      static_cast<size_t>(definitionMemberCount), UINT32_MAX);
  std::vector<uint32_t> memberRelationDefinitions(
      static_cast<size_t>(definitionMemberRelationCount), UINT32_MAX);
  definitionNames.reserve(static_cast<size_t>(definitionCount));
  for (uint64_t index = 0; index != definitionCount; ++index) {
    const DefinitionView definition(image + definitionOffset +
                                    index * DefinitionLayout.size);
    std::string name, file;
    ASSERT_TRUE(relativeStringAt(image, header.getStringOffset(),
                                 header.getStringSize(), definition.getName(),
                                 name));
    if (definition.getFile() != 0) {
      ASSERT_TRUE(relativeStringAt(image, header.getStringOffset(),
                                   header.getStringSize(), definition.getFile(),
                                   file));
    }
    definitionNames.push_back(name);
    ASSERT_LE(definition.getFirstMember(), definitionMemberCount);
    ASSERT_LE(definition.getMemberCount(),
              definitionMemberCount - definition.getFirstMember());
    ASSERT_LE(definition.getFirstMemberRelation(),
              definitionMemberRelationCount);
    ASSERT_LE(definition.getMemberRelationCount(),
              definitionMemberRelationCount -
                  definition.getFirstMemberRelation());
    for (uint32_t member = 0; member != definition.getMemberCount(); ++member) {
      uint32_t absolute = definition.getFirstMember() + member;
      ASSERT_EQ(memberDefinitions[absolute], UINT32_MAX);
      memberDefinitions[absolute] = static_cast<uint32_t>(index);
    }
    for (uint32_t relation = 0; relation != definition.getMemberRelationCount();
         ++relation) {
      uint32_t absolute = definition.getFirstMemberRelation() + relation;
      ASSERT_EQ(memberRelationDefinitions[absolute], UINT32_MAX);
      memberRelationDefinitions[absolute] = static_cast<uint32_t>(index);
    }
    output << "definition index=" << index
           << " vpi_kind=" << definition.getVPIKind() << " name=" << name
           << " source=" << file << ':' << definition.getLine() << " flags=0x"
           << hex(definition.getFlags()) << " members=["
           << definition.getFirstMember() << ':'
           << definition.getFirstMember() + definition.getMemberCount()
           << ") member_relations=[" << definition.getFirstMemberRelation()
           << ':'
           << definition.getFirstMemberRelation() +
                  definition.getMemberRelationCount()
           << ")\n";
  }

  std::vector<std::string> definitionMemberNames;
  definitionMemberNames.reserve(static_cast<size_t>(definitionMemberCount));
  for (uint64_t index = 0; index != definitionMemberCount; ++index) {
    const DefinitionMemberView member(image + definitionMemberOffset +
                                      index * DefinitionMemberLayout.size);
    std::string name, file;
    ASSERT_TRUE(relativeStringAt(image, header.getStringOffset(),
                                 header.getStringSize(), member.getName(),
                                 name));
    if (member.getFile() != 0) {
      ASSERT_TRUE(relativeStringAt(image, header.getStringOffset(),
                                   header.getStringSize(), member.getFile(),
                                   file));
    }
    definitionMemberNames.push_back(name);
    ASSERT_NE(memberDefinitions[index], UINT32_MAX);
    const uint32_t definition = memberDefinitions[index];
    ASSERT_LT(definition, definitionNames.size());
    output << "definition_member index=" << index
           << " definition=" << definition
           << " definition_name=" << definitionNames[definition]
           << " name=" << name << " vpi_kind=" << member.getVPIKind()
           << " flags=0x" << hex(member.getFlags())
           << " direction=" << (member.getFlags() & UINT16_C(0xff))
           << " source=" << file << ':' << member.getLine() << ':'
           << member.getColumn() << '\n';
  }

  std::vector<uint32_t> memberRelationTargetRelations(
      static_cast<size_t>(definitionMemberRelationTargetCount), UINT32_MAX);
  for (uint64_t index = 0; index != definitionMemberRelationCount; ++index) {
    const DefinitionMemberRelationView relation(
        image + definitionMemberRelationOffset +
        index * DefinitionMemberRelationLayout.size);
    ASSERT_NE(memberRelationDefinitions[index], UINT32_MAX);
    const uint32_t definition = memberRelationDefinitions[index];
    ASSERT_LT(definition, definitionNames.size());
    ASSERT_LE(relation.getFirstTarget(), definitionMemberRelationTargetCount);
    ASSERT_LE(relation.getTargetCount(),
              definitionMemberRelationTargetCount - relation.getFirstTarget());
    for (uint32_t target = 0; target != relation.getTargetCount(); ++target) {
      uint32_t absolute = relation.getFirstTarget() + target;
      ASSERT_EQ(memberRelationTargetRelations[absolute], UINT32_MAX);
      memberRelationTargetRelations[absolute] = static_cast<uint32_t>(index);
    }
    output << "definition_member_relation index=" << index
           << " definition=" << definition
           << " definition_name=" << definitionNames[definition]
           << " selector=" << relation.getSelector() << " flags=0x"
           << hex(relation.getFlags()) << " targets=["
           << relation.getFirstTarget() << ':'
           << relation.getFirstTarget() + relation.getTargetCount() << ")\n";
  }

  for (uint64_t index = 0; index != definitionMemberRelationTargetCount;
       ++index) {
    const DefinitionMemberRelationTargetView target(
        image + definitionMemberRelationTargetOffset +
        index * DefinitionMemberRelationTargetLayout.size);
    ASSERT_NE(memberRelationTargetRelations[index], UINT32_MAX);
    const uint32_t relation = memberRelationTargetRelations[index];
    const DefinitionMemberRelationView relationRecord(
        image + definitionMemberRelationOffset +
        uint64_t{relation} * DefinitionMemberRelationLayout.size);
    ASSERT_LT(target.getMember(), definitionMemberNames.size());
    ASSERT_EQ(memberDefinitions[target.getMember()],
              memberRelationDefinitions[relation]);
    output << "definition_member_relation_target index=" << index
           << " relation=" << relation
           << " selector=" << relationRecord.getSelector()
           << " member=" << target.getMember()
           << " member_name=" << definitionMemberNames[target.getMember()]
           << '\n';
  }

  std::vector<uint32_t> specializationDefinitions;
  std::vector<uint32_t> specializationBindingSpecializations(
      static_cast<size_t>(definitionSpecializationBindingCount), UINT32_MAX);
  specializationDefinitions.reserve(
      static_cast<size_t>(definitionSpecializationCount));
  for (uint64_t index = 0; index != definitionSpecializationCount; ++index) {
    const DefinitionSpecializationView specialization(
        image + definitionSpecializationOffset +
        index * DefinitionSpecializationLayout.size);
    ASSERT_LT(specialization.getDefinition(), definitionNames.size());
    ASSERT_LE(specialization.getFirstBinding(),
              definitionSpecializationBindingCount);
    ASSERT_LE(specialization.getBindingCount(),
              definitionSpecializationBindingCount -
                  specialization.getFirstBinding());
    specializationDefinitions.push_back(specialization.getDefinition());
    for (uint32_t binding = 0; binding != specialization.getBindingCount();
         ++binding) {
      uint32_t absolute = specialization.getFirstBinding() + binding;
      ASSERT_EQ(specializationBindingSpecializations[absolute], UINT32_MAX);
      specializationBindingSpecializations[absolute] =
          static_cast<uint32_t>(index);
    }
    output << "definition_specialization index=" << index
           << " definition=" << specialization.getDefinition()
           << " definition_name="
           << definitionNames[specialization.getDefinition()] << " bindings=["
           << specialization.getFirstBinding() << ':'
           << specialization.getFirstBinding() +
                  specialization.getBindingCount()
           << ")\n";
  }

  for (uint64_t index = 0; index != definitionSpecializationBindingCount;
       ++index) {
    const DefinitionSpecializationBindingView binding(
        image + definitionSpecializationBindingOffset +
        index * DefinitionSpecializationBindingLayout.size);
    ASSERT_NE(specializationBindingSpecializations[index], UINT32_MAX);
    const uint32_t specialization = specializationBindingSpecializations[index];
    ASSERT_LT(specialization, specializationDefinitions.size());
    ASSERT_LT(binding.getMember(), definitionMemberNames.size());
    ASSERT_LT(binding.getSemanticType(), semanticTypeCount);
    const uint32_t definition = specializationDefinitions[specialization];
    ASSERT_EQ(memberDefinitions[binding.getMember()], definition);
    output << "definition_specialization_binding index=" << index
           << " specialization=" << specialization
           << " definition=" << definition << " member=" << binding.getMember()
           << " member_name=" << definitionMemberNames[binding.getMember()]
           << " semantic_type=" << binding.getSemanticType() << '\n';
  }

  const std::array<const std::vector<std::string> *, 4> tableNames{
      &scopeIndexNames, &objectIndexNames, &statementIndexNames,
      &staticObjectIndexNames};
  std::vector<uint32_t> endpointBindings(
      static_cast<size_t>(definitionMemberEndpointCount), UINT32_MAX);
  std::vector<uint32_t> endpointMembers(
      static_cast<size_t>(definitionMemberEndpointCount), UINT32_MAX);
  for (uint64_t index = 0; index != definitionBindingCount; ++index) {
    const DefinitionBindingView binding(image + definitionBindingOffset +
                                        index * DefinitionBindingLayout.size);
    const size_t sourceTable = static_cast<size_t>(
        unpackTableIndexKind(binding.getSourceIndexAndTable()));
    const uint32_t source = unpackTableIndex(binding.getSourceIndexAndTable());
    ASSERT_TRUE(sourceTable == static_cast<size_t>(TableKind::Scope) ||
                sourceTable == static_cast<size_t>(TableKind::Object));
    ASSERT_LT(source, tableNames[sourceTable]->size());
    ASSERT_LT(binding.getDefinition(), definitionNames.size());
    if (binding.getSpecialization() != UINT32_MAX) {
      ASSERT_LT(binding.getSpecialization(), specializationDefinitions.size());
      ASSERT_EQ(specializationDefinitions[binding.getSpecialization()],
                binding.getDefinition());
    }
    output << "definition_binding source_table=" << sourceTable
           << " source=" << source << " definition=" << binding.getDefinition()
           << " specialization=";
    if (binding.getSpecialization() == UINT32_MAX)
      output << "none";
    else
      output << binding.getSpecialization();
    output << " source_name=" << (*tableNames[sourceTable])[source]
           << " first_member_endpoint=" << binding.getFirstMemberEndpoint()
           << '\n';
    const DefinitionView definition(image + definitionOffset +
                                    uint64_t{binding.getDefinition()} *
                                        DefinitionLayout.size);
    ASSERT_LE(binding.getFirstMemberEndpoint(), definitionMemberEndpointCount);
    uint32_t ioOrdinal = 0;
    for (uint32_t ordinal = 0; ordinal != definition.getMemberCount();
         ++ordinal) {
      const DefinitionMemberView member(
          image + definitionMemberOffset +
          uint64_t{definition.getFirstMember() + ordinal} *
              DefinitionMemberLayout.size);
      if (member.getVPIKind() != static_cast<uint32_t>(vpiIODecl))
        continue;
      uint32_t endpoint = binding.getFirstMemberEndpoint() + ioOrdinal++;
      ASSERT_LT(endpoint, definitionMemberEndpointCount);
      ASSERT_EQ(endpointBindings[endpoint], UINT32_MAX);
      endpointBindings[endpoint] = static_cast<uint32_t>(index);
      endpointMembers[endpoint] = definition.getFirstMember() + ordinal;
    }
  }

  for (uint64_t index = 0; index != definitionMemberEndpointCount; ++index) {
    ASSERT_NE(endpointBindings[index], UINT32_MAX);
    ASSERT_LT(endpointMembers[index], definitionMemberNames.size());
    const DefinitionMemberEndpointView endpoint(
        image + definitionMemberEndpointOffset +
        index * DefinitionMemberEndpointLayout.size);
    output << "definition_member_endpoint index=" << index
           << " binding=" << endpointBindings[index]
           << " member=" << endpointMembers[index]
           << " member_name=" << definitionMemberNames[endpointMembers[index]];
    if (endpoint.getTargetIndexAndTable() == UINT32_MAX) {
      output << " target=none\n";
      continue;
    }
    size_t targetTable = static_cast<size_t>(
        unpackTableIndexKind(endpoint.getTargetIndexAndTable()));
    uint32_t target = unpackTableIndex(endpoint.getTargetIndexAndTable());
    ASSERT_LT(targetTable, tableNames.size());
    ASSERT_LT(target, tableNames[targetTable]->size());
    output << " target_table=" << targetTable << " target=" << target
           << " target_name=" << (*tableNames[targetTable])[target] << '\n';
  }

  std::vector<uint32_t> instanceTargetRelations(
      static_cast<size_t>(definitionMemberInstanceRelationTargetCount),
      UINT32_MAX);
  for (uint64_t index = 0; index != definitionMemberInstanceRelationCount;
       ++index) {
    const DefinitionMemberInstanceRelationView relation(
        image + definitionMemberInstanceRelationOffset +
        index * DefinitionMemberInstanceRelationLayout.size);
    ASSERT_LT(relation.getBinding(), definitionBindingCount);
    uint32_t member = relation.getMemberAndFlags() & UINT32_C(0x7fffffff);
    ASSERT_LT(member, definitionMemberNames.size());
    ASSERT_LE(relation.getFirstTarget(),
              definitionMemberInstanceRelationTargetCount);
    ASSERT_LE(relation.getTargetCount(),
              definitionMemberInstanceRelationTargetCount -
                  relation.getFirstTarget());
    for (uint32_t ordinal = 0; ordinal != relation.getTargetCount();
         ++ordinal) {
      uint32_t target = relation.getFirstTarget() + ordinal;
      ASSERT_EQ(instanceTargetRelations[target], UINT32_MAX);
      instanceTargetRelations[target] = static_cast<uint32_t>(index);
    }
    output << "definition_member_instance_relation index=" << index
           << " binding=" << relation.getBinding() << " member=" << member
           << " member_name=" << definitionMemberNames[member]
           << " selector=" << relation.getSelector()
           << " mode=" << relation.getModeAndFlags() << " targets=["
           << relation.getFirstTarget() << ':'
           << relation.getFirstTarget() + relation.getTargetCount() << ")\n";
  }

  for (uint64_t index = 0; index != definitionMemberInstanceRelationTargetCount;
       ++index) {
    ASSERT_NE(instanceTargetRelations[index], UINT32_MAX);
    const DefinitionMemberInstanceRelationTargetView target(
        image + definitionMemberInstanceRelationTargetOffset +
        index * DefinitionMemberInstanceRelationTargetLayout.size);
    size_t targetTable = static_cast<size_t>(
        unpackTableIndexKind(target.getTargetIndexAndTable()));
    uint32_t targetIndex = unpackTableIndex(target.getTargetIndexAndTable());
    ASSERT_LT(targetTable, tableNames.size());
    ASSERT_LT(targetIndex, tableNames[targetTable]->size());
    output << "definition_member_instance_relation_target index=" << index
           << " relation=" << instanceTargetRelations[index]
           << " target_table=" << targetTable << " target=" << targetIndex
           << " target_name=" << (*tableNames[targetTable])[targetIndex]
           << '\n';
  }

  for (uint64_t index = 0;
       index != definitionMemberInstanceRelationInverseCount; ++index) {
    const DefinitionMemberInstanceRelationInverseView inverse(
        image + definitionMemberInstanceRelationInverseOffset +
        index * DefinitionMemberInstanceRelationInverseLayout.size);
    ASSERT_LT(inverse.getTarget(), definitionMemberInstanceRelationTargetCount);
    const DefinitionMemberInstanceRelationTargetView target(
        image + definitionMemberInstanceRelationTargetOffset +
        uint64_t{inverse.getTarget()} *
            DefinitionMemberInstanceRelationTargetLayout.size);
    size_t targetTable = static_cast<size_t>(
        unpackTableIndexKind(target.getTargetIndexAndTable()));
    uint32_t targetIndex = unpackTableIndex(target.getTargetIndexAndTable());
    ASSERT_LT(targetTable, tableNames.size());
    ASSERT_LT(targetIndex, tableNames[targetTable]->size());
    output << "definition_member_instance_relation_inverse index=" << index
           << " target_index=" << inverse.getTarget()
           << " target_table=" << targetTable << " target=" << targetIndex
           << " target_name=" << (*tableNames[targetTable])[targetIndex]
           << '\n';
  }

  for (uint64_t index = 0; index != netDelayRunCount; ++index) {
    const NetDelayRunView run(image + netDelayRunOffset +
                              index * NetDelayRunLayout.size);
    ASSERT_LT(run.getObjectIndex(), objectIndexNames.size());
    output << "net_delay_run object=" << run.getObjectIndex()
           << " object_name=" << objectIndexNames[run.getObjectIndex()]
           << " bits=[" << run.getFirstBit() << ':'
           << run.getFirstBit() + run.getBitCount() << ") delays=["
           << run.getRise() << ',' << run.getFall() << ',' << run.getThird()
           << "]\n";
  }

  for (uint64_t index = 0; index != header.getStatementSiteCount(); ++index) {
    const StatementSiteView site(image + header.getStatementSiteOffset() +
                                 index * StatementSiteLayout.size);
    output << "statement_site id=" << site.getID()
           << " statement=" << site.getStatementIndex()
           << " phase=" << site.getPhase() << " flags=0x"
           << hex(site.getFlags()) << '\n';
  }

  for (uint64_t index = 0; index != header.getRelationCount(); ++index) {
    const RelationView relation(image + header.getRelationOffset() +
                                index * RelationLayout.size);
    const size_t sourceTable = static_cast<size_t>(
        unpackRelationSourceTable(relation.getSourceKindAndTable()));
    const size_t targetTable = static_cast<size_t>(
        unpackTableIndexKind(relation.getTargetIndexAndTable()));
    ASSERT_LT(sourceTable, tableNames.size());
    ASSERT_LT(targetTable, tableNames.size());
    ASSERT_LT(relation.getSourceIndex(), tableNames[sourceTable]->size());
    const uint32_t target = unpackTableIndex(relation.getTargetIndexAndTable());
    ASSERT_LT(target, tableNames[targetTable]->size());
    output << "relation source_table=" << sourceTable
           << " source=" << relation.getSourceIndex() << " source_type="
           << unpackRelationSourceKind(relation.getSourceKindAndTable())
           << " mode="
           << (relationSourceIsIterate(relation.getSourceKindAndTable())
                   ? "iterate"
                   : "handle")
           << " selector=" << relation.getSelector()
           << " ordinal=" << relation.getOrdinal()
           << " target_table=" << targetTable << " target=" << target
           << " source_name="
           << (*tableNames[sourceTable])[relation.getSourceIndex()]
           << " target_name=" << (*tableNames[targetTable])[target] << '\n';
  }
  output.close();
  ASSERT_TRUE(output) << "failed to write " << outputPath;
}

TEST(GeneratedDesignDatabase, CompactStaticQueries) {
  const char *inputPath = std::getenv("TALOS_TEST_INPUT");
  ASSERT_NE(inputPath, nullptr) << "TALOS_TEST_INPUT is required";

  mlir::DialectRegistry registry;
  registry.insert<mlir::arith::ArithDialect, mlir::cf::ControlFlowDialect,
                  talos::schedule::ScheduleDialect,
                  talos::sim::TalosSimulationDialect>();
  mlir::MLIRContext context(registry);
  mlir::OwningOpRef<mlir::ModuleOp> module =
      mlir::parseSourceFile<mlir::ModuleOp>(inputPath, &context);
  ASSERT_TRUE(module) << "failed to parse " << inputPath;
  llvm::SmallVector<talos::sim::SimDesignOp> designs;
  module->walk(
      [&](talos::sim::SimDesignOp design) { designs.push_back(design); });
  ASSERT_EQ(designs.size(), 1u);

  talos::SimulationBytecodeOptions options;
  options.vpi = "read";
  mlir::FailureOr<talos::EncodedSimulationDesign> encoded =
      talos::encodeSimulationDesign(designs.front(), options);
  ASSERT_TRUE(mlir::succeeded(encoded));
  const HeaderView imageHeader(encoded->designDatabase.data());
  ASSERT_NE(imageHeader.getReserved(), 0u);
  const SemanticDirectoryView imageDirectory(encoded->designDatabase.data() +
                                             imageHeader.getReserved());
  EXPECT_EQ(imageDirectory.getFrozenValueCount(), 2u);
  EXPECT_EQ(imageDirectory.getFrozenValueBindingCount(), 6u);
  ASSERT_GE(encoded->bytecode.size(), 40u);
  uint64_t bytecodeChecksum = 0;
  for (unsigned byte = 0; byte != 8; ++byte)
    bytecodeChecksum |= uint64_t{encoded->bytecode[32 + byte]} << (byte * 8);
  const talos_rt_execution_descriptor_v1 execution{
      TALOS_RT_VERSION,
      encoded->executionFlags,
      0,
      encoded->bytecode.data(),
      encoded->bytecode.size(),
      encoded->designDatabase.data(),
      encoded->designDatabase.size(),
      encoded->stateBitCount,
      bytecodeChecksum,
      nullptr,
      0,
      0,
      0,
      nullptr,
      0,
      nullptr,
      0};
  ASSERT_EQ(talos_rt_v1_design_validate(&execution), TALOS_RT_OK);

  talos_rt_context *runtime = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&execution, &runtime),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(runtime, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(runtime), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(runtime), TALOS_RT_OK);

  PLI_BYTE8 packageName[] = "pkg";
  PLI_BYTE8 topName[] = "top";
  PLI_BYTE8 clockingName[] = "cb";
  PLI_BYTE8 propertyName[] = "prop";
  PLI_BYTE8 sequenceName[] = "seq";
  PLI_BYTE8 generateName[] = "g";
  PLI_BYTE8 gateName[] = "gate";
  vpiHandle package = vpi_handle_by_name(packageName, nullptr);
  vpiHandle top = vpi_handle_by_name(topName, nullptr);
  ASSERT_NE(package, nullptr);
  ASSERT_NE(top, nullptr);
  EXPECT_EQ(vpi_get(vpiType, package), vpiPackage);
  EXPECT_STREQ(vpi_get_str(vpiName, package), "pkg");
  EXPECT_STREQ(vpi_get_str(vpiFullName, package), "pkg::");
  EXPECT_STREQ(vpi_get_str(vpiFile, package), "compact_static.sv");
  EXPECT_EQ(vpi_get(vpiLineNo, package), 3);

  PLI_BYTE8 parameterAbsoluteName[] = "pkg::UVM_HDL_MAX_WIDTH";
  PLI_BYTE8 sameWidthName[] = "pkg::SAME_WIDTH";
  PLI_BYTE8 descendingName[] = "pkg::DESCENDING";
  PLI_BYTE8 ascendingName[] = "pkg::ASCENDING";
  PLI_BYTE8 parameterRelativeName[] = "UVM_HDL_MAX_WIDTH";
  vpiHandle parameter = vpi_handle_by_name(parameterAbsoluteName, nullptr);
  vpiHandle relativeParameter =
      vpi_handle_by_name(parameterRelativeName, package);
  vpiHandle sameWidth = vpi_handle_by_name(sameWidthName, nullptr);
  vpiHandle descending = vpi_handle_by_name(descendingName, nullptr);
  vpiHandle ascending = vpi_handle_by_name(ascendingName, nullptr);
  ASSERT_NE(parameter, nullptr);
  ASSERT_NE(relativeParameter, nullptr);
  ASSERT_NE(sameWidth, nullptr);
  ASSERT_NE(descending, nullptr);
  ASSERT_NE(ascending, nullptr);
  EXPECT_EQ(vpi_compare_objects(parameter, relativeParameter), 1);
  EXPECT_EQ(vpi_get(vpiType, parameter), vpiParameter);
  EXPECT_STREQ(vpi_get_str(vpiName, parameter), "UVM_HDL_MAX_WIDTH");
  EXPECT_STREQ(vpi_get_str(vpiFullName, parameter), "pkg::UVM_HDL_MAX_WIDTH");
  EXPECT_STREQ(vpi_get_str(vpiFile, parameter), "compact_static.sv");
  EXPECT_EQ(vpi_get(vpiLineNo, parameter), 8);
  EXPECT_EQ(vpi_get(vpiSize, parameter), 32);
  EXPECT_EQ(vpi_get(vpiSigned, parameter), 1);
  EXPECT_EQ(vpi_get(vpiConstType, parameter), vpiIntConst);
  EXPECT_EQ(vpi_get(vpiConstantSelect, parameter), 1);
  EXPECT_EQ(vpi_get(vpiLocalParam, parameter), 1);
  EXPECT_EQ(vpi_get(vpiLocalParam, sameWidth), 0);
  EXPECT_EQ(vpi_get(vpiLocalParam, descending), 1);
  EXPECT_EQ(vpi_get(vpiLocalParam, ascending), 0);
  EXPECT_EQ(vpi_handle(vpiLeftRange, parameter), nullptr);
  EXPECT_EQ(vpi_handle(vpiRightRange, parameter), nullptr);
  EXPECT_EQ(vpi_handle(vpiLeftRange, sameWidth), nullptr);
  EXPECT_EQ(vpi_handle(vpiRightRange, sameWidth), nullptr);

  auto expectParameterRange = [](vpiHandle object, int32_t leftExpected,
                                 int32_t rightExpected) {
    vpiHandle left = vpi_handle(vpiLeftRange, object);
    vpiHandle right = vpi_handle(vpiRightRange, object);
    ASSERT_NE(left, nullptr);
    ASSERT_NE(right, nullptr);
    EXPECT_EQ(vpi_get(vpiType, left), vpiConstant);
    EXPECT_EQ(vpi_get(vpiType, right), vpiConstant);
    s_vpi_value endpoint{};
    endpoint.format = vpiIntVal;
    vpi_get_value(left, &endpoint);
    EXPECT_EQ(endpoint.value.integer, leftExpected);
    endpoint = {};
    endpoint.format = vpiIntVal;
    vpi_get_value(right, &endpoint);
    EXPECT_EQ(endpoint.value.integer, rightExpected);
    EXPECT_EQ(vpi_release_handle(right), 1);
    EXPECT_EQ(vpi_release_handle(left), 1);
  };
  expectParameterRange(descending, 9, 4);
  expectParameterRange(ascending, 4, 9);

  s_vpi_value parameterValue{};
  parameterValue.format = vpiIntVal;
  vpi_get_value(parameter, &parameterValue);
  EXPECT_EQ(parameterValue.value.integer, 1536);
  parameterValue = {};
  parameterValue.format = vpiVectorVal;
  vpi_get_value(parameter, &parameterValue);
  ASSERT_NE(parameterValue.value.vector, nullptr);
  EXPECT_EQ(parameterValue.value.vector[0].aval, 1536u);
  EXPECT_EQ(parameterValue.value.vector[0].bval, 0u);
  parameterValue = {};
  parameterValue.format = vpiHexStrVal;
  vpi_get_value(parameter, &parameterValue);
  ASSERT_NE(parameterValue.value.str, nullptr);
  EXPECT_STREQ(parameterValue.value.str, "00000600");

  vpiHandle parameterScope = vpi_handle(vpiScope, parameter);
  ASSERT_NE(parameterScope, nullptr);
  EXPECT_EQ(vpi_compare_objects(package, parameterScope), 1);
  vpiHandle parameterTypespec = vpi_handle(vpiTypespec, parameter);
  ASSERT_NE(parameterTypespec, nullptr);
  EXPECT_EQ(vpi_get(vpiType, parameterTypespec), vpiIntTypespec);

  vpiHandle parameters = vpi_iterate(vpiParameter, package);
  ASSERT_NE(parameters, nullptr);
  vpiHandle traversedParameter = vpi_scan(parameters);
  vpiHandle traversedSameWidth = vpi_scan(parameters);
  vpiHandle traversedDescending = vpi_scan(parameters);
  vpiHandle traversedAscending = vpi_scan(parameters);
  ASSERT_NE(traversedParameter, nullptr);
  ASSERT_NE(traversedSameWidth, nullptr);
  ASSERT_NE(traversedDescending, nullptr);
  ASSERT_NE(traversedAscending, nullptr);
  EXPECT_EQ(vpi_compare_objects(parameter, traversedParameter), 1);
  EXPECT_EQ(vpi_compare_objects(sameWidth, traversedSameWidth), 1);
  EXPECT_EQ(vpi_compare_objects(descending, traversedDescending), 1);
  EXPECT_EQ(vpi_compare_objects(ascending, traversedAscending), 1);
  EXPECT_EQ(vpi_scan(parameters), nullptr);

  vpiHandle clocking = vpi_handle_by_name(clockingName, top);
  vpiHandle generated = vpi_handle_by_name(generateName, top);
  vpiHandle gate = vpi_handle_by_name(gateName, top);
  ASSERT_NE(clocking, nullptr);
  ASSERT_NE(generated, nullptr);
  ASSERT_NE(gate, nullptr);
  EXPECT_EQ(vpi_get(vpiType, clocking), vpiClockingBlock);
  EXPECT_EQ(vpi_get(vpiType, generated), vpiGenScope);
  EXPECT_EQ(vpi_get(vpiIsProtected, generated), 1);
  EXPECT_EQ(vpi_get(vpiType, gate), vpiGate);
  EXPECT_EQ(vpi_get(vpiSize, gate), 2);
  vpiHandle property = vpi_handle_by_name(propertyName, clocking);
  vpiHandle sequence = vpi_handle_by_name(sequenceName, clocking);
  ASSERT_NE(property, nullptr);
  ASSERT_NE(sequence, nullptr);
  EXPECT_EQ(vpi_get(vpiType, property), vpiPropertyDecl);
  EXPECT_EQ(vpi_get(vpiType, sequence), vpiSequenceDecl);

  vpiHandle properties = vpi_iterate(vpiPropertyDecl, clocking);
  vpiHandle sequences = vpi_iterate(vpiSequenceDecl, clocking);
  ASSERT_NE(properties, nullptr);
  ASSERT_NE(sequences, nullptr);
  vpiHandle traversedProperty = vpi_scan(properties);
  vpiHandle traversedSequence = vpi_scan(sequences);
  ASSERT_NE(traversedProperty, nullptr);
  ASSERT_NE(traversedSequence, nullptr);
  EXPECT_EQ(vpi_compare_objects(property, traversedProperty), 1);
  EXPECT_EQ(vpi_compare_objects(sequence, traversedSequence), 1);
  EXPECT_EQ(vpi_scan(properties), nullptr);
  EXPECT_EQ(vpi_scan(sequences), nullptr);

  vpiHandle propertyScope = vpi_handle(vpiScope, property);
  vpiHandle sequenceScope = vpi_handle(vpiScope, sequence);
  vpiHandle clockingScope = vpi_handle(vpiScope, clocking);
  vpiHandle generatedScope = vpi_handle(vpiScope, generated);
  ASSERT_NE(propertyScope, nullptr);
  ASSERT_NE(sequenceScope, nullptr);
  ASSERT_NE(clockingScope, nullptr);
  EXPECT_EQ(generatedScope, nullptr);
  EXPECT_EQ(vpi_compare_objects(clocking, propertyScope), 1);
  EXPECT_EQ(vpi_compare_objects(clocking, sequenceScope), 1);
  EXPECT_EQ(vpi_compare_objects(top, clockingScope), 1);

  EXPECT_EQ(vpi_release_handle(clockingScope), 1);
  EXPECT_EQ(vpi_release_handle(sequenceScope), 1);
  EXPECT_EQ(vpi_release_handle(propertyScope), 1);
  EXPECT_EQ(vpi_release_handle(traversedParameter), 1);
  EXPECT_EQ(vpi_release_handle(traversedSameWidth), 1);
  EXPECT_EQ(vpi_release_handle(traversedAscending), 1);
  EXPECT_EQ(vpi_release_handle(traversedDescending), 1);
  EXPECT_EQ(vpi_release_handle(parameterTypespec), 1);
  EXPECT_EQ(vpi_release_handle(parameterScope), 1);
  EXPECT_EQ(vpi_release_handle(relativeParameter), 1);
  EXPECT_EQ(vpi_release_handle(sameWidth), 1);
  EXPECT_EQ(vpi_release_handle(ascending), 1);
  EXPECT_EQ(vpi_release_handle(descending), 1);
  EXPECT_EQ(vpi_release_handle(parameter), 1);
  EXPECT_EQ(vpi_release_handle(traversedSequence), 1);
  EXPECT_EQ(vpi_release_handle(traversedProperty), 1);
  EXPECT_EQ(vpi_release_handle(sequence), 1);
  EXPECT_EQ(vpi_release_handle(property), 1);
  EXPECT_EQ(vpi_release_handle(gate), 1);
  EXPECT_EQ(vpi_release_handle(generated), 1);
  EXPECT_EQ(vpi_release_handle(clocking), 1);
  EXPECT_EQ(vpi_release_handle(top), 1);
  EXPECT_EQ(vpi_release_handle(package), 1);
  EXPECT_EQ(vpi_chk_error(nullptr), 0);
  EXPECT_FALSE(runtime->nativeScheduleDeoptimized);
  EXPECT_FALSE(runtime->vpiObservationDemand);
  talos_rt_v1_context_destroy(runtime);
}

TEST(GeneratedDesignDatabase, RejectsMalformedFrozenParameterImage) {
  const char *inputPath = std::getenv("TALOS_TEST_INPUT");
  ASSERT_NE(inputPath, nullptr) << "TALOS_TEST_INPUT is required";

  mlir::DialectRegistry registry;
  registry.insert<mlir::arith::ArithDialect, mlir::cf::ControlFlowDialect,
                  talos::schedule::ScheduleDialect,
                  talos::sim::TalosSimulationDialect>();
  mlir::MLIRContext context(registry);
  mlir::OwningOpRef<mlir::ModuleOp> module =
      mlir::parseSourceFile<mlir::ModuleOp>(inputPath, &context);
  ASSERT_TRUE(module) << "failed to parse " << inputPath;
  llvm::SmallVector<talos::sim::SimDesignOp> designs;
  module->walk(
      [&](talos::sim::SimDesignOp design) { designs.push_back(design); });
  ASSERT_EQ(designs.size(), 1u);

  talos::SimulationBytecodeOptions options;
  options.vpi = "read";
  mlir::FailureOr<talos::EncodedSimulationDesign> encoded =
      talos::encodeSimulationDesign(designs.front(), options);
  ASSERT_TRUE(mlir::succeeded(encoded));
  ASSERT_GE(encoded->bytecode.size(), 40u);
  uint64_t bytecodeChecksum = 0;
  for (unsigned byte = 0; byte != 8; ++byte)
    bytecodeChecksum |= uint64_t{encoded->bytecode[32 + byte]} << (byte * 8);

  const HeaderView header(encoded->designDatabase.data());
  ASSERT_NE(header.getReserved(), 0u);
  const uint64_t directoryOffset = header.getReserved();
  const SemanticDirectoryView directory(encoded->designDatabase.data() +
                                        directoryOffset);
  ASSERT_EQ(directory.getFrozenValueCount(), 2u);
  ASSERT_EQ(directory.getFrozenValueBindingCount(), 6u);
  const uint64_t valueOffset = directory.getFrozenValueOffset();
  const uint64_t bindingOffset = directory.getFrozenValueBindingOffset();
  const uint64_t payloadOffset = directory.getFrozenValuePayloadOffset();
  const uint64_t staticObjectOffset = directory.getStaticObjectOffset();
  ASSERT_GT(directory.getStaticObjectCount(), 0u);
  const FrozenValueBindingView firstBinding(encoded->designDatabase.data() +
                                            bindingOffset);

  auto expectRejected = [&](std::vector<uint8_t> image) {
    put64(image, field::HeaderChecksum, imageChecksum(image));
    const talos_rt_execution_descriptor_v1 execution{TALOS_RT_VERSION,
                                                     encoded->executionFlags,
                                                     0,
                                                     encoded->bytecode.data(),
                                                     encoded->bytecode.size(),
                                                     image.data(),
                                                     image.size(),
                                                     encoded->stateBitCount,
                                                     bytecodeChecksum,
                                                     nullptr,
                                                     0,
                                                     0,
                                                     0,
                                                     nullptr,
                                                     0,
                                                     nullptr,
                                                     0};
    EXPECT_EQ(talos_rt_v1_design_validate(&execution), TALOS_RT_INVALID_DESIGN);
  };

  std::vector<uint8_t> malformed(encoded->designDatabase.begin(),
                                 encoded->designDatabase.end());
  put32(malformed, valueOffset + field::FrozenValueReserved, 1);
  expectRejected(malformed);

  malformed.assign(encoded->designDatabase.begin(),
                   encoded->designDatabase.end());
  put32(malformed, valueOffset + field::FrozenValueKindAndFlags, 0);
  expectRejected(malformed);

  malformed.assign(encoded->designDatabase.begin(),
                   encoded->designDatabase.end());
  put64(malformed, valueOffset + field::FrozenValuePayloadOffset,
        directory.getFrozenValuePayloadSize());
  expectRejected(malformed);

  malformed.assign(encoded->designDatabase.begin(),
                   encoded->designDatabase.end());
  // The value is two-state i32, so any bit in its unknown plane is invalid.
  malformed[payloadOffset + 4] = 1;
  expectRejected(malformed);

  malformed.assign(encoded->designDatabase.begin(),
                   encoded->designDatabase.end());
  put32(malformed, bindingOffset + field::FrozenValueBindingValue, 1);
  expectRejected(malformed);

  malformed.assign(encoded->designDatabase.begin(),
                   encoded->designDatabase.end());
  put32(malformed,
        bindingOffset + FrozenValueBindingLayout.size +
            field::FrozenValueBindingSourceIndexAndTable,
        firstBinding.getSourceIndexAndTable());
  expectRejected(malformed);

  malformed.assign(encoded->designDatabase.begin(),
                   encoded->designDatabase.end());
  put64(malformed,
        directoryOffset + field::SemanticDirectoryFrozenValueBindingCount, 0);
  expectRejected(malformed);

  malformed.assign(encoded->designDatabase.begin(),
                   encoded->designDatabase.end());
  // The first compact record is the package, so the parameter-only explicit
  // range flag is invalid even though the bit itself is known.
  put16(malformed, staticObjectOffset + field::StaticObjectFlags,
        TALOS_RT_DESIGN_CAP_PARAMETER_EXPLICIT_RANGE);
  expectRejected(malformed);

  uint64_t parameterOffset = 0;
  for (uint64_t index = 0; index != directory.getStaticObjectCount(); ++index) {
    const uint64_t candidate =
        staticObjectOffset + index * StaticObjectLayout.size;
    StaticObjectView object(encoded->designDatabase.data() + candidate);
    if (object.getVPIKind() == vpiParameter && object.getFlags() == 0) {
      parameterOffset = candidate;
      break;
    }
  }
  ASSERT_NE(parameterOffset, 0u);
  malformed.assign(encoded->designDatabase.begin(),
                   encoded->designDatabase.end());
  // A known explicit-range bit is still invalid on a scalar parameter root.
  put16(malformed, parameterOffset + field::StaticObjectFlags,
        TALOS_RT_DESIGN_CAP_PARAMETER_EXPLICIT_RANGE);
  expectRejected(malformed);

  malformed.assign(encoded->designDatabase.begin(),
                   encoded->designDatabase.end());
  put16(malformed, parameterOffset + field::StaticObjectFlags, 1);
  expectRejected(malformed);

  uint64_t fullParameterOffset = 0;
  for (uint64_t index = 0; index != header.getObjectCount(); ++index) {
    const uint64_t candidate =
        header.getObjectOffset() + index * ObjectLayout.size;
    ObjectView object(encoded->designDatabase.data() + candidate);
    if (unpackRecordKind(object.getKindAndVPIKind()) ==
            RecordKind::StaticObject &&
        unpackRecordKindPayload(object.getKindAndVPIKind()) == vpiParameter) {
      fullParameterOffset = candidate;
      break;
    }
  }
  ASSERT_NE(fullParameterOffset, 0u);
  malformed.assign(encoded->designDatabase.begin(),
                   encoded->designDatabase.end());
  put32(malformed, fullParameterOffset + field::ObjectCaps,
        TALOS_RT_DESIGN_CAP_PARAMETER_EXPLICIT_RANGE);
  expectRejected(malformed);
}

TEST(GeneratedDesignDatabase, InterModPathQueries) {
  const char *inputPath = std::getenv("TALOS_TEST_INPUT");
  ASSERT_NE(inputPath, nullptr) << "TALOS_TEST_INPUT is required";

  mlir::DialectRegistry registry;
  registry.insert<mlir::arith::ArithDialect, mlir::cf::ControlFlowDialect,
                  talos::schedule::ScheduleDialect,
                  talos::sim::TalosSimulationDialect>();
  mlir::MLIRContext context(registry);
  mlir::OwningOpRef<mlir::ModuleOp> module =
      mlir::parseSourceFile<mlir::ModuleOp>(inputPath, &context);
  ASSERT_TRUE(module) << "failed to parse " << inputPath;
  llvm::SmallVector<talos::sim::SimDesignOp> designs;
  module->walk(
      [&](talos::sim::SimDesignOp design) { designs.push_back(design); });
  ASSERT_EQ(designs.size(), 1u);

  talos::SimulationBytecodeOptions options;
  options.vpi = "read";
  mlir::FailureOr<talos::EncodedSimulationDesign> encoded =
      talos::encodeSimulationDesign(designs.front(), options);
  ASSERT_TRUE(mlir::succeeded(encoded));
  ASSERT_GE(encoded->bytecode.size(), 40u);
  uint64_t bytecodeChecksum = 0;
  for (unsigned byte = 0; byte != 8; ++byte)
    bytecodeChecksum |= uint64_t{encoded->bytecode[32 + byte]} << (byte * 8);
  const talos_rt_execution_descriptor_v1 execution{
      TALOS_RT_VERSION,
      encoded->executionFlags,
      0,
      encoded->bytecode.data(),
      encoded->bytecode.size(),
      encoded->designDatabase.data(),
      encoded->designDatabase.size(),
      encoded->stateBitCount,
      bytecodeChecksum,
      nullptr,
      0,
      0,
      0,
      nullptr,
      0,
      nullptr,
      0};
  ASSERT_EQ(talos_rt_v1_design_validate(&execution), TALOS_RT_OK);

  talos_rt_context *runtime = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&execution, &runtime),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(runtime, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(runtime), TALOS_RT_OK);

  PLI_BYTE8 outputName[] = "top.output";
  PLI_BYTE8 inputName[] = "top.child.input";
  PLI_BYTE8 otherName[] = "top.other";
  PLI_BYTE8 inoutName[] = "top.inout";
  vpiHandle output = vpi_handle_by_name(outputName, nullptr);
  vpiHandle input = vpi_handle_by_name(inputName, nullptr);
  vpiHandle other = vpi_handle_by_name(otherName, nullptr);
  vpiHandle inout = vpi_handle_by_name(inoutName, nullptr);
  vpiHandle sameInout = vpi_handle_by_name(inoutName, nullptr);
  ASSERT_NE(output, nullptr);
  ASSERT_NE(input, nullptr);
  ASSERT_NE(other, nullptr);
  ASSERT_NE(inout, nullptr);
  ASSERT_NE(sameInout, nullptr);

  vpiHandle path = vpi_handle_multi(vpiInterModPath, output, input);
  ASSERT_NE(path, nullptr);
  EXPECT_EQ(vpi_get(vpiType, path), vpiInterModPath);
  EXPECT_STREQ(vpi_get_str(vpiType, path), "vpiInterModPath");
  EXPECT_EQ(vpi_get(vpiIsProtected, path), 0);
  EXPECT_EQ(vpi_handle_multi(vpiInterModPath, input, output), nullptr);
  vpiHandle otherPath = vpi_handle_multi(vpiInterModPath, output, other);
  ASSERT_NE(otherPath, nullptr);
  EXPECT_EQ(vpi_handle_multi(vpiInterModPath, inout, sameInout), nullptr);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiError);

  vpiHandle outputBit = vpi_handle_by_index(output, 0);
  vpiHandle inputBit = vpi_handle_by_index(input, 0);
  ASSERT_NE(outputBit, nullptr);
  ASSERT_NE(inputBit, nullptr);
  ASSERT_EQ(vpi_get(vpiType, outputBit), vpiPortBit);
  ASSERT_EQ(vpi_get(vpiType, inputBit), vpiPortBit);
  vpiHandle bitPath = vpi_handle_multi(vpiInterModPath, outputBit, inputBit);
  ASSERT_NE(bitPath, nullptr);
  vpiHandle bitPorts = vpi_iterate(vpiPorts, bitPath);
  ASSERT_NE(bitPorts, nullptr);
  vpiHandle bitUse = vpi_handle(vpiUse, bitPorts);
  ASSERT_NE(bitUse, nullptr);
  EXPECT_EQ(vpi_compare_objects(bitPath, bitUse), 1);
  vpiHandle scannedOutputBit = vpi_scan(bitPorts);
  vpiHandle scannedInputBit = vpi_scan(bitPorts);
  ASSERT_NE(scannedOutputBit, nullptr);
  ASSERT_NE(scannedInputBit, nullptr);
  EXPECT_EQ(vpi_compare_objects(outputBit, scannedOutputBit), 1);
  EXPECT_EQ(vpi_compare_objects(inputBit, scannedInputBit), 1);
  EXPECT_EQ(vpi_scan(bitPorts), nullptr);

  vpiHandle equivalent = vpi_handle_multi(vpiInterModPath, output, input);
  ASSERT_NE(equivalent, nullptr);
  EXPECT_EQ(vpi_compare_objects(path, equivalent), 1);

  vpiHandle ports = vpi_iterate(vpiPorts, path);
  ASSERT_NE(ports, nullptr);
  EXPECT_EQ(vpi_get(vpiIteratorType, ports), vpiPorts);
  vpiHandle use = vpi_handle(vpiUse, ports);
  ASSERT_NE(use, nullptr);
  EXPECT_EQ(vpi_compare_objects(path, use), 1);
  vpiHandle scannedOutput = vpi_scan(ports);
  vpiHandle scannedInput = vpi_scan(ports);
  ASSERT_NE(scannedOutput, nullptr);
  ASSERT_NE(scannedInput, nullptr);
  EXPECT_EQ(vpi_scan(ports), nullptr);
  EXPECT_EQ(vpi_compare_objects(output, scannedOutput), 1);
  EXPECT_EQ(vpi_compare_objects(input, scannedInput), 1);

  std::array<s_vpi_time, 2> delayValues{};
  s_vpi_delay delays{};
  delays.da = delayValues.data();
  delays.no_of_delays = 2;
  delays.time_type = vpiSimTime;
  vpi_get_delays(path, &delays);
  EXPECT_EQ(vpi_chk_error(nullptr), 0);
  for (const s_vpi_time &delay : delayValues) {
    EXPECT_EQ(delay.type, vpiSimTime);
    EXPECT_EQ(delay.high, 0u);
    EXPECT_EQ(delay.low, 0u);
  }
  delays.no_of_delays = 1;
  vpi_get_delays(path, &delays);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiError);

  std::array<s_vpi_time, 27> expandedDelays{};
  for (s_vpi_time &delay : expandedDelays) {
    delay.type = -1;
    delay.high = 1;
    delay.low = 1;
    delay.real = 1.0;
  }
  delays.da = expandedDelays.data();
  delays.no_of_delays = 3;
  delays.time_type = vpiSuppressTime;
  delays.mtm_flag = 1;
  delays.pulsere_flag = 1;
  vpi_get_delays(path, &delays);
  EXPECT_EQ(vpi_chk_error(nullptr), 0);
  for (const s_vpi_time &delay : expandedDelays) {
    EXPECT_EQ(delay.type, vpiSuppressTime);
    EXPECT_EQ(delay.high, 0u);
    EXPECT_EQ(delay.low, 0u);
    EXPECT_DOUBLE_EQ(delay.real, 0.0);
  }

  EXPECT_EQ(vpi_release_handle(scannedInput), 1);
  EXPECT_EQ(vpi_release_handle(scannedOutput), 1);
  EXPECT_EQ(vpi_release_handle(use), 1);
  EXPECT_EQ(vpi_release_handle(equivalent), 1);
  EXPECT_EQ(vpi_release_handle(path), 1);
  EXPECT_EQ(vpi_release_handle(scannedInputBit), 1);
  EXPECT_EQ(vpi_release_handle(scannedOutputBit), 1);
  EXPECT_EQ(vpi_release_handle(bitUse), 1);
  EXPECT_EQ(vpi_release_handle(bitPath), 1);
  EXPECT_EQ(vpi_release_handle(inputBit), 1);
  EXPECT_EQ(vpi_release_handle(outputBit), 1);
  EXPECT_EQ(vpi_release_handle(otherPath), 1);
  EXPECT_EQ(vpi_release_handle(sameInout), 1);
  EXPECT_EQ(vpi_release_handle(inout), 1);
  EXPECT_EQ(vpi_release_handle(other), 1);
  EXPECT_EQ(vpi_release_handle(input), 1);
  EXPECT_EQ(vpi_release_handle(output), 1);
  talos_rt_v1_context_destroy(runtime);
}

TEST(GeneratedDesignDatabase, ScopeOwnedStatementQueries) {
  const char *inputPath = std::getenv("TALOS_TEST_INPUT");
  ASSERT_NE(inputPath, nullptr) << "TALOS_TEST_INPUT is required";

  mlir::DialectRegistry registry;
  registry.insert<mlir::arith::ArithDialect, mlir::cf::ControlFlowDialect,
                  talos::schedule::ScheduleDialect,
                  talos::sim::TalosSimulationDialect>();
  mlir::MLIRContext context(registry);
  mlir::OwningOpRef<mlir::ModuleOp> module =
      mlir::parseSourceFile<mlir::ModuleOp>(inputPath, &context);
  ASSERT_TRUE(module) << "failed to parse " << inputPath;
  llvm::SmallVector<talos::sim::SimDesignOp> designs;
  module->walk(
      [&](talos::sim::SimDesignOp design) { designs.push_back(design); });
  ASSERT_EQ(designs.size(), 1u);

  talos::SimulationBytecodeOptions options;
  options.vpi = "read";
  mlir::FailureOr<talos::EncodedSimulationDesign> encoded =
      talos::encodeSimulationDesign(designs.front(), options);
  ASSERT_TRUE(mlir::succeeded(encoded));
  ASSERT_GE(encoded->bytecode.size(), 40u);
  uint64_t bytecodeChecksum = 0;
  for (unsigned byte = 0; byte != 8; ++byte)
    bytecodeChecksum |= uint64_t{encoded->bytecode[32 + byte]} << (byte * 8);
  const talos_rt_execution_descriptor_v1 execution{
      TALOS_RT_VERSION,
      encoded->executionFlags,
      0,
      encoded->bytecode.data(),
      encoded->bytecode.size(),
      encoded->designDatabase.data(),
      encoded->designDatabase.size(),
      encoded->stateBitCount,
      bytecodeChecksum,
      nullptr,
      0,
      0,
      0,
      nullptr,
      0,
      nullptr,
      0};
  ASSERT_EQ(talos_rt_v1_design_validate(&execution), TALOS_RT_OK);

  talos_rt_context *runtime = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&execution, &runtime),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(runtime, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(runtime), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(runtime), TALOS_RT_OK);

  PLI_BYTE8 topName[] = "top";
  PLI_BYTE8 generateName[] = "top.g";
  PLI_BYTE8 interfaceName[] = "iface";
  PLI_BYTE8 programName[] = "prog";
  vpiHandle top = vpi_handle_by_name(topName, nullptr);
  vpiHandle generated = vpi_handle_by_name(generateName, nullptr);
  vpiHandle interface = vpi_handle_by_name(interfaceName, nullptr);
  vpiHandle program = vpi_handle_by_name(programName, nullptr);
  ASSERT_NE(top, nullptr);
  ASSERT_NE(generated, nullptr);
  ASSERT_NE(interface, nullptr);
  ASSERT_NE(program, nullptr);
  EXPECT_EQ(vpi_get(vpiType, top), vpiModule);
  EXPECT_EQ(vpi_get(vpiType, generated), vpiGenScope);
  EXPECT_EQ(vpi_get(vpiType, interface), vpiInterface);
  EXPECT_EQ(vpi_get(vpiType, program), vpiProgram);

  vpiHandle topAssignments = vpi_iterate(vpiContAssign, top);
  ASSERT_NE(topAssignments, nullptr);
  vpiHandle directAssignment = vpi_scan(topAssignments);
  ASSERT_NE(directAssignment, nullptr);
  EXPECT_EQ(vpi_get(vpiType, directAssignment), vpiContAssign);
  EXPECT_STREQ(vpi_get_str(vpiFile, directAssignment), "scope_owned.sv");
  EXPECT_EQ(vpi_get(vpiLineNo, directAssignment), 10);
  vpiHandle vectorAssignment = vpi_scan(topAssignments);
  ASSERT_NE(vectorAssignment, nullptr);
  EXPECT_EQ(vpi_get(vpiType, vectorAssignment), vpiContAssign);
  EXPECT_EQ(vpi_get(vpiLineNo, vectorAssignment), 12);
  vpiHandle variableAssignment = vpi_scan(topAssignments);
  ASSERT_NE(variableAssignment, nullptr);
  EXPECT_EQ(vpi_get(vpiType, variableAssignment), vpiContAssign);
  EXPECT_EQ(vpi_get(vpiLineNo, variableAssignment), 13);
  EXPECT_EQ(vpi_scan(topAssignments), nullptr);

  PLI_BYTE8 lhsName[] = "top.direct_lhs";
  PLI_BYTE8 rhsName[] = "top.d";
  vpiHandle expectedLhs = vpi_handle_by_name(lhsName, nullptr);
  vpiHandle expectedRhs = vpi_handle_by_name(rhsName, nullptr);
  vpiHandle assignmentLhs = vpi_handle(vpiLhs, directAssignment);
  vpiHandle assignmentRhs = vpi_handle(vpiRhs, directAssignment);
  ASSERT_NE(expectedLhs, nullptr);
  ASSERT_NE(expectedRhs, nullptr);
  ASSERT_NE(assignmentLhs, nullptr);
  ASSERT_NE(assignmentRhs, nullptr);
  EXPECT_EQ(vpi_compare_objects(expectedLhs, assignmentLhs), 1);
  EXPECT_EQ(vpi_compare_objects(expectedRhs, assignmentRhs), 1);
  vpiHandle directSimNet = vpi_handle(vpiSimNet, assignmentLhs);
  ASSERT_NE(directSimNet, nullptr);
  EXPECT_EQ(vpi_compare_objects(assignmentLhs, directSimNet), 1);

  auto expectOnlyAssignment = [&](PLI_INT32 relation, vpiHandle source,
                                  vpiHandle expected) {
    vpiHandle iterator = vpi_iterate(relation, source);
    ASSERT_NE(iterator, nullptr) << "missing relation " << relation;
    vpiHandle target = vpi_scan(iterator);
    ASSERT_NE(target, nullptr) << "empty relation " << relation;
    EXPECT_EQ(vpi_compare_objects(expected, target), 1);
    EXPECT_EQ(vpi_scan(iterator), nullptr);
    EXPECT_EQ(vpi_release_handle(target), 1);
  };
  expectOnlyAssignment(vpiContAssign, assignmentLhs, directAssignment);
  expectOnlyAssignment(vpiDriver, assignmentLhs, directAssignment);
  expectOnlyAssignment(vpiLocalDriver, assignmentLhs, directAssignment);
  expectOnlyAssignment(vpiUse, assignmentLhs, directAssignment);
  expectOnlyAssignment(vpiLoad, assignmentRhs, directAssignment);
  expectOnlyAssignment(vpiLocalLoad, assignmentRhs, directAssignment);
  expectOnlyAssignment(vpiUse, assignmentRhs, directAssignment);

  PLI_BYTE8 vectorLhsName[] = "top.vector_lhs";
  PLI_BYTE8 vectorRhsName[] = "top.vector_rhs";
  vpiHandle expectedVectorLhs = vpi_handle_by_name(vectorLhsName, nullptr);
  vpiHandle expectedVectorRhs = vpi_handle_by_name(vectorRhsName, nullptr);
  vpiHandle vectorLhs = vpi_handle(vpiLhs, vectorAssignment);
  vpiHandle vectorRhs = vpi_handle(vpiRhs, vectorAssignment);
  ASSERT_NE(expectedVectorLhs, nullptr);
  ASSERT_NE(expectedVectorRhs, nullptr);
  ASSERT_NE(vectorLhs, nullptr);
  ASSERT_NE(vectorRhs, nullptr);
  EXPECT_EQ(vpi_compare_objects(expectedVectorLhs, vectorLhs), 1);
  EXPECT_EQ(vpi_compare_objects(expectedVectorRhs, vectorRhs), 1);
  // IEEE 1800-2023 37.16 limits vpiContAssign iteration to scalar nets and
  // bit-selects, while whole-vector driver/load iteration returns the driving
  // or loading assignment exactly once.
  EXPECT_EQ(vpi_iterate(vpiContAssign, vectorLhs), nullptr);
  expectOnlyAssignment(vpiDriver, vectorLhs, vectorAssignment);
  expectOnlyAssignment(vpiLocalDriver, vectorLhs, vectorAssignment);
  expectOnlyAssignment(vpiUse, vectorLhs, vectorAssignment);
  expectOnlyAssignment(vpiLoad, vectorRhs, vectorAssignment);
  expectOnlyAssignment(vpiLocalLoad, vectorRhs, vectorAssignment);
  expectOnlyAssignment(vpiUse, vectorRhs, vectorAssignment);

  PLI_BYTE8 variableLhsName[] = "top.variable_lhs";
  PLI_BYTE8 variableRhsName[] = "top.variable_rhs";
  vpiHandle expectedVariableLhs = vpi_handle_by_name(variableLhsName, nullptr);
  vpiHandle expectedVariableRhs = vpi_handle_by_name(variableRhsName, nullptr);
  vpiHandle variableLhs = vpi_handle(vpiLhs, variableAssignment);
  vpiHandle variableRhs = vpi_handle(vpiRhs, variableAssignment);
  ASSERT_NE(expectedVariableLhs, nullptr);
  ASSERT_NE(expectedVariableRhs, nullptr);
  ASSERT_NE(variableLhs, nullptr);
  ASSERT_NE(variableRhs, nullptr);
  EXPECT_EQ(vpi_compare_objects(expectedVariableLhs, variableLhs), 1);
  EXPECT_EQ(vpi_compare_objects(expectedVariableRhs, variableRhs), 1);
  expectOnlyAssignment(vpiContAssign, variableLhs, variableAssignment);
  expectOnlyAssignment(vpiDriver, variableLhs, variableAssignment);
  EXPECT_EQ(vpi_iterate(vpiLocalDriver, variableLhs), nullptr);
  expectOnlyAssignment(vpiUse, variableLhs, variableAssignment);
  expectOnlyAssignment(vpiLoad, variableRhs, variableAssignment);
  EXPECT_EQ(vpi_iterate(vpiLocalLoad, variableRhs), nullptr);
  expectOnlyAssignment(vpiUse, variableRhs, variableAssignment);

  vpiHandle topAliases = vpi_iterate(vpiAliasStmt, top);
  ASSERT_NE(topAliases, nullptr);
  std::array<vpiHandle, 3> directAliases{};
  std::unordered_map<std::string, unsigned> directAliasPairs;
  for (vpiHandle &alias : directAliases) {
    alias = vpi_scan(topAliases);
    ASSERT_NE(alias, nullptr);
    EXPECT_EQ(vpi_get(vpiType, alias), vpiAliasStmt);
    EXPECT_STREQ(vpi_get_str(vpiFile, alias), "scope_owned.sv");
    EXPECT_EQ(vpi_get(vpiLineNo, alias), 11);
    vpiHandle lhs = vpi_handle(vpiLhs, alias);
    vpiHandle rhs = vpi_handle(vpiRhs, alias);
    ASSERT_NE(lhs, nullptr);
    ASSERT_NE(rhs, nullptr);
    const char *lhsText = vpi_get_str(vpiFullName, lhs);
    ASSERT_NE(lhsText, nullptr);
    std::string lhsName(lhsText);
    const char *rhsText = vpi_get_str(vpiFullName, rhs);
    ASSERT_NE(rhsText, nullptr);
    ++directAliasPairs[lhsName + "=" + rhsText];
    EXPECT_EQ(vpi_release_handle(rhs), 1);
    EXPECT_EQ(vpi_release_handle(lhs), 1);
  }
  EXPECT_EQ(vpi_scan(topAliases), nullptr);
  EXPECT_EQ(directAliasPairs["top.a=top.d"], 1u);
  EXPECT_EQ(directAliasPairs["top.b=top.d"], 1u);
  EXPECT_EQ(directAliasPairs["top.c=top.d"], 1u);

  PLI_BYTE8 aliasAName[] = "top.a";
  PLI_BYTE8 aliasBName[] = "top.b";
  PLI_BYTE8 aliasCName[] = "top.c";
  PLI_BYTE8 aliasDName[] = "top.d";
  std::array<vpiHandle, 4> declaredAliases{
      vpi_handle_by_name(aliasAName, nullptr),
      vpi_handle_by_name(aliasBName, nullptr),
      vpi_handle_by_name(aliasCName, nullptr),
      vpi_handle_by_name(aliasDName, nullptr)};
  for (vpiHandle declared : declaredAliases)
    ASSERT_NE(declared, nullptr);
  for (size_t left = 0; left != declaredAliases.size(); ++left)
    for (size_t right = left + 1; right != declaredAliases.size(); ++right)
      EXPECT_EQ(
          vpi_compare_objects(declaredAliases[left], declaredAliases[right]),
          0);
  std::array<vpiHandle, 4> simulatedAliases{};
  for (size_t index = 0; index != declaredAliases.size(); ++index) {
    EXPECT_EQ(vpi_get(vpiResolvedNetType, declaredAliases[index]), vpiWire);
    simulatedAliases[index] = vpi_handle(vpiSimNet, declaredAliases[index]);
    ASSERT_NE(simulatedAliases[index], nullptr);
    EXPECT_EQ(
        vpi_compare_objects(declaredAliases.front(), simulatedAliases[index]),
        1);
    expectOnlyAssignment(vpiLoad, declaredAliases[index], directAssignment);
    expectOnlyAssignment(vpiLocalLoad, declaredAliases[index],
                         directAssignment);
    if (index + 1 != declaredAliases.size()) {
      EXPECT_EQ(vpi_iterate(vpiUse, declaredAliases[index]), nullptr);
    }
  }

  vpiHandle generatedAssignments = vpi_iterate(vpiContAssign, generated);
  ASSERT_NE(generatedAssignments, nullptr);
  vpiHandle generatedAssignment = vpi_scan(generatedAssignments);
  ASSERT_NE(generatedAssignment, nullptr);
  EXPECT_EQ(vpi_get(vpiType, generatedAssignment), vpiContAssign);
  EXPECT_EQ(vpi_get(vpiLineNo, generatedAssignment), 20);
  EXPECT_EQ(vpi_scan(generatedAssignments), nullptr);
  PLI_BYTE8 generatedAName[] = "top.g.a";
  PLI_BYTE8 generatedBName[] = "top.g.b";
  vpiHandle generatedA = vpi_handle_by_name(generatedAName, nullptr);
  vpiHandle generatedB = vpi_handle_by_name(generatedBName, nullptr);
  vpiHandle generatedAssignmentLhs = vpi_handle(vpiLhs, generatedAssignment);
  ASSERT_NE(generatedA, nullptr);
  ASSERT_NE(generatedB, nullptr);
  ASSERT_NE(generatedAssignmentLhs, nullptr);
  EXPECT_EQ(vpi_compare_objects(generatedA, generatedAssignmentLhs), 1);
  EXPECT_EQ(vpi_compare_objects(generatedA, generatedB), 0);
  expectOnlyAssignment(vpiContAssign, generatedB, generatedAssignment);
  expectOnlyAssignment(vpiDriver, generatedB, generatedAssignment);
  expectOnlyAssignment(vpiLocalDriver, generatedB, generatedAssignment);

  vpiHandle generatedAliases = vpi_iterate(vpiAliasStmt, generated);
  ASSERT_NE(generatedAliases, nullptr);
  vpiHandle generatedAlias = vpi_scan(generatedAliases);
  ASSERT_NE(generatedAlias, nullptr);
  EXPECT_EQ(vpi_get(vpiType, generatedAlias), vpiAliasStmt);
  EXPECT_EQ(vpi_get(vpiLineNo, generatedAlias), 21);
  EXPECT_EQ(vpi_scan(generatedAliases), nullptr);
  vpiHandle generatedAliasLhs = vpi_handle(vpiLhs, generatedAlias);
  vpiHandle generatedAliasRhs = vpi_handle(vpiRhs, generatedAlias);
  ASSERT_NE(generatedAliasLhs, nullptr);
  ASSERT_NE(generatedAliasRhs, nullptr);
  EXPECT_EQ(vpi_compare_objects(generatedA, generatedAliasLhs), 1);
  EXPECT_EQ(vpi_compare_objects(generatedB, generatedAliasRhs), 1);

  vpiHandle interfaceAssignments = vpi_iterate(vpiContAssign, interface);
  vpiHandle programAssignments = vpi_iterate(vpiContAssign, program);
  ASSERT_NE(interfaceAssignments, nullptr);
  ASSERT_NE(programAssignments, nullptr);
  vpiHandle interfaceAssignment = vpi_scan(interfaceAssignments);
  vpiHandle programAssignment = vpi_scan(programAssignments);
  ASSERT_NE(interfaceAssignment, nullptr);
  ASSERT_NE(programAssignment, nullptr);
  EXPECT_EQ(vpi_get(vpiLineNo, interfaceAssignment), 40);
  EXPECT_EQ(vpi_get(vpiLineNo, programAssignment), 50);
  EXPECT_EQ(vpi_scan(interfaceAssignments), nullptr);
  EXPECT_EQ(vpi_scan(programAssignments), nullptr);
  vpiHandle interfaceAssignmentInstance =
      vpi_handle(vpiInstance, interfaceAssignment);
  vpiHandle programAssignmentInstance =
      vpi_handle(vpiInstance, programAssignment);
  ASSERT_NE(interfaceAssignmentInstance, nullptr);
  ASSERT_NE(programAssignmentInstance, nullptr);
  EXPECT_EQ(vpi_compare_objects(interface, interfaceAssignmentInstance), 1);
  EXPECT_EQ(vpi_compare_objects(program, programAssignmentInstance), 1);

  vpiHandle directAssignmentModule = vpi_handle(vpiModule, directAssignment);
  vpiHandle generatedAssignmentModule =
      vpi_handle(vpiModule, generatedAssignment);
  vpiHandle directAliasInstance =
      vpi_handle(vpiInstance, directAliases.front());
  vpiHandle generatedAliasInstance = vpi_handle(vpiInstance, generatedAlias);
  ASSERT_NE(directAssignmentModule, nullptr);
  ASSERT_NE(generatedAssignmentModule, nullptr);
  ASSERT_NE(directAliasInstance, nullptr);
  ASSERT_NE(generatedAliasInstance, nullptr);
  EXPECT_EQ(vpi_compare_objects(top, directAssignmentModule), 1);
  EXPECT_EQ(vpi_compare_objects(top, generatedAssignmentModule), 1);
  EXPECT_EQ(vpi_compare_objects(top, directAliasInstance), 1);
  EXPECT_EQ(vpi_compare_objects(top, generatedAliasInstance), 1);

  EXPECT_EQ(vpi_release_handle(generatedAliasInstance), 1);
  EXPECT_EQ(vpi_release_handle(directAliasInstance), 1);
  EXPECT_EQ(vpi_release_handle(generatedAssignmentModule), 1);
  EXPECT_EQ(vpi_release_handle(directAssignmentModule), 1);
  EXPECT_EQ(vpi_release_handle(programAssignmentInstance), 1);
  EXPECT_EQ(vpi_release_handle(interfaceAssignmentInstance), 1);
  EXPECT_EQ(vpi_release_handle(programAssignment), 1);
  EXPECT_EQ(vpi_release_handle(interfaceAssignment), 1);
  EXPECT_EQ(vpi_release_handle(generatedAlias), 1);
  EXPECT_EQ(vpi_release_handle(generatedAliasRhs), 1);
  EXPECT_EQ(vpi_release_handle(generatedAliasLhs), 1);
  EXPECT_EQ(vpi_release_handle(generatedAssignmentLhs), 1);
  EXPECT_EQ(vpi_release_handle(generatedB), 1);
  EXPECT_EQ(vpi_release_handle(generatedA), 1);
  EXPECT_EQ(vpi_release_handle(generatedAssignment), 1);
  for (vpiHandle simulated : simulatedAliases)
    EXPECT_EQ(vpi_release_handle(simulated), 1);
  for (vpiHandle declared : declaredAliases)
    EXPECT_EQ(vpi_release_handle(declared), 1);
  for (vpiHandle alias : directAliases)
    EXPECT_EQ(vpi_release_handle(alias), 1);
  EXPECT_EQ(vpi_release_handle(vectorRhs), 1);
  EXPECT_EQ(vpi_release_handle(vectorLhs), 1);
  EXPECT_EQ(vpi_release_handle(expectedVectorRhs), 1);
  EXPECT_EQ(vpi_release_handle(expectedVectorLhs), 1);
  EXPECT_EQ(vpi_release_handle(vectorAssignment), 1);
  EXPECT_EQ(vpi_release_handle(variableRhs), 1);
  EXPECT_EQ(vpi_release_handle(variableLhs), 1);
  EXPECT_EQ(vpi_release_handle(expectedVariableRhs), 1);
  EXPECT_EQ(vpi_release_handle(expectedVariableLhs), 1);
  EXPECT_EQ(vpi_release_handle(variableAssignment), 1);
  EXPECT_EQ(vpi_release_handle(assignmentRhs), 1);
  EXPECT_EQ(vpi_release_handle(assignmentLhs), 1);
  EXPECT_EQ(vpi_release_handle(directSimNet), 1);
  EXPECT_EQ(vpi_release_handle(expectedRhs), 1);
  EXPECT_EQ(vpi_release_handle(expectedLhs), 1);
  EXPECT_EQ(vpi_release_handle(directAssignment), 1);
  EXPECT_EQ(vpi_release_handle(generated), 1);
  EXPECT_EQ(vpi_release_handle(program), 1);
  EXPECT_EQ(vpi_release_handle(interface), 1);
  EXPECT_EQ(vpi_release_handle(top), 1);
  talos_rt_v1_context_destroy(runtime);
}

TEST(GeneratedDesignDatabase, NetIdentityQueries) {
  const char *inputPath = std::getenv("TALOS_TEST_INPUT");
  ASSERT_NE(inputPath, nullptr) << "TALOS_TEST_INPUT is required";
  const bool aliasShape = std::getenv("TALOS_TEST_ALIAS_SHAPE") != nullptr;

  mlir::DialectRegistry registry;
  registry.insert<mlir::arith::ArithDialect, mlir::cf::ControlFlowDialect,
                  talos::schedule::ScheduleDialect,
                  talos::sim::TalosSimulationDialect>();
  mlir::MLIRContext context(registry);
  mlir::OwningOpRef<mlir::ModuleOp> module =
      mlir::parseSourceFile<mlir::ModuleOp>(inputPath, &context);
  ASSERT_TRUE(module) << "failed to parse " << inputPath;
  llvm::SmallVector<talos::sim::SimDesignOp> designs;
  module->walk(
      [&](talos::sim::SimDesignOp design) { designs.push_back(design); });
  ASSERT_EQ(designs.size(), 1u);

  talos::SimulationBytecodeOptions options;
  options.vpi = "read";
  mlir::FailureOr<talos::EncodedSimulationDesign> encoded =
      talos::encodeSimulationDesign(designs.front(), options);
  ASSERT_TRUE(mlir::succeeded(encoded));
  ASSERT_GE(encoded->bytecode.size(), 40u);
  uint64_t bytecodeChecksum = 0;
  for (unsigned byte = 0; byte != 8; ++byte)
    bytecodeChecksum |= uint64_t{encoded->bytecode[32 + byte]} << (byte * 8);
  const talos_rt_execution_descriptor_v1 execution{
      TALOS_RT_VERSION,
      encoded->executionFlags,
      0,
      encoded->bytecode.data(),
      encoded->bytecode.size(),
      encoded->designDatabase.data(),
      encoded->designDatabase.size(),
      encoded->stateBitCount,
      bytecodeChecksum,
      nullptr,
      0,
      0,
      0,
      nullptr,
      0,
      nullptr,
      0};
  ASSERT_EQ(talos_rt_v1_design_validate(&execution), TALOS_RT_OK);

  talos_rt_context *runtime = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&execution, &runtime),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(runtime, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(runtime), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(runtime), TALOS_RT_OK);

  std::string physicalName = aliasShape ? "top.a" : "top.uniform";
  std::string aliasName = aliasShape ? "top.b" : "top.uniform_alias";
  vpiHandle physical = vpi_handle_by_name(
      reinterpret_cast<PLI_BYTE8 *>(physicalName.data()), nullptr);
  vpiHandle alias = vpi_handle_by_name(
      reinterpret_cast<PLI_BYTE8 *>(aliasName.data()), nullptr);
  ASSERT_NE(physical, nullptr);
  ASSERT_NE(alias, nullptr);
  EXPECT_EQ(vpi_compare_objects(physical, alias), 0);
  EXPECT_EQ(vpi_get(vpiType, physical), vpiNet);
  EXPECT_EQ(vpi_get(vpiType, alias), vpiNet);
  EXPECT_EQ(vpi_get(vpiSize, alias), 4);
  EXPECT_EQ(vpi_get(vpiResolvedNetType, physical), vpiWire);
  EXPECT_EQ(vpi_get(vpiResolvedNetType, alias), vpiWire);

  talos_rt_design_cursor_v1 physicalCursor{};
  ASSERT_EQ(talos_rt_v1_design_lookup(
                &execution,
                reinterpret_cast<const uint8_t *>(physicalName.data()),
                physicalName.size(), &physicalCursor),
            TALOS_RT_OK);
  uint64_t stateOffset = 0;
  ASSERT_EQ(
      talos_rt_design_state_offset(runtime, physicalCursor, 0, &stateOffset),
      TALOS_RT_OK);
  for (uint64_t bit = 0; bit != 4; ++bit) {
    const uint64_t absolute = stateOffset + bit;
    const uint64_t mask = uint64_t{1} << (absolute % 64);
    if ((UINT64_C(0xa) & (uint64_t{1} << bit)) != 0)
      runtime->stateValue[absolute / 64] |= mask;
    else
      runtime->stateValue[absolute / 64] &= ~mask;
    runtime->stateUnknown[absolute / 64] &= ~mask;
  }
  s_vpi_value wholeValue{};
  wholeValue.format = vpiBinStrVal;
  vpi_get_value(physical, &wholeValue);
  ASSERT_NE(wholeValue.value.str, nullptr);
  std::string physicalValue(wholeValue.value.str);
  wholeValue = {};
  wholeValue.format = vpiBinStrVal;
  vpi_get_value(alias, &wholeValue);
  ASSERT_NE(wholeValue.value.str, nullptr);
  EXPECT_EQ(physicalValue, "1010");
  EXPECT_STREQ(wholeValue.value.str, physicalValue.c_str());

  auto expectDelays = [](vpiHandle net) {
    std::array<s_vpi_time, 3> values{};
    s_vpi_delay delays{};
    delays.da = values.data();
    delays.no_of_delays = 3;
    delays.time_type = vpiSimTime;
    vpi_get_delays(net, &delays);
    EXPECT_EQ(vpi_chk_error(nullptr), 0);
    EXPECT_EQ(values[0].low, 7u);
    EXPECT_EQ(values[1].low, 11u);
    EXPECT_EQ(values[2].low, 13u);
    for (const s_vpi_time &value : values) {
      EXPECT_EQ(value.type, vpiSimTime);
      EXPECT_EQ(value.high, 0u);
    }
  };
  if (!aliasShape) {
    expectDelays(physical);
    expectDelays(alias);
  }

  vpiHandle physicalSimNet = vpi_handle(vpiSimNet, physical);
  vpiHandle aliasSimNet = vpi_handle(vpiSimNet, alias);
  ASSERT_NE(physicalSimNet, nullptr);
  ASSERT_NE(aliasSimNet, nullptr);
  EXPECT_EQ(vpi_compare_objects(physical, physicalSimNet), 1);
  EXPECT_EQ(vpi_compare_objects(physical, aliasSimNet), 1);

  std::array<vpiHandle, 4> aliasBits{};
  std::array<vpiHandle, 4> physicalBits{};
  std::array<vpiHandle, 4> simulatedAliasBits{};
  std::array<vpiHandle, 4> simulatedPhysicalBits{};
  for (int index = 0; index != 4; ++index) {
    aliasBits[index] = vpi_handle_by_index(alias, index);
    physicalBits[index] = vpi_handle_by_index(physical, 3 - index);
    ASSERT_NE(aliasBits[index], nullptr);
    ASSERT_NE(physicalBits[index], nullptr);
    simulatedAliasBits[index] = vpi_handle(vpiSimNet, aliasBits[index]);
    simulatedPhysicalBits[index] = vpi_handle(vpiSimNet, physicalBits[index]);
    ASSERT_NE(simulatedAliasBits[index], nullptr);
    ASSERT_NE(simulatedPhysicalBits[index], nullptr);
    EXPECT_EQ(vpi_get(vpiType, simulatedAliasBits[index]), vpiNetBit);
    EXPECT_EQ(vpi_compare_objects(simulatedAliasBits[index],
                                  simulatedPhysicalBits[index]),
              1);
  }
  for (int index = 0; index != 3; ++index)
    EXPECT_EQ(vpi_compare_objects(simulatedAliasBits[index],
                                  simulatedPhysicalBits[index + 1]),
              0);
  for (int index = 0; index != 4; ++index) {
    s_vpi_value aliasValue{};
    aliasValue.format = vpiScalarVal;
    vpi_get_value(aliasBits[index], &aliasValue);
    s_vpi_value physicalValue{};
    physicalValue.format = vpiScalarVal;
    vpi_get_value(physicalBits[index], &physicalValue);
    EXPECT_EQ(aliasValue.value.scalar, physicalValue.value.scalar);
    if (index != 3) {
      s_vpi_value mismatchedValue{};
      mismatchedValue.format = vpiScalarVal;
      vpi_get_value(physicalBits[index + 1], &mismatchedValue);
      EXPECT_NE(aliasValue.value.scalar, mismatchedValue.value.scalar);
    }
  }
  vpiHandle simulatedIndex = vpi_handle(vpiIndex, simulatedAliasBits[0]);
  ASSERT_NE(simulatedIndex, nullptr);
  s_vpi_value indexValue{};
  indexValue.format = vpiIntVal;
  vpi_get_value(simulatedIndex, &indexValue);
  EXPECT_EQ(indexValue.value.integer, 3);
  vpiHandle simulatedBitParent = vpi_handle(vpiParent, simulatedAliasBits[0]);
  ASSERT_NE(simulatedBitParent, nullptr);
  EXPECT_EQ(vpi_compare_objects(physical, simulatedBitParent), 1);

  vpiHandle netScope = nullptr;
  if (aliasShape) {
    PLI_BYTE8 topName[] = "top";
    netScope = vpi_handle_by_name(topName, nullptr);
    ASSERT_NE(netScope, nullptr);
  }
  vpiHandle aliasTypespec = vpi_handle(vpiTypespec, alias);
  ASSERT_NE(aliasTypespec, nullptr);
  EXPECT_EQ(vpi_get(vpiType, aliasTypespec), vpiLogicTypespec);
  vpiHandle typedefAlias = nullptr;
  vpiHandle declaredTypedef = nullptr;
  if (aliasShape) {
    typedefAlias = vpi_handle(vpiTypedefAlias, aliasTypespec);
    ASSERT_NE(typedefAlias, nullptr);
    EXPECT_EQ(vpi_get(vpiType, typedefAlias), vpiLogicTypespec);
    vpiHandle typedefs = vpi_iterate(vpiTypedef, netScope);
    ASSERT_NE(typedefs, nullptr);
    declaredTypedef = vpi_scan(typedefs);
    ASSERT_NE(declaredTypedef, nullptr);
    EXPECT_EQ(vpi_scan(typedefs), nullptr);
    EXPECT_EQ(vpi_compare_objects(aliasTypespec, declaredTypedef), 1);
    EXPECT_EQ(vpi_compare_objects(typedefAlias, declaredTypedef), 0);
  }
  vpiHandle aliasLeft = vpi_handle(vpiLeftRange, alias);
  vpiHandle aliasRight = vpi_handle(vpiRightRange, alias);
  ASSERT_NE(aliasLeft, nullptr);
  ASSERT_NE(aliasRight, nullptr);
  indexValue = {};
  indexValue.format = vpiIntVal;
  vpi_get_value(aliasLeft, &indexValue);
  EXPECT_EQ(indexValue.value.integer, 0);
  indexValue = {};
  indexValue.format = vpiIntVal;
  vpi_get_value(aliasRight, &indexValue);
  EXPECT_EQ(indexValue.value.integer, 3);

  std::unordered_map<std::string, unsigned> netNames;
  vpiHandle nets = vpi_iterate(vpiNet, netScope);
  ASSERT_NE(nets, nullptr);
  while (vpiHandle net = vpi_scan(nets)) {
    const char *name = vpi_get_str(vpiFullName, net);
    ASSERT_NE(name, nullptr);
    ++netNames[name];
    EXPECT_EQ(vpi_release_handle(net), 1);
  }
  EXPECT_EQ(netNames[physicalName], 1u);
  EXPECT_EQ(netNames[aliasName], 1u);
  if (netScope) {
    EXPECT_EQ(vpi_release_handle(netScope), 1);
  }

  EXPECT_EQ(vpi_release_handle(aliasRight), 1);
  EXPECT_EQ(vpi_release_handle(aliasLeft), 1);
  if (declaredTypedef) {
    EXPECT_EQ(vpi_release_handle(declaredTypedef), 1);
  }
  if (typedefAlias) {
    EXPECT_EQ(vpi_release_handle(typedefAlias), 1);
  }
  EXPECT_EQ(vpi_release_handle(aliasTypespec), 1);
  EXPECT_EQ(vpi_release_handle(simulatedBitParent), 1);
  EXPECT_EQ(vpi_release_handle(simulatedIndex), 1);
  for (vpiHandle bit : simulatedPhysicalBits)
    EXPECT_EQ(vpi_release_handle(bit), 1);
  for (vpiHandle bit : simulatedAliasBits)
    EXPECT_EQ(vpi_release_handle(bit), 1);
  for (vpiHandle bit : physicalBits)
    EXPECT_EQ(vpi_release_handle(bit), 1);
  for (vpiHandle bit : aliasBits)
    EXPECT_EQ(vpi_release_handle(bit), 1);
  EXPECT_EQ(vpi_release_handle(aliasSimNet), 1);
  EXPECT_EQ(vpi_release_handle(physicalSimNet), 1);
  EXPECT_EQ(vpi_release_handle(alias), 1);
  EXPECT_EQ(vpi_release_handle(physical), 1);
  talos_rt_v1_context_destroy(runtime);
}

TEST(GeneratedDesignDatabase, ClassSpecializationBindings) {
  const char *inputPath = std::getenv("TALOS_TEST_INPUT");
  ASSERT_NE(inputPath, nullptr);
  mlir::DialectRegistry registry;
  registry.insert<mlir::arith::ArithDialect, mlir::cf::ControlFlowDialect,
                  talos::schedule::ScheduleDialect,
                  talos::sim::TalosSimulationDialect>();
  mlir::MLIRContext context(registry);
  auto module = mlir::parseSourceFile<mlir::ModuleOp>(inputPath, &context);
  ASSERT_TRUE(module);
  auto design = *module->getOps<talos::sim::SimDesignOp>().begin();
  talos::SimulationBytecodeOptions options;
  options.vpi = "read";
  auto encoded = talos::encodeSimulationDesign(design, options);
  ASSERT_TRUE(mlir::succeeded(encoded));
  uint64_t bytecodeChecksum = 0;
  for (unsigned byte = 0; byte != 8; ++byte)
    bytecodeChecksum |= uint64_t{encoded->bytecode[32 + byte]} << (byte * 8);
  talos_rt_execution_descriptor_v1 execution{TALOS_RT_VERSION,
                                             encoded->executionFlags,
                                             0,
                                             encoded->bytecode.data(),
                                             encoded->bytecode.size(),
                                             encoded->designDatabase.data(),
                                             encoded->designDatabase.size(),
                                             encoded->stateBitCount,
                                             bytecodeChecksum,
                                             nullptr,
                                             0,
                                             0,
                                             0,
                                             nullptr,
                                             0,
                                             nullptr,
                                             0};
  ASSERT_EQ(talos_rt_v1_design_validate(&execution), TALOS_RT_OK);
  talos_rt_context *runtime = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&execution, &runtime),
            TALOS_RT_OK);
  auto lookup = [&](const char *name) {
    talos_rt_design_cursor_v1 cursor{};
    EXPECT_EQ(talos_rt_cached_design_lookup(
                  runtime, reinterpret_cast<const uint8_t *>(name),
                  std::strlen(name), &cursor),
              TALOS_RT_OK);
    return cursor;
  };
  talos_rt_design_cursor_v1 one{}, two{};
  ASSERT_EQ(talos_rt_cached_vpi_class_typespec(runtime, 1, &one), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_cached_vpi_class_typespec(runtime, 2, &two), TALOS_RT_OK);
  auto lexical = lookup("top.Generic");
  EXPECT_NE(one.offset, two.offset);
  talos_rt_design_cursor_v1 result{};
  EXPECT_EQ(talos_rt_cached_vpi_class_typespec(runtime, 1, &result),
            TALOS_RT_OK);
  EXPECT_EQ(result.offset, one.offset);
  EXPECT_EQ(talos_rt_cached_vpi_class_typespec(runtime, 2, &result),
            TALOS_RT_OK);
  EXPECT_EQ(result.offset, two.offset);
  EXPECT_EQ(talos_rt_cached_vpi_class_typespec(runtime, 3, &result),
            TALOS_RT_EOF);
  EXPECT_EQ(result.offset, 0u);
  EXPECT_EQ(talos_rt_cached_vpi_class_typespec(runtime, 1, nullptr),
            TALOS_RT_INVALID_ARGUMENT);
  const talos_rt_design_cursor_v1 sources[] = {lookup("top.obj"),
                                               lookup("top.Alias"), one, two};
  for (unsigned index = 0; index != 4; ++index) {
    talos_rt_design_cursor_v1 semantic{};
    ASSERT_EQ(talos_rt_cached_design_semantic_root(runtime, sources[index],
                                                   &semantic),
              TALOS_RT_OK);
    ASSERT_EQ(
        talos_rt_cached_vpi_semantic_class_typespec(runtime, semantic, &result),
        TALOS_RT_OK);
    EXPECT_EQ(result.offset, index == 3 ? two.offset : one.offset);
    talos_rt_design_semantic_type_info_v1 info{};
    ASSERT_EQ(
        talos_rt_cached_design_semantic_type_info(runtime, semantic, &info),
        TALOS_RT_OK);
    EXPECT_EQ(info.identity_target.offset, lexical.offset);
  }
  for (unsigned index = 0; index != 2; ++index) {
    const uint8_t *name = nullptr;
    uint64_t size = 0;
    ASSERT_EQ(
        talos_rt_cached_design_name(runtime, index ? two : one, &name, &size),
        TALOS_RT_OK);
    EXPECT_EQ(std::string(reinterpret_cast<const char *>(name), size),
              index ? "top.Generic$two" : "top.Generic$one");
  }
  EXPECT_EQ(talos_rt_cached_vpi_semantic_class_typespec(runtime, {}, &result),
            TALOS_RT_INVALID_HANDLE);
  talos_rt_v1_context_destroy(runtime);

  HeaderView header(encoded->designDatabase.data());
  SemanticDirectoryView directory(encoded->designDatabase.data() +
                                  header.getReserved());
  ASSERT_EQ(directory.getClassTypeBindingCount(), 2u);
  ASSERT_EQ(directory.getSemanticClassBindingCount(), 3u);
  const uint64_t classOffset = directory.getClassTypeBindingOffset();
  const uint64_t semanticOffset = directory.getSemanticClassBindingOffset();
  const ClassTypeBindingView first(encoded->designDatabase.data() +
                                   classOffset);
  const SemanticClassBindingView firstSemantic(encoded->designDatabase.data() +
                                               semanticOffset);
  uint64_t aliasBindingOffset = UINT64_MAX;
  for (uint64_t index = 0; index != directory.getSemanticClassBindingCount();
       ++index) {
    uint64_t offset = semanticOffset + index * SemanticClassBindingLayout.size;
    SemanticClassBindingView binding(encoded->designDatabase.data() + offset);
    SemanticTypeView type(encoded->designDatabase.data() +
                          directory.getSemanticTypeOffset() +
                          binding.getSemanticType() * SemanticTypeLayout.size);
    if (type.getAliasObjectIndexAndTable() != UINT32_MAX)
      aliasBindingOffset = offset;
  }
  ASSERT_NE(aliasBindingOffset, UINT64_MAX);
  auto expectRejected = [&](std::vector<uint8_t> image) {
    put64(image, field::HeaderChecksum, imageChecksum(image));
    execution.design_database = image.data();
    execution.design_database_size = image.size();
    EXPECT_EQ(talos_rt_v1_design_validate(&execution), TALOS_RT_INVALID_DESIGN);
  };
  auto original = [&] {
    return std::vector<uint8_t>(encoded->designDatabase.begin(),
                                encoded->designDatabase.end());
  };
  auto malformed = original();
  ClassTypeBindingWriter(malformed.data() + classOffset).setClassID(0);
  expectRejected(malformed);
  malformed = original();
  ClassTypeBindingWriter(malformed.data() + classOffset +
                         ClassTypeBindingLayout.size)
      .setClassID(first.getClassID());
  expectRejected(malformed);
  malformed = original();
  ClassTypeBindingWriter(malformed.data() + classOffset)
      .setTypespecIndexAndTable(UINT32_MAX);
  expectRejected(malformed);
  malformed = original();
  ClassTypeBindingWriter(malformed.data() + classOffset +
                         ClassTypeBindingLayout.size)
      .setTypespecIndexAndTable(first.getTypespecIndexAndTable());
  expectRejected(malformed);
  malformed = original();
  SemanticClassBindingWriter(malformed.data() + semanticOffset)
      .setSemanticType(UINT32_MAX);
  expectRejected(malformed);
  malformed = original();
  SemanticClassBindingWriter(malformed.data() + semanticOffset)
      .setTypespecIndexAndTable(UINT32_MAX);
  expectRejected(malformed);
  malformed = original();
  SemanticClassBindingWriter(malformed.data() + semanticOffset +
                             SemanticClassBindingLayout.size)
      .setSemanticType(firstSemantic.getSemanticType());
  expectRejected(malformed);
  malformed = original();
  // An alias must retain its specialization even when a sibling specialization
  // shares the same lexical class definition.
  ClassTypeBindingView second(encoded->designDatabase.data() + classOffset +
                              ClassTypeBindingLayout.size);
  SemanticClassBindingWriter(malformed.data() + aliasBindingOffset)
      .setTypespecIndexAndTable(second.getTypespecIndexAndTable());
  expectRejected(malformed);
  malformed = original();
  SemanticDirectoryWriter(malformed.data() + header.getReserved())
      .setSemanticClassBindingCount(0);
  expectRejected(malformed);
  malformed = original();
  SemanticDirectoryWriter(malformed.data() + header.getReserved())
      .setClassTypeBindingOffset(directory.getSemanticTypeOffset());
  expectRejected(malformed);
}

TEST(GeneratedDesignDatabase, LiveClassObjectTypes) {
  const char *inputPath = std::getenv("TALOS_TEST_INPUT");
  ASSERT_NE(inputPath, nullptr);
  mlir::DialectRegistry registry;
  registry.insert<mlir::arith::ArithDialect, mlir::cf::ControlFlowDialect,
                  talos::schedule::ScheduleDialect,
                  talos::sim::TalosSimulationDialect>();
  mlir::MLIRContext context(registry);
  auto module = mlir::parseSourceFile<mlir::ModuleOp>(inputPath, &context);
  ASSERT_TRUE(module);
  auto design = *module->getOps<talos::sim::SimDesignOp>().begin();
  talos::SimulationBytecodeOptions options;
  options.vpi = "full";
  auto encoded = talos::encodeSimulationDesign(design, options);
  ASSERT_TRUE(mlir::succeeded(encoded));
  uint64_t bytecodeChecksum = 0;
  for (unsigned byte = 0; byte != 8; ++byte)
    bytecodeChecksum |= uint64_t{encoded->bytecode[32 + byte]} << (byte * 8);
  const talos_rt_execution_descriptor_v1 execution{
      TALOS_RT_VERSION,
      encoded->executionFlags,
      0,
      encoded->bytecode.data(),
      encoded->bytecode.size(),
      encoded->designDatabase.data(),
      encoded->designDatabase.size(),
      encoded->stateBitCount,
      bytecodeChecksum,
      nullptr,
      0,
      0,
      0,
      nullptr,
      0,
      nullptr,
      0};
  ASSERT_EQ(talos_rt_v1_design_validate(&execution), TALOS_RT_OK);
  talos_rt_context *runtime = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&execution, &runtime),
            TALOS_RT_OK);
  talos_rt_gc_lane_v1 *lane = nullptr;
  ASSERT_EQ(talos_rt_v1_gc_lane_create(runtime, &lane), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_lane_enter(lane), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(runtime, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(runtime), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(runtime), TALOS_RT_OK);

  char variableName[] = "top.obj";
  char baseName[] = "top.Base";
  char derivedName[] = "top.Derived";
  char hiddenName[] = "top.Hidden";
  vpiHandle variable = vpi_handle_by_name(variableName, nullptr);
  vpiHandle baseDefinition = vpi_handle_by_name(baseName, nullptr);
  vpiHandle derivedDefinition = vpi_handle_by_name(derivedName, nullptr);
  vpiHandle hiddenDefinition = vpi_handle_by_name(hiddenName, nullptr);
  ASSERT_NE(variable, nullptr);
  ASSERT_NE(baseDefinition, nullptr);
  ASSERT_NE(derivedDefinition, nullptr);
  ASSERT_NE(hiddenDefinition, nullptr);
  auto specialization = [](vpiHandle definition) {
    vpiHandle iterator = vpi_iterate(vpiClassTypespec, definition);
    EXPECT_NE(iterator, nullptr);
    vpiHandle type = iterator ? vpi_scan(iterator) : nullptr;
    EXPECT_NE(type, nullptr);
    if (iterator) {
      EXPECT_EQ(vpi_scan(iterator), nullptr);
    }
    return type;
  };
  vpiHandle baseType = specialization(baseDefinition);
  vpiHandle derivedType = specialization(derivedDefinition);
  ASSERT_NE(baseType, nullptr);
  ASSERT_NE(derivedType, nullptr);
  EXPECT_EQ(vpi_get(vpiIsProtected, hiddenDefinition), 1);
  EXPECT_EQ(vpi_iterate(vpiClassTypespec, hiddenDefinition), nullptr);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
  vpiHandle declaredType = vpi_handle(vpiClassTypespec, variable);
  ASSERT_NE(declaredType, nullptr);
  EXPECT_EQ(vpi_compare_objects(declaredType, baseType), 1);
  EXPECT_EQ(vpi_handle(vpiClassObj, variable), nullptr);
  EXPECT_EQ(vpi_get64(vpiObjId, variable), 0);
  EXPECT_EQ(vpi_chk_error(nullptr), 0);

  const char debugName[] = "same_display_name";
  talos_rt_class_descriptor_v1 baseDescriptor{};
  baseDescriptor.version = TALOS_RT_VERSION;
  baseDescriptor.class_id = 1;
  baseDescriptor.instance_size = sizeof(void *);
  baseDescriptor.instance_alignment = alignof(void *);
  baseDescriptor.debug_name = debugName;
  baseDescriptor.debug_name_size = sizeof(debugName) - 1;
  talos_rt_class_descriptor_v1 derivedDescriptor = baseDescriptor;
  derivedDescriptor.class_id = 2;
  derivedDescriptor.base = &baseDescriptor;
  talos_rt_class_descriptor_v1 hiddenDescriptor = derivedDescriptor;
  hiddenDescriptor.class_id = 3;
  ASSERT_EQ(talos_rt_v1_class_register(runtime, &baseDescriptor), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_class_register(runtime, &derivedDescriptor),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_class_register(runtime, &hiddenDescriptor),
            TALOS_RT_OK);
  talos_rt_design_cursor_v1 variableCursor{};
  ASSERT_EQ(talos_rt_cached_design_lookup(
                runtime, reinterpret_cast<const uint8_t *>(variableName),
                std::strlen(variableName), &variableCursor),
            TALOS_RT_OK);
  for (unsigned index = 0; index != 2; ++index) {
    const auto *descriptor = index ? &hiddenDescriptor : &derivedDescriptor;
    talos_rt_object_v1 *object = nullptr;
    ASSERT_EQ(talos_rt_v1_object_allocate(lane, descriptor, &object),
              TALOS_RT_OK);
    talos_rt_gc_root_v1 root{};
    ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &root, &object), TALOS_RT_OK);
    uint64_t word = talos_rt_managed_word_from_object(object);
    ASSERT_EQ(
        talos_rt_v1_design_write(runtime, variableCursor, &word, nullptr, 64),
        TALOS_RT_OK);
    vpiHandle objectHandle = vpi_handle(vpiClassObj, variable);
    vpiHandle aliasHandle = vpi_handle(vpiClassObj, variable);
    ASSERT_NE(objectHandle, nullptr);
    ASSERT_NE(aliasHandle, nullptr);
    EXPECT_EQ(vpi_get(vpiType, objectHandle), vpiClassObj);
    EXPECT_EQ(vpi_get(vpiIsProtected, objectHandle), index ? 1 : 0);
    EXPECT_EQ(vpi_compare_objects(objectHandle, aliasHandle), 1);
    EXPECT_EQ(vpi_compare_objects(objectHandle, variable), 0);
    vpiHandle stillDeclaredType = vpi_handle(vpiClassTypespec, variable);
    ASSERT_NE(stillDeclaredType, nullptr);
    EXPECT_EQ(vpi_compare_objects(stillDeclaredType, baseType), 1);
    EXPECT_EQ(vpi_get64(vpiObjId, variable),
              static_cast<PLI_INT64>(talos_rt_v1_object_id(object)));
    vpiHandle actualType = nullptr;
    vpiHandle definition = nullptr;
    vpiHandle extends = nullptr;
    if (index) {
      EXPECT_EQ(vpi_get64(vpiObjId, objectHandle), vpiUndefined);
      EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
      EXPECT_EQ(vpi_handle(vpiClassTypespec, objectHandle), nullptr);
      EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
    } else {
      EXPECT_EQ(vpi_get64(vpiObjId, objectHandle),
                static_cast<PLI_INT64>(talos_rt_v1_object_id(object)));
      actualType = vpi_handle(vpiClassTypespec, objectHandle);
      ASSERT_NE(actualType, nullptr);
      EXPECT_EQ(vpi_compare_objects(actualType, derivedType), 1);
      EXPECT_EQ(vpi_compare_objects(actualType, baseType), 0);
      definition = vpi_handle(vpiClassDefn, actualType);
      extends = vpi_handle(vpiExtends, actualType);
      ASSERT_NE(definition, nullptr);
      ASSERT_NE(extends, nullptr);
      EXPECT_EQ(vpi_compare_objects(definition, derivedDefinition), 1);
      EXPECT_EQ(vpi_compare_objects(extends, baseType), 1);
    }
    EXPECT_EQ(vpi_release_handle(objectHandle), 1);
    word = 0;
    ASSERT_EQ(
        talos_rt_v1_design_write(runtime, variableCursor, &word, nullptr, 64),
        TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_gc_root_pop(lane, &root), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_gc_collect(lane), TALOS_RT_OK);
    EXPECT_EQ(vpi_get(vpiType, aliasHandle), vpiUndefined);
    EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
    if (actualType) {
      // Type handles refer to static design metadata and outlive instances.
      EXPECT_EQ(vpi_get(vpiType, actualType), vpiClassTypespec);
      EXPECT_EQ(vpi_compare_objects(actualType, derivedType), 1);
      EXPECT_EQ(vpi_release_handle(definition), 1);
      EXPECT_EQ(vpi_release_handle(extends), 1);
      EXPECT_EQ(vpi_release_handle(actualType), 1);
    }
    EXPECT_EQ(vpi_release_handle(stillDeclaredType), 1);
    EXPECT_EQ(vpi_chk_error(nullptr), 0);
  }
  for (vpiHandle handle :
       {variable, baseDefinition, derivedDefinition, hiddenDefinition, baseType,
        derivedType, declaredType})
    EXPECT_EQ(vpi_release_handle(handle), 1);
  ASSERT_EQ(talos_rt_v1_gc_lane_leave(lane), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_lane_destroy(lane), TALOS_RT_OK);
  talos_rt_v1_context_destroy(runtime);
}

TEST(GeneratedDesignDatabase, ClassConstraints) {
  const char *inputPath = std::getenv("TALOS_TEST_INPUT");
  ASSERT_NE(inputPath, nullptr);
  mlir::DialectRegistry registry;
  registry.insert<mlir::arith::ArithDialect, mlir::cf::ControlFlowDialect,
                  talos::schedule::ScheduleDialect,
                  talos::sim::TalosSimulationDialect>();
  mlir::MLIRContext context(registry);
  auto module = mlir::parseSourceFile<mlir::ModuleOp>(inputPath, &context);
  ASSERT_TRUE(module);
  auto design = *module->getOps<talos::sim::SimDesignOp>().begin();
  talos::SimulationBytecodeOptions options;
  options.vpi = "read";
  auto encoded = talos::encodeSimulationDesign(design, options);
  ASSERT_TRUE(mlir::succeeded(encoded));
  uint64_t bytecodeChecksum = 0;
  for (unsigned byte = 0; byte != 8; ++byte)
    bytecodeChecksum |= uint64_t{encoded->bytecode[32 + byte]} << (byte * 8);
  talos_rt_execution_descriptor_v1 execution{TALOS_RT_VERSION,
                                             encoded->executionFlags,
                                             0,
                                             encoded->bytecode.data(),
                                             encoded->bytecode.size(),
                                             encoded->designDatabase.data(),
                                             encoded->designDatabase.size(),
                                             encoded->stateBitCount,
                                             bytecodeChecksum,
                                             nullptr,
                                             0,
                                             0,
                                             0,
                                             nullptr,
                                             0,
                                             nullptr,
                                             0};
  ASSERT_EQ(talos_rt_v1_design_validate(&execution), TALOS_RT_OK);
  talos_rt_context *runtime = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&execution, &runtime),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(runtime, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(runtime), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(runtime), TALOS_RT_OK);
  struct ExpectedConstraint {
    const char *name;
    bool automatic;
    int access;
  };
  auto checkConstraints = [&](vpiHandle owner, std::string_view className,
                              const std::vector<ExpectedConstraint> &expected) {
    vpiHandle iterator = vpi_iterate(vpiConstraint, owner);
    ASSERT_NE(iterator, nullptr);
    vpiHandle use = vpi_handle(vpiUse, iterator);
    ASSERT_NE(use, nullptr);
    EXPECT_EQ(vpi_compare_objects(use, owner), 1);
    EXPECT_EQ(vpi_free_object(use), 1);
    for (const auto &entry : expected) {
      vpiHandle constraint = vpi_scan(iterator);
      ASSERT_NE(constraint, nullptr);
      EXPECT_EQ(vpi_get(vpiType, constraint), vpiConstraint);
      EXPECT_STREQ(vpi_get_str(vpiName, constraint), entry.name);
      std::string fullName =
          "$unit::" + std::string(className) + "::" + entry.name;
      EXPECT_STREQ(vpi_get_str(vpiFullName, constraint), fullName.c_str());
      EXPECT_EQ(vpi_get(vpiAutomatic, constraint), entry.automatic);
      EXPECT_EQ(vpi_get(vpiAccessType, constraint), entry.access);
      EXPECT_EQ(vpi_free_object(constraint), 1);
    }
    EXPECT_EQ(vpi_scan(iterator), nullptr);
  };
  const std::vector<ExpectedConstraint> baseConstraints{
      {"z_first", true, 0},
      {"external", true, vpiExternAcc},
      {"a_shared", false, 0},
      {"required", true, 0}};
  const std::vector<ExpectedConstraint> derivedConstraints{
      {"own", true, 0}, {"required", true, 0}};
  vpiHandle baseTypespec = nullptr;
  for (const char *name : {"Base", "Derived", "Generic"}) {
    std::string lookupName(name);
    vpiHandle definition = talos::test::findVPIUnitMember(vpiClassDefn, name);
    ASSERT_NE(definition, nullptr);
    vpiHandle iterator = vpi_iterate(vpiClassTypespec, definition);
    ASSERT_NE(iterator, nullptr);
    vpiHandle specialization = vpi_scan(iterator);
    ASSERT_NE(specialization, nullptr);
    EXPECT_EQ(vpi_scan(iterator), nullptr);
    if (lookupName == "Generic") {
      checkConstraints(specialization, "Generic#(int)", {{"own", true, 0}});
    } else {
      const auto &expected =
          lookupName == "Base" ? baseConstraints : derivedConstraints;
      checkConstraints(definition, name, expected);
      checkConstraints(specialization, name, expected);
      if (lookupName == "Derived") {
        vpiHandle base = vpi_handle(vpiExtends, specialization);
        ASSERT_NE(base, nullptr);
        EXPECT_EQ(vpi_compare_objects(base, baseTypespec), 1);
        checkConstraints(base, "Base", baseConstraints);
        EXPECT_EQ(vpi_free_object(base), 1);
      }
    }
    if (lookupName == "Base")
      baseTypespec = specialization;
    else
      EXPECT_EQ(vpi_free_object(specialization), 1);
    EXPECT_EQ(vpi_free_object(definition), 1);
  }
  EXPECT_EQ(vpi_free_object(baseTypespec), 1);
  talos_rt_v1_context_destroy(runtime);
}

static void
encodeCompilationUnitFixture(bool writable,
                             talos::EncodedSimulationDesign &result,
                             talos_rt_execution_descriptor_v1 &execution) {
  const char *input = std::getenv("TALOS_TEST_INPUT");
  ASSERT_NE(input, nullptr);
  mlir::DialectRegistry registry;
  registry.insert<mlir::arith::ArithDialect, mlir::cf::ControlFlowDialect,
                  talos::schedule::ScheduleDialect,
                  talos::sim::TalosSimulationDialect>();
  mlir::MLIRContext context(registry);
  auto module = mlir::parseSourceFile<mlir::ModuleOp>(input, &context);
  ASSERT_TRUE(module);
  (*module)->setAttr("llvm.data_layout",
                     mlir::StringAttr::get(&context, "e-p:64:64-i64:64"));
  talos::SimulationBytecodeOptions options;
  options.vpi = writable ? "full" : "read";
  auto encoded = talos::encodeSimulationDesign(
      *module->getOps<talos::sim::SimDesignOp>().begin(), options);
  ASSERT_TRUE(mlir::succeeded(encoded));
  result = std::move(*encoded);
  execution.version = TALOS_RT_VERSION;
  execution.flags = result.executionFlags;
  execution.bytecode = result.bytecode.data();
  execution.bytecode_size = result.bytecode.size();
  execution.design_database = result.designDatabase.data();
  execution.design_database_size = result.designDatabase.size();
  execution.state_bit_count = result.stateBitCount;
  for (unsigned byte = 0; byte != 8; ++byte)
    execution.checksum |= uint64_t{result.bytecode[32 + byte]} << (byte * 8);
  ASSERT_EQ(talos_rt_v1_design_validate(&execution), TALOS_RT_OK);
}

static void checkCompilationUnits(bool joined, bool writable) {
  talos::EncodedSimulationDesign encoded;
  talos_rt_execution_descriptor_v1 execution{};
  ASSERT_NO_FATAL_FAILURE(
      encodeCompilationUnitFixture(writable, encoded, execution));

  HeaderView header(encoded.designDatabase.data());
  SemanticDirectoryView directory(encoded.designDatabase.data() +
                                  header.getReserved());
  std::vector<uint32_t> compactUnits;
  for (uint64_t i = 0; i != directory.getStaticObjectCount(); ++i) {
    StaticObjectView object(encoded.designDatabase.data() +
                            directory.getStaticObjectOffset() +
                            i * StaticObjectLayout.size);
    if (object.getVPIKind() != vpiPackage)
      continue;
    std::string name;
    ASSERT_TRUE(stringAt(encoded.designDatabase.data(),
                         header.getStringOffset(), header.getStringSize(),
                         header.getStringOffset() + object.getName(), name));
    if (name == "$unit::") {
      uint32_t packed = 0;
      ASSERT_TRUE(tryPackTableIndex(TableKind::StaticObject, i, packed));
      compactUnits.push_back(packed);
    }
  }
  ASSERT_EQ(compactUnits.size(), joined ? 1u : 2u);
  for (uint64_t i = 0; i != header.getRelationCount(); ++i) {
    RelationView row(encoded.designDatabase.data() +
                     header.getRelationOffset() + i * RelationLayout.size);
    uint32_t kind = unpackRelationSourceKind(row.getSourceKindAndTable());
    if (kind == vpiPackage || kind == vpiInterface || kind == vpiProgram)
      EXPECT_NE(row.getSelector(), vpiMemory);
    if (kind == vpiTypeParameter)
      EXPECT_NE(row.getSelector(), vpiInstance);
  }
  for (uint64_t i = 0; i != header.getIndexCount(); ++i) {
    IndexView entry(encoded.designDatabase.data() + header.getIndexOffset() +
                    i * IndexLayout.size);
    std::string name;
    ASSERT_TRUE(stringAt(encoded.designDatabase.data(),
                         header.getStringOffset(), header.getStringSize(),
                         entry.getName(), name));
    EXPECT_FALSE(isVPICompilationUnitName(name));
  }
  if (!joined) {
    std::vector<uint8_t> duplicate(encoded.designDatabase.begin(),
                                   encoded.designDatabase.end());
    bool replaced = false;
    for (uint64_t i = 0; i != header.getRelationCount(); ++i) {
      uint8_t *row = duplicate.data() + header.getRelationOffset() +
                     i * RelationLayout.size;
      RelationView relation(row);
      if (unpackRelationSourceKind(relation.getSourceKindAndTable()) == 0 &&
          relation.getSelector() == vpiInstance &&
          relation.getTargetIndexAndTable() == compactUnits.back()) {
        RelationWriter(row).setTargetIndexAndTable(compactUnits.front());
        replaced = true;
        break;
      }
    }
    ASSERT_TRUE(replaced);
    HeaderWriter(duplicate.data()).setChecksum(imageChecksum(duplicate));
    auto corrupt = execution;
    corrupt.design_database = duplicate.data();
    EXPECT_EQ(talos_rt_v1_design_validate(&corrupt), TALOS_RT_INVALID_DESIGN);

    llvm::copy(encoded.designDatabase, duplicate.begin());
    bool retargetedNet = false;
    for (uint64_t i = 0; i != header.getRelationCount(); ++i) {
      uint8_t *row = duplicate.data() + header.getRelationOffset() +
                     i * RelationLayout.size;
      RelationView relation(row);
      uint32_t kind =
          unpackRelationSourceKind(relation.getSourceKindAndTable());
      if (vpiObjectSetContains(VPIObjectSetID::NetObjects, kind) &&
          relation.getSelector() == vpiInstance &&
          relation.getTargetIndexAndTable() == compactUnits.back()) {
        RelationWriter(row).setTargetIndexAndTable(compactUnits.front());
        retargetedNet = true;
        break;
      }
    }
    ASSERT_TRUE(retargetedNet);
    HeaderWriter(duplicate.data()).setChecksum(imageChecksum(duplicate));
    EXPECT_EQ(talos_rt_v1_design_validate(&corrupt), TALOS_RT_INVALID_DESIGN);

    llvm::copy(encoded.designDatabase, duplicate.begin());
    bool retargetedNettype = false;
    for (uint64_t i = 0; i != header.getRelationCount(); ++i) {
      uint8_t *row = duplicate.data() + header.getRelationOffset() +
                     i * RelationLayout.size;
      RelationView relation(row);
      if (unpackRelationSourceKind(relation.getSourceKindAndTable()) ==
              uint32_t(VPIObjectKind::NettypeDecl) &&
          relation.getSelector() == vpiInstance &&
          relation.getTargetIndexAndTable() == compactUnits.back()) {
        RelationWriter(row).setTargetIndexAndTable(compactUnits.front());
        retargetedNettype = true;
        break;
      }
    }
    ASSERT_TRUE(retargetedNettype);
    HeaderWriter(duplicate.data()).setChecksum(imageChecksum(duplicate));
    EXPECT_EQ(talos_rt_v1_design_validate(&corrupt), TALOS_RT_INVALID_DESIGN);
  }

  talos_rt_context *runtime = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&execution, &runtime),
            TALOS_RT_OK);
  std::unique_ptr<talos_rt_context, decltype(&talos_rt_v1_context_destroy)>
      guard(runtime, talos_rt_v1_context_destroy);
  ASSERT_EQ(talos_rt_v1_vpi_startup(runtime, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(runtime), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(runtime), TALOS_RT_OK);
  auto lookup = [](const char *name, vpiHandle scope = nullptr) {
    return vpi_handle_by_name(const_cast<char *>(name), scope);
  };
  vpiHandle packageMember = lookup("p::same");
  ASSERT_NE(packageMember, nullptr);
  EXPECT_NE(lookup("p::imported"), nullptr);
  EXPECT_NE(lookup("top"), nullptr);
  for (const char *name : {"$unit",
                           "$unit::",
                           "$unit::same",
                           "same",
                           "same.$shadow.0",
                           "$unit::items[0]",
                           "items[0]",
                           "Word",
                           "WHICH",
                           "UnitType",
                           "$unit::UnitType",
                           "LocalClass",
                           "local_fn",
                           "local_fn.local_fn",
                           "$root.$unit::same",
                           "imported",
                           "$unit::LocalClass::Nested",
                           "unit_net",
                           "unit_array[2]",
                           "$unit::unit_net",
                           "$unit::unit_array[2]",
                           "UnitNetType",
                           "unit_inferred",
                           "unit_interconnect[1]",
                           "$unit::unit_interconnect[1]"})
    EXPECT_EQ(lookup(name), nullptr) << name;

  auto checkMemory = [&](vpiHandle scope, const char *name,
                         const char *fullName, int firstIndex, int size) {
    SCOPED_TRACE(fullName);
    vpiHandle memories = vpi_iterate(vpiMemory, scope);
    ASSERT_NE(memories, nullptr);
    vpiHandle use = vpi_handle(vpiUse, memories);
    ASSERT_NE(use, nullptr);
    EXPECT_EQ(vpi_compare_objects(use, scope), 1);
    vpi_release_handle(use);
    vpiHandle memory = vpi_scan(memories);
    ASSERT_NE(memory, nullptr);
    EXPECT_EQ(vpi_scan(memories), nullptr);
    EXPECT_EQ(vpi_get(vpiType, memory), vpiRegArray);
    EXPECT_EQ(vpi_get(vpiSize, memory), size);
    EXPECT_STREQ(vpi_get_str(vpiFullName, memory), fullName);
    vpiHandle declared =
        talos::test::findVPINamedMember(scope, vpiRegArray, name);
    ASSERT_NE(declared, nullptr);
    EXPECT_EQ(vpi_compare_objects(memory, declared), 1);
    vpiHandle owner = vpi_handle(vpiInstance, memory);
    ASSERT_NE(owner, nullptr);
    EXPECT_EQ(vpi_compare_objects(owner, scope), 1);
    vpiHandle item = vpi_handle_by_index(memory, firstIndex);
    ASSERT_NE(item, nullptr);
    EXPECT_EQ(vpi_get(vpiType, item), vpiIntVar);
    s_vpi_value value{};
    value.format = vpiIntVal;
    vpi_get_value(item, &value);
    EXPECT_EQ(value.value.integer, 0);
    if (writable) {
      value.value.integer = 41 + firstIndex;
      vpi_put_value(item, &value, nullptr, vpiNoDelay);
      EXPECT_EQ(vpi_chk_error(nullptr), 0);
      vpiHandle sameItem = vpi_handle_by_index(declared, firstIndex);
      ASSERT_NE(sameItem, nullptr);
      vpi_get_value(sameItem, &value);
      EXPECT_EQ(value.value.integer, 41 + firstIndex);
      vpi_release_handle(sameItem);
    }
    for (vpiHandle handle : {item, owner, declared, memory})
      vpi_release_handle(handle);
  };

  vpiHandle instances = vpi_iterate(vpiInstance, nullptr);
  ASSERT_NE(instances, nullptr);
  std::vector<vpiHandle> units, variables, typespecs, functions, counters,
      classes, typeParameters;
  std::vector<vpiHandle> unitNets, unitNettypes, unitEvents, unitEventElements;
  vpiHandle receiverNet = nullptr;
  std::vector<int> parameters;
  unsigned included = 0, other = 0, localClasses = 0, nestedClasses = 0;
  while (vpiHandle instance = vpi_scan(instances)) {
    if (vpi_get(vpiType, instance) != vpiPackage || !vpi_get(vpiUnit, instance))
      continue;
    units.push_back(instance);
    EXPECT_EQ(lookup("same", instance), nullptr);
    EXPECT_EQ(lookup("items[0]", instance), nullptr);
    EXPECT_EQ(lookup("imported", instance), nullptr);
    EXPECT_NE(lookup("$root.top", instance), nullptr);

    auto checkOwner = [&](vpiHandle member) {
      vpiHandle owner = vpi_handle(vpiInstance, member);
      ASSERT_NE(owner, nullptr);
      EXPECT_EQ(vpi_compare_objects(instance, owner), 1);
      EXPECT_EQ(vpi_handle(vpiModule, member), nullptr);
      vpi_release_handle(owner);
    };
    // IEEE 1800-2023 37.27. Iterated declarations and indexed event
    // occurrences retain their exact lexical compilation-unit instance.
    auto events = vpi_iterate(vpiNamedEvent, instance);
    ASSERT_NE(events, nullptr);
    auto scalar = vpi_scan(events);
    ASSERT_NE(scalar, nullptr);
    EXPECT_EQ(vpi_scan(events), nullptr);
    EXPECT_STREQ(vpi_get_str(vpiFullName, scalar), "$unit::unit_pulse");
    checkOwner(scalar);
    EXPECT_EQ(vpi_get(vpiArrayMember, scalar), 0);
    auto scalarScope = vpi_handle(vpiScope, scalar);
    ASSERT_NE(scalarScope, nullptr);
    EXPECT_EQ(vpi_compare_objects(scalarScope, instance), 1);
    vpi_release_handle(scalarScope);
    auto scalarType = vpi_handle(vpiTypespec, scalar);
    ASSERT_NE(scalarType, nullptr);
    EXPECT_EQ(vpi_get(vpiType, scalarType), vpiEventTypespec);
    vpi_release_handle(scalarType);
    EXPECT_EQ(vpi_iterate(vpiIndex, scalar), nullptr);
    unitEvents.push_back(scalar);

    auto eventArrays = vpi_iterate(vpiNamedEventArray, instance);
    ASSERT_NE(eventArrays, nullptr);
    auto array = vpi_scan(eventArrays);
    ASSERT_NE(array, nullptr);
    EXPECT_EQ(vpi_scan(eventArrays), nullptr);
    EXPECT_STREQ(vpi_get_str(vpiFullName, array), "$unit::unit_events");
    checkOwner(array);
    auto arrayType = vpi_handle(vpiTypespec, array);
    ASSERT_NE(arrayType, nullptr);
    EXPECT_EQ(vpi_get(vpiType, arrayType), vpiArrayTypespec);
    EXPECT_EQ(lookup("unit_pulse", instance), nullptr);
    EXPECT_EQ(lookup("$unit::unit_pulse"), nullptr);
    EXPECT_EQ(lookup("unit_events", instance), nullptr);
    EXPECT_EQ(lookup("unit_events[-1][6]", instance), nullptr);
    EXPECT_EQ(lookup("$unit::unit_events[-1][6]"), nullptr);

    PLI_INT32 coordinates[] = {-1, 6};
    auto selected = vpi_handle_by_multi_index(array, 2, coordinates);
    ASSERT_NE(selected, nullptr);
    EXPECT_STREQ(vpi_get_str(vpiFullName, selected),
                 "$unit::unit_events[-1][6]");
    checkOwner(selected);
    EXPECT_EQ(vpi_get(vpiArrayMember, selected), 1);
    auto elementType = vpi_handle(vpiTypespec, selected);
    ASSERT_NE(elementType, nullptr);
    EXPECT_EQ(vpi_get(vpiType, elementType), vpiEventTypespec);
    vpi_release_handle(elementType);
    auto items = vpi_iterate(vpiNamedEvent, array);
    ASSERT_NE(items, nullptr);
    for (int outer : {-1, 0}) {
      for (int inner : {6, 5}) {
        auto item = vpi_scan(items);
        ASSERT_NE(item, nullptr);
        std::string name = "$unit::unit_events[" + std::to_string(outer) +
                           "][" + std::to_string(inner) + "]";
        EXPECT_STREQ(vpi_get_str(vpiFullName, item), name.c_str());
        PLI_INT32 index[] = {outer, inner};
        auto indexed = vpi_handle_by_multi_index(array, 2, index);
        ASSERT_NE(indexed, nullptr);
        EXPECT_EQ(vpi_compare_objects(item, indexed), 1);
        vpi_release_handle(indexed);
        vpi_release_handle(item);
      }
    }
    EXPECT_EQ(vpi_scan(items), nullptr);
    auto parent = vpi_handle(vpiParent, selected);
    ASSERT_NE(parent, nullptr);
    EXPECT_EQ(vpi_compare_objects(parent, array), 1);
    auto integerValue = [](vpiHandle expression) {
      s_vpi_value value{};
      value.format = vpiIntVal;
      vpi_get_value(expression, &value);
      EXPECT_EQ(vpi_chk_error(nullptr), 0);
      return value.value.integer;
    };
    auto indices = vpi_iterate(vpiIndex, selected);
    ASSERT_NE(indices, nullptr);
    for (int index : {6, -1}) {
      auto coordinate = vpi_scan(indices);
      ASSERT_NE(coordinate, nullptr);
      EXPECT_EQ(integerValue(coordinate), index);
      vpi_release_handle(coordinate);
    }
    EXPECT_EQ(vpi_scan(indices), nullptr);
    auto ranges = vpi_iterate(vpiRange, array);
    ASSERT_NE(ranges, nullptr);
    for (auto [left, right] : {std::pair{-1, 0}, std::pair{6, 5}}) {
      auto range = vpi_scan(ranges);
      ASSERT_NE(range, nullptr);
      auto lower = vpi_handle(vpiLeftRange, range);
      auto upper = vpi_handle(vpiRightRange, range);
      ASSERT_NE(lower, nullptr);
      ASSERT_NE(upper, nullptr);
      EXPECT_EQ(integerValue(lower), left);
      EXPECT_EQ(integerValue(upper), right);
      for (auto handle : {lower, upper, range})
        vpi_release_handle(handle);
    }
    EXPECT_EQ(vpi_scan(ranges), nullptr);
    unitEventElements.push_back(selected);
    for (auto handle : {parent, arrayType, array})
      vpi_release_handle(handle);

    vpiHandle classDeclarations = vpi_iterate(vpiClassDefn, instance);
    ASSERT_NE(classDeclarations, nullptr);
    vpiHandle klass = vpi_scan(classDeclarations);
    ASSERT_NE(klass, nullptr);
    EXPECT_EQ(vpi_scan(classDeclarations), nullptr);
    const char *className = vpi_get_str(vpiName, klass);
    ASSERT_NE(className, nullptr);
    const std::string localClassName(className);
    EXPECT_TRUE(localClassName == "LocalClass" ||
                localClassName == "OtherClass");
    localClasses += localClassName == "LocalClass";
    EXPECT_EQ(vpi_get_str(vpiFullName, klass), "$unit::" + localClassName);
    EXPECT_EQ(lookup("property_value", klass), nullptr);
    checkOwner(klass);
    if (auto nested =
            talos::test::findVPINamedMember(klass, vpiInternalScope, "Nested")) {
      ++nestedClasses;
      EXPECT_STREQ(vpi_get_str(vpiFullName, nested),
                   "$unit::LocalClass::Nested");
      vpiHandle scope = vpi_handle(vpiScope, nested);
      ASSERT_NE(scope, nullptr);
      EXPECT_EQ(vpi_compare_objects(scope, klass), 1);
      checkOwner(nested);
      vpi_release_handle(scope);
      vpi_release_handle(nested);
    }
    classes.push_back(klass);

    const bool hasArrays = localClassName == "LocalClass";
    ASSERT_NO_FATAL_FAILURE(checkMemory(instance, "items", "$unit::items",
                                        hasArrays ? 0 : 4, hasArrays ? 2 : 3));
    vpiHandle nets = vpi_iterate(vpiNet, instance);
    ASSERT_NE(nets, nullptr);
    std::vector<std::string> netNames;
    while (vpiHandle net = vpi_scan(nets)) {
      const char *local = vpi_get_str(vpiName, net);
      ASSERT_NE(local, nullptr);
      const std::string name(local);
      netNames.push_back(name);
      EXPECT_EQ(vpi_get_str(vpiFullName, net), "$unit::" + name);
      checkOwner(net);
      if (name == "unit_net") {
        unitNets.push_back(net);
        if (hasArrays)
          receiverNet = net;
      } else {
        vpi_release_handle(net);
      }
    }
    llvm::sort(netNames);
    if (joined)
      EXPECT_EQ(netNames,
                (std::vector<std::string>{"atomic_net", "other_net",
                                          "unit_inferred", "unit_net"}));
    else if (hasArrays)
      EXPECT_EQ(netNames, (std::vector<std::string>{
                              "atomic_net", "unit_inferred", "unit_net"}));
    else
      EXPECT_EQ(netNames, (std::vector<std::string>{"unit_net"}));
    vpiHandle arrays = vpi_iterate(vpiNetArray, instance);
    if (hasArrays) {
      ASSERT_NE(arrays, nullptr);
      std::vector<std::string> arrayNames;
      while (vpiHandle array = vpi_scan(arrays)) {
        const char *local = vpi_get_str(vpiName, array);
        ASSERT_NE(local, nullptr);
        arrayNames.emplace_back(local);
        checkOwner(array);
        if (arrayNames.back() == "unit_array") {
          vpiHandle element = vpi_handle_by_index(array, 2);
          ASSERT_NE(element, nullptr);
          EXPECT_STREQ(vpi_get_str(vpiFullName, element),
                       "$unit::unit_array[2]");
          checkOwner(element);
          vpi_release_handle(element);
        } else if (arrayNames.back() == "unit_interconnect") {
          EXPECT_EQ(vpi_get(vpiType, array), vpiInterconnectArray);
          vpiHandle element = vpi_handle_by_index(array, 1);
          ASSERT_NE(element, nullptr);
          EXPECT_EQ(vpi_get(vpiType, element), vpiInterconnectNet);
          EXPECT_STREQ(vpi_get_str(vpiFullName, element),
                       "$unit::unit_interconnect[1]");
          checkOwner(element);
          vpi_release_handle(element);
        }
        vpi_release_handle(array);
      }
      llvm::sort(arrayNames);
      EXPECT_EQ(arrayNames,
                (std::vector<std::string>{"outer_array", "unit_array",
                                          "unit_interconnect"}));
      EXPECT_EQ(lookup("unit_array[2]", instance), nullptr);
    } else {
      EXPECT_EQ(arrays, nullptr);
    }
    auto nettype = talos::test::findVPINamedMember(
        instance, static_cast<PLI_INT32>(VPIRelationKind::NetTypedefRel),
        "UnitNetType");
    ASSERT_NE(nettype, nullptr);
    EXPECT_STREQ(vpi_get_str(vpiFullName, nettype), "$unit::UnitNetType");
    checkOwner(nettype);
    unitNettypes.push_back(nettype);
    vpiHandle members = vpi_iterate(vpiVariables, instance);
    ASSERT_NE(members, nullptr);
    while (vpiHandle member = vpi_scan(members)) {
      const char *name = vpi_get_str(vpiName, member);
      ASSERT_NE(name, nullptr);
      const std::string local(name);
      EXPECT_EQ(vpi_get_str(vpiFullName, member), "$unit::" + local);
      checkOwner(member);
      if (local == "same")
        variables.push_back(member);
      included += local == "included";
      other += local == "other";
      EXPECT_NE(local, "imported");
    }
    vpiHandle parameterIterator = vpi_iterate(vpiParameter, instance);
    ASSERT_NE(parameterIterator, nullptr);
    vpiHandle which = nullptr, typeParameter = nullptr;
    while (auto parameter = vpi_scan(parameterIterator)) {
      vpiHandle &slot = vpi_get(vpiType, parameter) == vpiTypeParameter
                            ? typeParameter
                            : which;
      ASSERT_EQ(slot, nullptr);
      slot = parameter;
    }
    ASSERT_NE(which, nullptr);
    EXPECT_STREQ(vpi_get_str(vpiFullName, which), "$unit::WHICH");
    checkOwner(which);
    s_vpi_value value{};
    value.format = vpiIntVal;
    vpi_get_value(which, &value);
    parameters.push_back(value.value.integer);
    vpi_release_handle(which);
    auto typed =
        talos::test::findVPINamedMember(instance, vpiTypeParameter, "UnitType");
    ASSERT_NE(typeParameter, nullptr);
    ASSERT_NE(typed, nullptr);
    EXPECT_EQ(vpi_compare_objects(typeParameter, typed), 1);
    EXPECT_EQ(vpi_get(vpiType, typeParameter), vpiTypeParameter);
    EXPECT_STREQ(vpi_get_str(vpiFullName, typeParameter), "$unit::UnitType");
    EXPECT_EQ(lookup("UnitType", instance), nullptr);
    checkOwner(typeParameter);
    auto scopeOfType = vpi_handle(vpiScope, typeParameter);
    ASSERT_NE(scopeOfType, nullptr);
    EXPECT_EQ(vpi_compare_objects(scopeOfType, instance), 1);
    auto declaredType = vpi_handle(vpiTypespec, typeParameter);
    auto defaultType = vpi_handle(vpiExpr, typeParameter);
    ASSERT_NE(declaredType, nullptr);
    ASSERT_NE(defaultType, nullptr);
    int expectedType = hasArrays ? vpiIntTypespec : vpiBitTypespec;
    EXPECT_EQ(vpi_get(vpiType, declaredType), expectedType);
    EXPECT_EQ(vpi_get(vpiType, defaultType), expectedType);
    for (auto handle : {typed, scopeOfType, declaredType, defaultType})
      vpi_release_handle(handle);
    typeParameters.push_back(typeParameter);
    vpiHandle aliases = vpi_iterate(vpiTypedef, instance);
    ASSERT_NE(aliases, nullptr);
    vpiHandle word = vpi_scan(aliases);
    ASSERT_NE(word, nullptr);
    EXPECT_STREQ(vpi_get_str(vpiName, word), "Word");
    checkOwner(word);
    typespecs.push_back(word);
    EXPECT_EQ(vpi_scan(aliases), nullptr);
    auto function =
        talos::test::findVPINamedMember(instance, vpiTaskFunc, "local_fn");
    ASSERT_NE(function, nullptr);
    EXPECT_STREQ(vpi_get_str(vpiFullName, function), "$unit::local_fn");
    checkOwner(function);
    vpiHandle scope = vpi_handle(vpiScope, function);
    ASSERT_NE(scope, nullptr);
    EXPECT_EQ(vpi_compare_objects(scope, instance), 1);
    vpi_release_handle(scope);
    functions.push_back(function);
    auto task =
        talos::test::findVPINamedMember(instance, vpiTaskFunc, "local_task");
    ASSERT_NE(task, nullptr);
    EXPECT_EQ(vpi_get(vpiType, task), vpiTask);
    checkOwner(task);
    vpi_release_handle(task);
    auto count =
        talos::test::findVPINamedMember(function, vpiVariables, "count");
    ASSERT_NE(count, nullptr);
    EXPECT_STREQ(vpi_get_str(vpiFullName, count), "$unit::local_fn.count");
    counters.push_back(count);
  }
  const size_t unitCount = joined ? 1 : 2;
  ASSERT_EQ(units.size(), unitCount);
  ASSERT_EQ(variables.size(), unitCount);
  ASSERT_EQ(typespecs.size(), unitCount);
  ASSERT_EQ(typeParameters.size(), unitCount);
  ASSERT_EQ(unitNets.size(), unitCount);
  ASSERT_EQ(unitNettypes.size(), unitCount);
  ASSERT_EQ(unitEvents.size(), unitCount);
  ASSERT_EQ(unitEventElements.size(), unitCount);
  ASSERT_NE(receiverNet, nullptr);
  EXPECT_EQ(included, 1u);
  EXPECT_EQ(other, joined ? 1u : 0u);
  EXPECT_EQ(localClasses, 1u);
  EXPECT_EQ(nestedClasses, 1u);
  llvm::sort(parameters);
  EXPECT_EQ(parameters,
            joined ? (std::vector<int>{11}) : (std::vector<int>{11, 22}));
  EXPECT_EQ(vpi_compare_objects(variables.front(), packageMember), 0);
  if (!joined) {
    EXPECT_EQ(vpi_compare_objects(units[0], units[1]), 0);
    EXPECT_EQ(vpi_compare_objects(variables[0], variables[1]), 0);
    EXPECT_EQ(vpi_compare_objects(typespecs[0], typespecs[1]), 0);
    EXPECT_EQ(vpi_compare_objects(typeParameters[0], typeParameters[1]), 0);
    EXPECT_EQ(vpi_compare_objects(functions[0], functions[1]), 0);
    EXPECT_EQ(vpi_compare_objects(counters[0], counters[1]), 0);
    EXPECT_EQ(vpi_compare_objects(classes[0], classes[1]), 0);
    EXPECT_EQ(vpi_compare_objects(unitNets[0], unitNets[1]), 0);
    EXPECT_EQ(vpi_compare_objects(unitNettypes[0], unitNettypes[1]), 0);
    EXPECT_EQ(vpi_compare_objects(unitEvents[0], unitEvents[1]), 0);
    EXPECT_EQ(vpi_compare_objects(unitEventElements[0], unitEventElements[1]),
              0);
  }
  if (writable) {
    for (auto [ordinal, variable] : llvm::enumerate(variables)) {
      s_vpi_value value{};
      value.format = vpiIntVal;
      value.value.integer = 42 + ordinal;
      vpi_put_value(variable, &value, nullptr, vpiNoDelay);
      EXPECT_EQ(vpi_chk_error(nullptr), 0);
    }
    for (auto [ordinal, variable] : llvm::enumerate(variables)) {
      s_vpi_value value{};
      value.format = vpiIntVal;
      vpi_get_value(variable, &value);
      EXPECT_EQ(value.value.integer, 42 + static_cast<int>(ordinal));
    }
  }
  vpiHandle package = lookup("p::");
  ASSERT_NE(package, nullptr);
  vpiHandle top = lookup("top");
  ASSERT_NE(top, nullptr);
  for (auto [instance, name] :
       {std::pair{package, "PackageType"}, std::pair{top, "ModuleType"}}) {
    SCOPED_TRACE(name);
    auto parameter =
        talos::test::findVPINamedMember(instance, vpiTypeParameter, name);
    ASSERT_NE(parameter, nullptr);
    auto owner = vpi_handle(vpiInstance, parameter);
    ASSERT_NE(owner, nullptr);
    EXPECT_EQ(vpi_compare_objects(owner, instance), 1);
    vpi_release_handle(owner);
    vpi_release_handle(parameter);
  }
  vpi_release_handle(top);
  ASSERT_NO_FATAL_FAILURE(
      checkMemory(package, "package_items", "p::package_items", 0, 2));
  vpiHandle emptyMemory = lookup("empty_memory::");
  ASSERT_NE(emptyMemory, nullptr);
  EXPECT_EQ(vpi_iterate(vpiMemory, emptyMemory), nullptr);
  vpi_release_handle(emptyMemory);
  vpiHandle memoryInterface = lookup("top.memory_interface");
  ASSERT_NE(memoryInterface, nullptr);
  ASSERT_NO_FATAL_FAILURE(checkMemory(memoryInterface, "items",
                                      "top.memory_interface.items", 0, 2));
  vpi_release_handle(memoryInterface);
  vpiHandle memoryProgram = lookup("top.memory_program");
  ASSERT_NE(memoryProgram, nullptr);
  ASSERT_NO_FATAL_FAILURE(
      checkMemory(memoryProgram, "items", "top.memory_program.items", 0, 2));
  vpi_release_handle(memoryProgram);
  auto inferred =
      talos::test::findVPINamedMember(package, vpiNet, "package_inferred");
  ASSERT_NE(inferred, nullptr);
  EXPECT_EQ(vpi_get(vpiType, inferred), vpiInterconnectNet);
  auto inferredOwner = vpi_handle(vpiInstance, inferred);
  ASSERT_NE(inferredOwner, nullptr);
  EXPECT_EQ(vpi_compare_objects(inferredOwner, package), 1);
  vpi_release_handle(inferredOwner);
  vpi_release_handle(inferred);
  auto packageNet =
      talos::test::findVPINamedMember(package, vpiNet, "package_net");
  ASSERT_NE(packageNet, nullptr);
  auto indexedPackageNet = lookup("p::package_net");
  ASSERT_NE(indexedPackageNet, nullptr);
  EXPECT_EQ(vpi_compare_objects(packageNet, indexedPackageNet), 1);
  auto packageNetOwner = vpi_handle(vpiInstance, packageNet);
  ASSERT_NE(packageNetOwner, nullptr);
  EXPECT_EQ(vpi_compare_objects(packageNetOwner, package), 1);
  vpi_release_handle(packageNetOwner);
  vpi_release_handle(indexedPackageNet);
  vpi_release_handle(packageNet);

  auto pin = lookup("top.receiver.pin");
  auto receiver = lookup("top.receiver");
  ASSERT_NE(pin, nullptr);
  ASSERT_NE(receiver, nullptr);
  auto simulated = vpi_handle(vpiSimNet, pin);
  auto pinOwner = vpi_handle(vpiInstance, pin);
  ASSERT_NE(simulated, nullptr);
  ASSERT_NE(pinOwner, nullptr);
  EXPECT_EQ(vpi_compare_objects(simulated, receiverNet), 1);
  EXPECT_EQ(vpi_compare_objects(pinOwner, receiver), 1);
  for (vpiHandle handle : {pin, receiver, simulated, pinOwner})
    vpi_release_handle(handle);
  for (vpiHandle net : unitNets)
    vpi_release_handle(net);
  for (vpiHandle nettype : unitNettypes)
    vpi_release_handle(nettype);
  for (vpiHandle event : unitEvents)
    vpi_release_handle(event);
  for (vpiHandle member : unitEventElements)
    vpi_release_handle(member);
  vpiHandle packageClass =
      talos::test::findVPINamedMember(package, vpiClassDefn, "LocalClass");
  ASSERT_NE(packageClass, nullptr);
  vpiHandle packageOwner = vpi_handle(vpiInstance, packageClass);
  ASSERT_NE(packageOwner, nullptr);
  EXPECT_EQ(vpi_compare_objects(packageOwner, package), 1);
  vpi_release_handle(packageOwner);
  vpi_release_handle(packageClass);
  vpi_release_handle(package);
  for (vpiHandle klass : classes)
    vpi_release_handle(klass);
  for (vpiHandle parameter : typeParameters)
    vpi_release_handle(parameter);
}

TEST(GeneratedDesignDatabase, SeparateCompilationUnits) {
  checkCompilationUnits(false, false);
  checkCompilationUnits(false, true);
}

TEST(GeneratedDesignDatabase, JoinedCompilationUnit) {
  checkCompilationUnits(true, true);
}

static void checkCompilationUnitLets(bool writable) {
  talos::EncodedSimulationDesign encoded;
  talos_rt_execution_descriptor_v1 execution{};
  ASSERT_NO_FATAL_FAILURE(
      encodeCompilationUnitFixture(writable, encoded, execution));
  if (!writable) {
    std::vector<uint8_t> image(encoded.designDatabase.begin(),
                               encoded.designDatabase.end());
    HeaderView header(image.data());
    SemanticDirectoryView directory(image.data() + header.getReserved());
    std::vector<std::pair<uint32_t, uint32_t>> units;
    llvm::DenseMap<uint32_t, uint32_t> secondFormals;
    for (uint64_t i = 0; i != header.getRelationCount(); ++i) {
      RelationView entry(image.data() + header.getRelationOffset() +
                         i * RelationLayout.size);
      auto source = entry.getSourceKindAndTable();
      if (unpackRelationSourceKind(source) != vpiLetDecl ||
          unpackRelationSourceTable(source) != TableKind::StaticObject ||
          entry.getSelector() != vpiSeqFormalDecl || entry.getOrdinal() > 1)
        continue;
      StaticObjectView declaration(
          image.data() + directory.getStaticObjectOffset() +
          entry.getSourceIndex() * StaticObjectLayout.size);
      std::string name;
      ASSERT_TRUE(stringAt(
          image.data(), header.getStringOffset(), header.getStringSize(),
          header.getStringOffset() + declaration.getName(), name));
      if (name != "$unit::unit_template")
        continue;
      uint32_t owner = 0;
      ASSERT_TRUE(tryPackTableIndex(TableKind::StaticObject,
                                    entry.getSourceIndex(), owner));
      if (entry.getOrdinal() == 0)
        units.emplace_back(owner, entry.getTargetIndexAndTable());
      else
        secondFormals.try_emplace(owner, entry.getTargetIndexAndTable());
    }
    ASSERT_EQ(units.size(), 2u);
    auto leafTarget = [](uint32_t packed) {
      return (uint32_t{3} << 30) | unpackTableIndex(packed);
    };
    ASSERT_EQ(unpackTableIndexKind(units[0].second), TableKind::StaticObject);
    ASSERT_EQ(unpackTableIndexKind(units[1].second), TableKind::StaticObject);
    bool retargeted = false;
    for (uint64_t i = 0; i != directory.getExpressionRootBindingCount(); ++i) {
      ExpressionRootBindingView root(
          image.data() + directory.getExpressionRootBindingOffset() +
          i * ExpressionRootBindingLayout.size);
      if (root.getOwnerIndexAndTable() != units[0].first ||
          root.getSelector() != vpiExpr ||
          root.getTemplateIndex() == UINT32_MAX)
        continue;
      ExpressionTemplateView recipe(
          image.data() + directory.getExpressionTemplateOffset() +
          root.getTemplateIndex() * ExpressionTemplateLayout.size);
      for (uint64_t leaf = root.getFirstLeaf(),
                    end = leaf + recipe.getLeafCount();
           leaf != end; ++leaf) {
        auto *record = image.data() + directory.getExpressionLeafOffset() +
                       leaf * ExpressionLeafLayout.size;
        if (ExpressionLeafView(record).getTarget() !=
            leafTarget(units[0].second))
          continue;
        // The replacement has the same name and untyped shape, but belongs
        // to the other compilation unit.
        ExpressionLeafWriter(record).setTarget(leafTarget(units[1].second));
        retargeted = true;
        break;
      }
    }
    ASSERT_TRUE(retargeted);
    HeaderWriter(image.data()).setChecksum(imageChecksum(image));
    auto corrupt = execution;
    corrupt.design_database = image.data();
    EXPECT_EQ(talos_rt_v1_design_validate(&corrupt), TALOS_RT_INVALID_DESIGN);

    std::copy(encoded.designDatabase.begin(), encoded.designDatabase.end(),
              image.begin());
    uint32_t second = secondFormals.lookup(units[0].first);
    ASSERT_NE(second, 0u);
    ASSERT_EQ(unpackTableIndexKind(second), TableKind::StaticObject);
    retargeted = false;
    for (uint64_t i = 0; i != directory.getExpressionRootBindingCount(); ++i) {
      ExpressionRootBindingView root(
          image.data() + directory.getExpressionRootBindingOffset() +
          i * ExpressionRootBindingLayout.size);
      if (root.getOwnerIndexAndTable() != second ||
          root.getSelector() != vpiExpr ||
          root.getTemplateIndex() != UINT32_MAX)
        continue;
      auto *record = image.data() + directory.getExpressionLeafOffset() +
                     uint64_t{root.getFirstLeaf()} * ExpressionLeafLayout.size;
      EXPECT_EQ(ExpressionLeafView(record).getTarget(),
                leafTarget(units[0].second));
      ExpressionLeafWriter(record).setTarget(leafTarget(second));
      retargeted = true;
      break;
    }
    ASSERT_TRUE(retargeted);
    HeaderWriter(image.data()).setChecksum(imageChecksum(image));
    EXPECT_EQ(talos_rt_v1_design_validate(&corrupt), TALOS_RT_INVALID_DESIGN);
  }
  talos_rt_context *runtime = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&execution, &runtime),
            TALOS_RT_OK);
  std::unique_ptr<talos_rt_context, decltype(&talos_rt_v1_context_destroy)>
      guard(runtime, talos_rt_v1_context_destroy);
  ASSERT_EQ(talos_rt_v1_vpi_startup(runtime, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(runtime), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(runtime), TALOS_RT_OK);
  auto lookup = [](const char *name, vpiHandle scope = nullptr) {
    return vpi_handle_by_name(const_cast<char *>(name), scope);
  };
  auto readInt = [](vpiHandle object) {
    s_vpi_value value{};
    value.format = vpiIntVal;
    vpi_get_value(object, &value);
    EXPECT_EQ(vpi_chk_error(nullptr), 0);
    return value.value.integer;
  };
  auto operands = [](vpiHandle object) {
    std::vector<vpiHandle> result;
    if (vpiHandle iterator = vpi_iterate(vpiOperand, object))
      while (vpiHandle operand = vpi_scan(iterator))
        result.push_back(operand);
    return result;
  };
  auto checkTemplate = [&](vpiHandle unit, vpiHandle base) {
    vpiHandle echo =
        talos::test::findVPINamedMember(unit, vpiLetDecl, "unit_echo");
    ASSERT_NE(echo, nullptr);
    vpiHandle x = talos::test::findVPINamedMember(echo, vpiSeqFormalDecl, "x");
    ASSERT_NE(x, nullptr);
    vpiHandle echoBody = vpi_handle(vpiExpr, echo);
    ASSERT_NE(echoBody, nullptr);
    EXPECT_EQ(vpi_compare_objects(echoBody, x), 1);

    vpiHandle let =
        talos::test::findVPINamedMember(unit, vpiLetDecl, "unit_template");
    ASSERT_NE(let, nullptr);
    vpiHandle first =
        talos::test::findVPINamedMember(let, vpiSeqFormalDecl, "first");
    vpiHandle second =
        talos::test::findVPINamedMember(let, vpiSeqFormalDecl, "second");
    vpiHandle mix =
        talos::test::findVPINamedMember(let, vpiSeqFormalDecl, "mix");
    ASSERT_NE(first, nullptr);
    ASSERT_NE(second, nullptr);
    ASSERT_NE(mix, nullptr);
    vpiHandle defaulted = vpi_handle(vpiExpr, second);
    ASSERT_NE(defaulted, nullptr);
    EXPECT_EQ(vpi_compare_objects(defaulted, first), 1);
    vpiHandle dependent = vpi_handle(vpiExpr, mix);
    ASSERT_NE(dependent, nullptr);
    EXPECT_EQ(vpi_get(vpiOpType, dependent), vpiAddOp);
    auto defaultOperands = operands(dependent);
    ASSERT_EQ(defaultOperands.size(), 2u);
    EXPECT_EQ(vpi_compare_objects(defaultOperands[0], second), 1);
    EXPECT_EQ(vpi_compare_objects(defaultOperands[1], base), 1);

    vpiHandle body = vpi_handle(vpiExpr, let);
    ASSERT_NE(body, nullptr);
    EXPECT_EQ(vpi_get(vpiOpType, body), vpiConditionOp);
    auto branches = operands(body);
    ASSERT_EQ(branches.size(), 3u);
    EXPECT_EQ(vpi_compare_objects(branches[0], first), 1);
    EXPECT_EQ(vpi_get(vpiOpType, branches[1]), vpiAddOp);
    auto addition = operands(branches[1]);
    ASSERT_EQ(addition.size(), 2u);
    EXPECT_EQ(vpi_compare_objects(addition[0], first), 1);
    EXPECT_EQ(vpi_compare_objects(addition[1], mix), 1);
    EXPECT_EQ(vpi_get(vpiOpType, branches[2]), vpiMinusOp);
    auto negative = operands(branches[2]);
    ASSERT_EQ(negative.size(), 1u);
    EXPECT_EQ(vpi_compare_objects(negative[0], second), 1);
    EXPECT_NE(vpi_get_str(vpiDecompile, body), nullptr);
    s_vpi_value value{};
    value.format = vpiIntVal;
    vpi_get_value(body, &value);
    EXPECT_NE(vpi_chk_error(nullptr), 0);
    for (const auto *group :
         {&defaultOperands, &branches, &addition, &negative})
      for (auto handle : *group)
        vpi_release_handle(handle);
    for (auto handle : {echo, x, echoBody, let, first, second, mix, defaulted,
                        dependent, body})
      vpi_release_handle(handle);

    if (readInt(base) == 1) {
      auto eventLet =
          talos::test::findVPINamedMember(unit, vpiLetDecl, "unit_is_same");
      ASSERT_NE(eventLet, nullptr);
      auto event =
          talos::test::findVPINamedMember(unit, vpiNamedEvent, "unit_event");
      ASSERT_NE(event, nullptr);
      auto comparison = vpi_handle(vpiExpr, eventLet);
      ASSERT_NE(comparison, nullptr);
      EXPECT_EQ(vpi_get(vpiOpType, comparison), vpiEqOp);
      auto arguments = operands(comparison);
      ASSERT_EQ(arguments.size(), 2u);
      EXPECT_EQ(vpi_compare_objects(event, arguments[1]), 1);
      for (auto handle :
           {event, eventLet, comparison, arguments[0], arguments[1]})
        vpi_release_handle(handle);
    }
  };

  EXPECT_EQ(lookup("unit_sum"), nullptr);
  EXPECT_EQ(lookup("$unit::unit_sum"), nullptr);
  vpiHandle instances = vpi_iterate(vpiInstance, nullptr);
  ASSERT_NE(instances, nullptr);
  std::vector<vpiHandle> declarations;
  std::vector<int> bases;
  while (vpiHandle unit = vpi_scan(instances)) {
    if (vpi_get(vpiType, unit) != vpiPackage || !vpi_get(vpiUnit, unit)) {
      vpi_release_handle(unit);
      continue;
    }
    auto base = talos::test::findVPINamedMember(unit, vpiParameter, "BASE");
    ASSERT_NE(base, nullptr);
    int baseValue = readInt(base);
    bases.push_back(baseValue);
    ASSERT_NO_FATAL_FAILURE(checkTemplate(unit, base));
    EXPECT_EQ(lookup("unit_sum", unit), nullptr);
    auto closed =
        talos::test::findVPINamedMember(unit, vpiLetDecl, "unit_closed");
    ASSERT_NE(closed, nullptr);
    EXPECT_STREQ(vpi_get_str(vpiName, closed), "unit_closed");
    EXPECT_EQ(vpi_iterate(vpiSeqFormalDecl, closed), nullptr);
    vpiHandle body = vpi_handle(vpiExpr, closed);
    ASSERT_NE(body, nullptr);
    EXPECT_EQ(vpi_get(vpiType, body), vpiOperation);
    EXPECT_EQ(vpi_get(vpiOpType, body), vpiAddOp);
    vpiHandle operands = vpi_iterate(vpiOperand, body);
    ASSERT_NE(operands, nullptr);
    vpiHandle lhs = vpi_scan(operands);
    ASSERT_NE(lhs, nullptr);
    EXPECT_EQ(vpi_compare_objects(lhs, base), 1);
    vpiHandle rhs = vpi_scan(operands);
    ASSERT_NE(rhs, nullptr);
    EXPECT_EQ(readInt(rhs), baseValue + 3);
    EXPECT_EQ(vpi_scan(operands), nullptr);
    auto direct =
        talos::test::findVPINamedMember(unit, vpiLetDecl, "unit_direct");
    ASSERT_NE(direct, nullptr);
    vpiHandle directBody = vpi_handle(vpiExpr, direct);
    ASSERT_NE(directBody, nullptr);
    EXPECT_EQ(vpi_compare_objects(directBody, base), 1);
    auto sum = talos::test::findVPINamedMember(unit, vpiLetDecl, "unit_sum");
    ASSERT_NE(sum, nullptr);
    EXPECT_STREQ(vpi_get_str(vpiName, sum), "unit_sum");
    declarations.push_back(sum);
    vpiHandle formals = vpi_iterate(vpiSeqFormalDecl, sum);
    ASSERT_NE(formals, nullptr);
    vpiHandle owner = vpi_handle(vpiScope, sum);
    ASSERT_NE(owner, nullptr);
    EXPECT_EQ(vpi_compare_objects(owner, unit), 1);
    const char *names[] = {"left", "right", "extra"};
    for (auto [index, name] : llvm::enumerate(names)) {
      vpiHandle formal = vpi_scan(formals);
      ASSERT_NE(formal, nullptr);
      EXPECT_EQ(vpi_get(vpiType, formal), vpiSeqFormalDecl);
      EXPECT_EQ(vpi_get(vpiDirection, formal), vpiNoDirection);
      EXPECT_STREQ(vpi_get_str(vpiName, formal), name);
      vpiHandle type = vpi_handle(vpiTypespec, formal);
      if (index < 2) {
        ASSERT_NE(type, nullptr);
        EXPECT_EQ(vpi_get(vpiType, type), vpiIntTypespec);
        vpi_release_handle(type);
      } else {
        EXPECT_EQ(type, nullptr);
      }
      vpiHandle defaultValue = vpi_handle(vpiExpr, formal);
      if (index == 0) {
        EXPECT_EQ(defaultValue, nullptr);
      } else {
        ASSERT_NE(defaultValue, nullptr);
        EXPECT_EQ(readInt(defaultValue), baseValue);
        if (index == 1)
          EXPECT_EQ(vpi_compare_objects(defaultValue, base), 1);
        vpi_release_handle(defaultValue);
      }
      vpi_release_handle(formal);
    }
    EXPECT_EQ(vpi_scan(formals), nullptr);
    for (vpiHandle handle :
         {base, closed, body, lhs, rhs, direct, directBody, owner, unit})
      vpi_release_handle(handle);
  }
  llvm::sort(bases);
  EXPECT_EQ(bases, (std::vector<int>{1, 2}));
  ASSERT_EQ(declarations.size(), 2u);
  EXPECT_EQ(vpi_compare_objects(declarations[0], declarations[1]), 0);
  vpi_release_handle(declarations[0]);
  vpi_release_handle(declarations[1]);

  for (auto [scopeName, local, full] :
       {std::tuple{"top", "module_let", "top.module_let"},
        std::tuple{"let_pkg::", "from_package", "let_pkg::from_package"}}) {
    vpiHandle scope = lookup(scopeName);
    ASSERT_NE(scope, nullptr);
    vpiHandle lexical =
        talos::test::findVPINamedMember(scope, vpiLetDecl, local);
    ASSERT_NE(lexical, nullptr);
    vpiHandle named = lookup(full);
    ASSERT_NE(named, nullptr);
    EXPECT_EQ(vpi_compare_objects(lexical, named), 1);
    EXPECT_STREQ(vpi_get_str(vpiName, named), local);
    for (vpiHandle handle : {named, lexical, scope})
      vpi_release_handle(handle);
  }
}

TEST(GeneratedDesignDatabase, CompilationUnitLetsRead) {
  checkCompilationUnitLets(false);
}

TEST(GeneratedDesignDatabase, CompilationUnitLetsWritable) {
  checkCompilationUnitLets(true);
}

static void checkLetFillLiterals(bool twoState) {
  talos::EncodedSimulationDesign encoded;
  talos_rt_execution_descriptor_v1 execution{};
  ASSERT_NO_FATAL_FAILURE(
      encodeCompilationUnitFixture(twoState, encoded, execution));
  if (!twoState) {
    // Change the source digit while keeping its original numeric payload.
    std::vector<uint8_t> image(encoded.designDatabase.begin(),
                               encoded.designDatabase.end());
    HeaderView header(image.data());
    SemanticDirectoryView directory(image.data() + header.getReserved());
    bool changed = false;
    for (uint64_t index = 0; index != directory.getExpressionNodeCount();
         ++index) {
      auto *record = image.data() + directory.getExpressionNodeOffset() +
                     index * ExpressionNodeLayout.size;
      ExpressionNodeView node(record);
      if (node.getKind() != vpiConstant ||
          node.getCode() != vpiUnbasedLiteralCode("'1"))
        continue;
      ExpressionNodeWriter(record).setCode(vpiUnbasedLiteralCode("'0"));
      changed = true;
      break;
    }
    ASSERT_TRUE(changed);
    HeaderWriter(image.data()).setChecksum(imageChecksum(image));
    auto corrupt = execution;
    corrupt.design_database = image.data();
    EXPECT_EQ(talos_rt_v1_design_validate(&corrupt), TALOS_RT_INVALID_DESIGN);
  }

  talos_rt_context *runtime = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&execution, &runtime),
            TALOS_RT_OK);
  std::unique_ptr<talos_rt_context, decltype(&talos_rt_v1_context_destroy)>
      guard(runtime, talos_rt_v1_context_destroy);
  ASSERT_EQ(talos_rt_v1_vpi_startup(runtime, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(runtime), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(runtime), TALOS_RT_OK);
  auto checkLiteral = [](vpiHandle literal, const char *text,
                         const char *bits) {
    ASSERT_NE(literal, nullptr);
    EXPECT_EQ(vpi_get(vpiType, literal), vpiConstant);
    EXPECT_EQ(vpi_get(vpiConstType, literal), vpiIntConst);
    EXPECT_EQ(vpi_get(vpiSize, literal), std::strlen(bits));
    EXPECT_EQ(vpi_get(vpiSigned, literal), 0);
    EXPECT_STREQ(vpi_get_str(vpiDecompile, literal), text);
    s_vpi_value value{};
    value.format = vpiBinStrVal;
    vpi_get_value(literal, &value);
    EXPECT_EQ(vpi_chk_error(nullptr), 0);
    EXPECT_STREQ(value.value.str, bits);
  };
  auto operands = [](vpiHandle expression) {
    std::vector<vpiHandle> result;
    if (auto iterator = vpi_iterate(vpiOperand, expression))
      while (auto operand = vpi_scan(iterator))
        result.push_back(operand);
    return result;
  };
  auto body = [](const char *name) {
    auto declaration = talos::test::findVPIUnitMember(vpiLetDecl, name);
    if (!declaration)
      return vpiHandle{};
    auto expression = vpi_handle(vpiExpr, declaration);
    vpi_release_handle(declaration);
    return expression;
  };
  for (auto [name, text, bits] : {std::tuple{"keep_bits", "'1", "1"},
                                  std::tuple{"add_zero", "'0", "0"}}) {
    auto expression = body(name);
    ASSERT_NE(expression, nullptr);
    auto items = operands(expression);
    ASSERT_EQ(items.size(), 2u);
    ASSERT_NO_FATAL_FAILURE(checkLiteral(items[1], text, bits));
    const char *spelling = vpi_get_str(vpiDecompile, expression);
    ASSERT_NE(spelling, nullptr);
    EXPECT_TRUE(llvm::StringRef(spelling).ends_with(text));
    for (auto handle : items)
      vpi_release_handle(handle);
    vpi_release_handle(expression);
  }
  auto conditional = body("select_unknown");
  ASSERT_NE(conditional, nullptr);
  auto branches = operands(conditional);
  ASSERT_EQ(branches.size(), 3u);
  ASSERT_NO_FATAL_FAILURE(
      checkLiteral(branches[1], "'x", twoState ? "0" : "x"));
  ASSERT_NO_FATAL_FAILURE(
      checkLiteral(branches[2], "'z", twoState ? "0" : "z"));
  const char *spelling = vpi_get_str(vpiDecompile, conditional);
  ASSERT_NE(spelling, nullptr);
  EXPECT_TRUE(llvm::StringRef(spelling).ends_with(" ? 'x : 'z"));

  auto defaulted = talos::test::findVPIUnitMember(vpiLetDecl, "default_mask");
  ASSERT_NE(defaulted, nullptr);
  auto formal =
      talos::test::findVPINamedMember(defaulted, vpiSeqFormalDecl, "mask");
  ASSERT_NE(formal, nullptr);
  auto defaultValue = vpi_handle(vpiExpr, formal);
  ASSERT_NE(defaultValue, nullptr);
  auto defaultOperands = operands(defaultValue);
  ASSERT_EQ(defaultOperands.size(), 2u);
  ASSERT_NO_FATAL_FAILURE(checkLiteral(defaultOperands[1], "'1", "1"));

  vpiHandle top = vpi_handle_by_name(const_cast<char *>("top"), nullptr);
  ASSERT_NE(top, nullptr);
  vpiHandle processes = vpi_iterate(vpiProcess, top);
  ASSERT_NE(processes, nullptr);
  vpiHandle process = vpi_scan(processes);
  ASSERT_NE(process, nullptr);
  vpiHandle block = vpi_handle(vpiStmt, process);
  ASSERT_NE(block, nullptr);
  vpiHandle statements = vpi_iterate(vpiStmt, block);
  ASSERT_NE(statements, nullptr);
  vpiHandle assignment = vpi_scan(statements);
  ASSERT_NE(assignment, nullptr);
  vpiHandle widened = vpi_handle(vpiRhs, assignment);
  ASSERT_NO_FATAL_FAILURE(checkLiteral(widened, "'1", "1111111111"));

  for (const auto *group : {&branches, &defaultOperands})
    for (auto handle : *group)
      vpi_release_handle(handle);
  for (auto handle :
       {conditional, defaulted, formal, defaultValue, top, processes, process,
        block, statements, assignment, widened})
    vpi_release_handle(handle);
}

TEST(GeneratedDesignDatabase, LetFillLiterals) { checkLetFillLiterals(false); }

TEST(GeneratedDesignDatabase, LetFillLiteralsTwoState) {
  checkLetFillLiterals(true);
}

static void checkLetConcatenations(bool writable) {
  talos::EncodedSimulationDesign encoded;
  talos_rt_execution_descriptor_v1 execution{};
  ASSERT_NO_FATAL_FAILURE(
      encodeCompilationUnitFixture(writable, encoded, execution));
  talos_rt_context *runtime = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&execution, &runtime),
            TALOS_RT_OK);
  std::unique_ptr<talos_rt_context, decltype(&talos_rt_v1_context_destroy)>
      guard(runtime, talos_rt_v1_context_destroy);
  ASSERT_EQ(talos_rt_v1_vpi_startup(runtime, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(runtime), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(runtime), TALOS_RT_OK);

  auto collect = [](PLI_INT32 selector, vpiHandle expression) {
    std::vector<vpiHandle> result;
    if (vpiHandle iterator = vpi_iterate(selector, expression))
      while (vpiHandle item = vpi_scan(iterator))
        result.push_back(item);
    return result;
  };
  auto readInt = [](vpiHandle object) {
    s_vpi_value value{};
    value.format = vpiIntVal;
    vpi_get_value(object, &value);
    EXPECT_EQ(vpi_chk_error(nullptr), 0);
    return value.value.integer;
  };
  auto packed = talos::test::findVPIUnitMember(vpiLetDecl, "pack_fields");
  ASSERT_NE(packed, nullptr);
  auto formals = collect(vpiSeqFormalDecl, packed);
  ASSERT_EQ(formals.size(), 3u);
  auto body = vpi_handle(vpiExpr, packed);
  ASSERT_NE(body, nullptr);
  EXPECT_EQ(vpi_get(vpiType, body), vpiOperation);
  EXPECT_EQ(vpi_get(vpiOpType, body), vpiConcatOp);
  auto fields = collect(vpiOperand, body);
  ASSERT_EQ(fields.size(), 3u);
  EXPECT_EQ(readInt(fields[0]), 1);
  EXPECT_EQ(readInt(fields[2]), 0);
  EXPECT_EQ(vpi_get(vpiOpType, fields[1]), vpiMultiConcatOp);
  auto replicated = collect(vpiOperand, fields[1]);
  ASSERT_EQ(replicated.size(), 3u);
  EXPECT_EQ(vpi_get(vpiOpType, replicated[0]), vpiAddOp);
  auto multiplier = collect(vpiOperand, replicated[0]);
  ASSERT_EQ(multiplier.size(), 2u);
  EXPECT_EQ(vpi_compare_objects(multiplier[0], formals[0]), 1);
  EXPECT_EQ(readInt(multiplier[1]), 1);
  EXPECT_EQ(vpi_compare_objects(replicated[1], formals[1]), 1);
  EXPECT_EQ(vpi_get(vpiOpType, replicated[2]), vpiConcatOp);
  auto nested = collect(vpiOperand, replicated[2]);
  ASSERT_EQ(nested.size(), 1u);
  EXPECT_EQ(vpi_compare_objects(nested.front(), formals[2]), 1);
  const char *spelling = vpi_get_str(vpiDecompile, body);
  ASSERT_NE(spelling, nullptr);
  EXPECT_STREQ(spelling,
               "{ 1'b1 , { copies + 1 { left , { right } } } , 1'b0 }");

  auto defaulted = talos::test::findVPIUnitMember(vpiLetDecl, "default_word");
  ASSERT_NE(defaulted, nullptr);
  auto defaultFormals = collect(vpiSeqFormalDecl, defaulted);
  ASSERT_EQ(defaultFormals.size(), 3u);
  auto defaultValue = vpi_handle(vpiExpr, defaultFormals[2]);
  ASSERT_NE(defaultValue, nullptr);
  EXPECT_EQ(vpi_get(vpiOpType, defaultValue), vpiMultiConcatOp);
  auto defaultOperands = collect(vpiOperand, defaultValue);
  ASSERT_EQ(defaultOperands.size(), 3u);
  EXPECT_EQ(vpi_compare_objects(defaultOperands[0], defaultFormals[0]), 1);
  EXPECT_EQ(vpi_compare_objects(defaultOperands[1], defaultFormals[1]), 1);
  EXPECT_EQ(readInt(defaultOperands[2]), 1);

  auto zero = talos::test::findVPIUnitMember(vpiLetDecl, "zero_tail");
  ASSERT_NE(zero, nullptr);
  auto zeroBody = vpi_handle(vpiExpr, zero);
  ASSERT_NE(zeroBody, nullptr);
  auto zeroOperands = collect(vpiOperand, zeroBody);
  ASSERT_EQ(zeroOperands.size(), 2u);
  EXPECT_EQ(vpi_get(vpiOpType, zeroOperands[0]), vpiMultiConcatOp);
  auto zeroRepeat = collect(vpiOperand, zeroOperands[0]);
  ASSERT_EQ(zeroRepeat.size(), 2u);
  EXPECT_EQ(readInt(zeroRepeat[0]), 0);

  auto top = vpi_handle_by_name(const_cast<char *>("top"), nullptr);
  ASSERT_NE(top, nullptr);
  auto processes = collect(vpiProcess, top);
  ASSERT_EQ(processes.size(), 1u);
  auto block = vpi_handle(vpiStmt, processes.front());
  ASSERT_NE(block, nullptr);
  auto statements = collect(vpiStmt, block);
  ASSERT_FALSE(statements.empty());
  // IEEE 1800-2023 37.57 makes the call a let expr. Slang expands it in place
  // and keeps no call (Import/let-invocation-arguments-slang-xfail.sv), so the
  // right-hand side is the expanded concatenation.
  auto invocation = vpi_handle(vpiRhs, statements.front());
  ASSERT_NE(invocation, nullptr);
  EXPECT_EQ(vpi_get(vpiType, invocation), vpiOperation);
  EXPECT_EQ(readInt(invocation), 0xda);

  for (const auto *group :
       {&formals, &fields, &replicated, &multiplier, &nested, &defaultFormals,
        &defaultOperands, &zeroOperands, &zeroRepeat, &processes, &statements})
    for (auto handle : *group)
      vpi_release_handle(handle);
  for (auto handle : {packed, body, defaulted, defaultValue, zero, zeroBody,
                      top, block, invocation})
    vpi_release_handle(handle);
}

TEST(GeneratedDesignDatabase, LetConcatenationsRead) {
  checkLetConcatenations(false);
}

TEST(GeneratedDesignDatabase, LetConcatenationsWritable) {
  checkLetConcatenations(true);
}

static void checkZeroReplications(bool writable) {
  talos::EncodedSimulationDesign encoded;
  talos_rt_execution_descriptor_v1 execution{};
  ASSERT_NO_FATAL_FAILURE(
      encodeCompilationUnitFixture(writable, encoded, execution));
  if (!writable) {
    // The first zero repetition has a constant zero multiplier and a
    // constant one data operand. Swap the operands of this otherwise valid
    // node so image validation must reprove the zero multiplier.
    std::vector<uint8_t> image(encoded.designDatabase.begin(),
                               encoded.designDatabase.end());
    HeaderView header(image.data());
    SemanticDirectoryView directory(image.data() + header.getReserved());
    bool changed = false;
    for (uint64_t index = 0; index != directory.getExpressionTemplateCount();
         ++index) {
      ExpressionTemplateView recipe(image.data() +
                                    directory.getExpressionTemplateOffset() +
                                    index * ExpressionTemplateLayout.size);
      for (uint64_t n = recipe.getFirstNode(), end = n + recipe.getNodeCount();
           n != end; ++n) {
        ExpressionNodeView node(image.data() +
                                directory.getExpressionNodeOffset() +
                                n * ExpressionNodeLayout.size);
        if (!isVPIZeroReplication(node.getKind(), node.getCode(),
                                  node.getFrozenValueIndex()) ||
            node.getOperandCount() != 2)
          continue;
        auto *operand =
            image.data() + directory.getExpressionOperandOffset() +
            (uint64_t{recipe.getFirstOperand()} + node.getFirstOperand()) *
                ExpressionOperandLayout.size;
        uint32_t multiplier = ExpressionOperandView(operand).getTarget();
        uint32_t data =
            ExpressionOperandView(operand + ExpressionOperandLayout.size)
                .getTarget();
        if (data >= recipe.getNodeCount())
          continue;
        ExpressionNodeView literal(image.data() +
                                   directory.getExpressionNodeOffset() +
                                   (uint64_t{recipe.getFirstNode()} + data) *
                                       ExpressionNodeLayout.size);
        if (literal.getKind() != vpiConstant ||
            literal.getFrozenValueIndex() >= directory.getFrozenValueCount())
          continue;
        FrozenValueView frozen(image.data() + directory.getFrozenValueOffset() +
                               uint64_t{literal.getFrozenValueIndex()} *
                                   FrozenValueLayout.size);
        if (frozen.getBitWidth() != 1 || frozen.getPayloadSize() != 2)
          continue;
        auto *bits = image.data() + directory.getFrozenValuePayloadOffset() +
                     frozen.getPayloadOffset();
        if (bits[0] != 1 || bits[1] != 0)
          continue;
        ExpressionOperandWriter(operand).setTarget(data);
        ExpressionOperandWriter(operand + ExpressionOperandLayout.size)
            .setTarget(multiplier);
        changed = true;
        break;
      }
      if (changed)
        break;
    }
    ASSERT_TRUE(changed);
    HeaderWriter(image.data()).setChecksum(imageChecksum(image));
    auto corrupt = execution;
    corrupt.design_database = image.data();
    EXPECT_EQ(talos_rt_v1_design_validate(&corrupt), TALOS_RT_INVALID_DESIGN);
  }

  talos_rt_context *runtime = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&execution, &runtime),
            TALOS_RT_OK);
  std::unique_ptr<talos_rt_context, decltype(&talos_rt_v1_context_destroy)>
      guard(runtime, talos_rt_v1_context_destroy);
  ASSERT_EQ(talos_rt_v1_vpi_startup(runtime, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(runtime), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(runtime), TALOS_RT_OK);
  auto collect = [](PLI_INT32 selector, vpiHandle owner) {
    std::vector<vpiHandle> elements;
    if (auto iterator = vpi_iterate(selector, owner))
      while (auto element = vpi_scan(iterator))
        elements.push_back(element);
    return elements;
  };
  auto readInt = [](vpiHandle object) {
    s_vpi_value value{};
    value.format = vpiIntVal;
    vpi_get_value(object, &value);
    EXPECT_EQ(vpi_chk_error(nullptr), 0);
    return value.value.integer;
  };
  auto checkZero = [](vpiHandle object) {
    ASSERT_NE(object, nullptr);
    EXPECT_EQ(vpi_get(vpiType, object), vpiOperation);
    EXPECT_EQ(vpi_get(vpiOpType, object), vpiMultiConcatOp);
    EXPECT_EQ(vpi_get(vpiSize, object), 0);
    EXPECT_EQ(vpi_get(vpiSigned, object), 0);
    s_vpi_value value{};
    value.format = vpiBinStrVal;
    vpi_get_value(object, &value);
    EXPECT_EQ(vpi_chk_error(nullptr), 0);
    EXPECT_STREQ(value.value.str, "");
    value.format = vpiObjTypeVal;
    vpi_get_value(object, &value);
    EXPECT_EQ(vpi_chk_error(nullptr), 0);
    EXPECT_EQ(value.format, vpiVectorVal);
  };
  auto top = vpi_handle_by_name(const_cast<char *>("top"), nullptr);
  ASSERT_NE(top, nullptr);
  auto processes = collect(vpiProcess, top);
  ASSERT_EQ(processes.size(), 1u);
  auto block = vpi_handle(vpiStmt, processes.front());
  ASSERT_NE(block, nullptr);
  auto statements = collect(vpiStmt, block);
  std::vector<vpiHandle> assignments;
  for (auto statement : statements)
    if (vpi_get(vpiType, statement) == vpiAssignment)
      assignments.push_back(statement);
  ASSERT_EQ(assignments.size(), 4u);

  auto concat = vpi_handle(vpiRhs, assignments[0]);
  ASSERT_NE(concat, nullptr);
  EXPECT_EQ(vpi_get(vpiOpType, concat), vpiConcatOp);
  EXPECT_EQ(vpi_get(vpiSize, concat), 2);
  EXPECT_EQ(readInt(concat), 2);
  auto items = collect(vpiOperand, concat);
  ASSERT_EQ(items.size(), 2u);
  ASSERT_NO_FATAL_FAILURE(checkZero(items[0]));
  auto ignored = collect(vpiOperand, items[0]);
  ASSERT_EQ(ignored.size(), 2u);
  EXPECT_EQ(readInt(ignored[0]), 0);
  EXPECT_EQ(readInt(ignored[1]), 1);
  const char *spelling = vpi_get_str(vpiDecompile, concat);
  ASSERT_NE(spelling, nullptr);
  EXPECT_TRUE(llvm::StringRef(spelling).contains("1'b1"));

  auto nested = vpi_handle(vpiRhs, assignments[1]);
  ASSERT_NE(nested, nullptr);
  EXPECT_EQ(readInt(nested), 5);
  auto outer = collect(vpiOperand, nested);
  ASSERT_EQ(outer.size(), 2u);
  // The let call is reflected as its expanded concatenation: slang keeps no
  // call (Import/let-invocation-arguments-slang-xfail.sv).
  EXPECT_EQ(vpi_get(vpiType, outer[1]), vpiOperation);
  EXPECT_EQ(readInt(outer[1]), 1);

  auto repeat = vpi_handle(vpiRhs, assignments[2]);
  ASSERT_NE(repeat, nullptr);
  EXPECT_EQ(vpi_get(vpiOpType, repeat), vpiMultiConcatOp);
  EXPECT_EQ(readInt(repeat), 3);
  auto operands = collect(vpiOperand, repeat);
  ASSERT_EQ(operands.size(), 2u);
  EXPECT_EQ(readInt(operands[0]), 2);
  auto count = collect(vpiOperand, operands[0]);
  ASSERT_EQ(count.size(), 2u);
  ASSERT_NO_FATAL_FAILURE(checkZero(count[0]));

  for (const auto *group :
       {&processes, &statements, &items, &ignored, &outer, &operands, &count})
    for (auto handle : *group)
      vpi_release_handle(handle);
  for (auto handle : {top, block, concat, nested, repeat})
    vpi_release_handle(handle);
}

TEST(GeneratedDesignDatabase, ZeroReplicationsRead) {
  checkZeroReplications(false);
}

TEST(GeneratedDesignDatabase, ZeroReplicationsWritable) {
  checkZeroReplications(true);
}

static void checkCompilationUnitImports(bool writable) {
  talos::EncodedSimulationDesign encoded;
  talos_rt_execution_descriptor_v1 execution{};
  ASSERT_NO_FATAL_FAILURE(
      encodeCompilationUnitFixture(writable, encoded, execution));

  HeaderView header(encoded.designDatabase.data());
  SemanticDirectoryView directory(encoded.designDatabase.data() +
                                  header.getReserved());
  std::optional<uint64_t> firstImport, duplicateImport, consumerImport,
      consumerVariable;
  std::optional<uint32_t> unitVariable, importedVariable;
  auto packageName = [&](RelationView row) -> std::string_view {
    if (unpackRelationSourceTable(row.getSourceKindAndTable()) !=
        TableKind::StaticObject)
      return {};
    StaticObjectView object(encoded.designDatabase.data() +
                            directory.getStaticObjectOffset() +
                            row.getSourceIndex() * StaticObjectLayout.size);
    return reinterpret_cast<const char *>(encoded.designDatabase.data() +
                                          header.getStringOffset() +
                                          object.getName());
  };
  unsigned importCount = 0, nettypeInstanceRows = 0;
  for (uint64_t index = 0; index != header.getRelationCount(); ++index) {
    uint64_t offset = header.getRelationOffset() + index * RelationLayout.size;
    RelationView row(encoded.designDatabase.data() + offset);
    uint32_t kind = unpackRelationSourceKind(row.getSourceKindAndTable());
    if (row.getSelector() == vpiInstance &&
        !relationSourceIsIterate(row.getSourceKindAndTable())) {
      nettypeInstanceRows += kind == uint32_t(VPIObjectKind::NettypeDecl);
      EXPECT_NE(kind, vpiTask);
      EXPECT_NE(kind, vpiFunction);
    }
    if (kind != vpiPackage)
      continue;
    if (row.getSelector() == vpiVariables &&
        packageName(row) == "import_consumer::")
      consumerVariable = offset;
    if (row.getSelector() != vpiImport)
      continue;
    ++importCount;
    std::string_view name = packageName(row);
    if (name == "import_consumer::") {
      if (row.getOrdinal() == 0)
        consumerImport = offset;
      uint32_t target = row.getTargetIndexAndTable();
      if (unpackTableIndexKind(target) == TableKind::Object) {
        ObjectView object(encoded.designDatabase.data() +
                          header.getObjectOffset() +
                          unpackTableIndex(target) * ObjectLayout.size);
        if (unpackRecordKindPayload(object.getKindAndVPIKind()) == vpiIntVar)
          importedVariable = target;
      }
    }
    if (name != "$unit::")
      continue;
    if (row.getOrdinal() == 0 && !firstImport)
      firstImport = offset;
    if (row.getOrdinal() == 1 && firstImport && !duplicateImport)
      duplicateImport = offset;
  }
  EXPECT_EQ(importCount, 17u);
  EXPECT_EQ(nettypeInstanceRows, 1u);
  ASSERT_TRUE(firstImport && duplicateImport);
  auto replaceTarget = [&](uint64_t offset, uint32_t replacement) {
    std::vector<uint8_t> image(encoded.designDatabase.begin(),
                               encoded.designDatabase.end());
    RelationWriter(image.data() + offset).setTargetIndexAndTable(replacement);
    HeaderWriter(image.data()).setChecksum(imageChecksum(image));
    auto corrupt = execution;
    corrupt.design_database = image.data();
    EXPECT_EQ(talos_rt_v1_design_validate(&corrupt), TALOS_RT_INVALID_DESIGN);
  };
  RelationView first(encoded.designDatabase.data() + *firstImport);
  replaceTarget(*duplicateImport, first.getTargetIndexAndTable());
  // The replacement below is from a package-shaped scope but belongs to a
  // compilation unit. Select one from an actual unit relation.
  for (uint64_t index = 0; index != header.getRelationCount(); ++index) {
    RelationView row(encoded.designDatabase.data() +
                     header.getRelationOffset() + index * RelationLayout.size);
    if (row.getSourceKindAndTable() == first.getSourceKindAndTable() &&
        row.getSourceIndex() == first.getSourceIndex() &&
        row.getSelector() == vpiVariables) {
      unitVariable = row.getTargetIndexAndTable();
      break;
    }
  }
  ASSERT_TRUE(unitVariable);
  replaceTarget(*firstImport, *unitVariable);
  ASSERT_TRUE(consumerImport && consumerVariable && importedVariable);
  RelationView ownVariable(encoded.designDatabase.data() + *consumerVariable);
  replaceTarget(*consumerImport, ownVariable.getTargetIndexAndTable());
  // Even a second declaration inventory for the original imported variable
  // cannot prove that the consuming package owns the declaration.
  replaceTarget(*consumerVariable, *importedVariable);

  talos_rt_context *runtime = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&execution, &runtime),
            TALOS_RT_OK);
  std::unique_ptr<talos_rt_context, decltype(&talos_rt_v1_context_destroy)>
      guard(runtime, talos_rt_v1_context_destroy);
  ASSERT_EQ(talos_rt_v1_vpi_startup(runtime, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(runtime), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(runtime), TALOS_RT_OK);
  auto lookup = [](const char *name, vpiHandle scope = nullptr) {
    return vpi_handle_by_name(const_cast<char *>(name), scope);
  };
  vpiHandle origin = lookup("import_origin::");
  vpiHandle facade = lookup("import_facade::");
  ASSERT_NE(origin, nullptr);
  ASSERT_NE(facade, nullptr);
  vpiHandle statusType =
      talos::test::findVPINamedMember(origin, vpiTypedef, "status_t");
  ASSERT_NE(statusType, nullptr);
  llvm::StringMap<vpiHandle> expected{
      {"OTHER", talos::test::findVPINamedMember(facade, vpiParameter, "OTHER")},
      {"READY",
       talos::test::findVPINamedMember(statusType, vpiEnumConst, "READY")},
      {"from_origin",
       talos::test::findVPINamedMember(origin, vpiTaskFunc, "from_origin")},
      {"payload_t",
       talos::test::findVPINamedMember(
           origin, static_cast<PLI_INT32>(VPIRelationKind::NetTypedefRel),
           "payload_t")},
      {"shared", lookup("import_origin::shared")},
      {"status_t", statusType},
      {"wire_value", lookup("import_origin::wire_value")}};
  for (auto &entry : expected)
    ASSERT_NE(entry.second, nullptr) << entry.first().str();
  EXPECT_EQ(lookup("import_facade::from_origin"), nullptr);
  EXPECT_EQ(lookup("shared"), nullptr);
  for (const char *name : {"top", "top.io", "top.pr"}) {
    vpiHandle instance = lookup(name);
    ASSERT_NE(instance, nullptr) << name;
    for (auto [selector, memberName] :
         {std::pair<int, const char *>{vpiTaskFunc, "local_subroutine"},
          {static_cast<int>(VPIRelationKind::NetTypedefRel), "LocalNet"}}) {
      auto member =
          talos::test::findVPINamedMember(instance, selector, memberName);
      ASSERT_NE(member, nullptr) << name << "." << memberName;
      vpiHandle owner = vpi_handle(vpiInstance, member);
      ASSERT_NE(owner, nullptr);
      EXPECT_EQ(vpi_compare_objects(owner, instance), 1);
      vpi_release_handle(owner);
      vpi_release_handle(member);
    }
    vpi_release_handle(instance);
  }

  auto checkImports = [&](vpiHandle scope,
                          const std::vector<std::string> &expectedNames) {
    vpiHandle imports = vpi_iterate(vpiImport, scope);
    ASSERT_NE(imports, nullptr);
    auto owner = vpi_handle(vpiUse, imports);
    ASSERT_NE(owner, nullptr);
    EXPECT_EQ(vpi_compare_objects(owner, scope), 1);
    vpi_release_handle(owner);
    std::vector<std::string> names;
    while (vpiHandle imported = vpi_scan(imports)) {
      const char *name = vpi_get_str(vpiName, imported);
      ASSERT_NE(name, nullptr);
      names.emplace_back(name);
      EXPECT_EQ(lookup(names.back().c_str(), scope), nullptr);
      if (names.back() == "ANON_READY") {
        EXPECT_EQ(vpi_get(vpiType, imported), vpiEnumConst);
        vpiHandle type = vpi_handle(vpiEnumTypespec, imported);
        ASSERT_NE(type, nullptr);
        vpiHandle instance = vpi_handle(vpiInstance, type);
        ASSERT_NE(instance, nullptr);
        EXPECT_EQ(vpi_compare_objects(instance, origin), 1);
        s_vpi_value value{};
        value.format = vpiIntVal;
        vpi_get_value(imported, &value);
        EXPECT_EQ(value.value.integer, 21);
        vpi_release_handle(instance);
        vpi_release_handle(type);
        vpi_release_handle(imported);
        continue;
      }
      auto original = expected.find(names.back());
      ASSERT_NE(original, expected.end()) << names.back();
      EXPECT_EQ(vpi_compare_objects(imported, original->second), 1);
      if (names.back() == "from_origin" || names.back() == "payload_t") {
        vpiHandle owner = vpi_handle(vpiInstance, imported);
        ASSERT_NE(owner, nullptr);
        EXPECT_EQ(vpi_compare_objects(owner, origin), 1);
        vpi_release_handle(owner);
      }
      if (names.back() == "shared" && writable) {
        s_vpi_value value{};
        value.format = vpiIntVal;
        value.value.integer = 42;
        vpi_put_value(imported, &value, nullptr, vpiNoDelay);
        EXPECT_EQ(vpi_chk_error(nullptr), 0);
        vpi_get_value(original->second, &value);
        EXPECT_EQ(value.value.integer, 42);
      }
      vpi_release_handle(imported);
    }
    llvm::sort(names);
    EXPECT_EQ(names, expectedNames);
  };

  auto consumer = lookup("import_consumer::");
  ASSERT_NE(consumer, nullptr);
  EXPECT_EQ(lookup("import_consumer::shared"), nullptr);
  EXPECT_EQ(lookup("import_consumer::from_origin"), nullptr);
  ASSERT_NO_FATAL_FAILURE(
      checkImports(consumer, {"ANON_READY", "OTHER", "READY", "from_origin",
                              "shared", "status_t"}));
  ASSERT_NO_FATAL_FAILURE(checkImports(facade, {"from_origin"}));
  auto exported = lookup("import_named_export::");
  ASSERT_NE(exported, nullptr);
  ASSERT_NO_FATAL_FAILURE(checkImports(exported, {"wire_value"}));
  EXPECT_EQ(lookup("import_named_export::wire_value"), nullptr);

  unsigned unitCount = 0;
  vpiHandle roots = vpi_iterate(vpiInstance, nullptr);
  ASSERT_NE(roots, nullptr);
  while (vpiHandle unit = vpi_scan(roots)) {
    if (vpi_get(vpiType, unit) != vpiPackage || !vpi_get(vpiUnit, unit)) {
      if (!vpi_compare_objects(unit, consumer) &&
          !vpi_compare_objects(unit, facade) &&
          !vpi_compare_objects(unit, exported))
        EXPECT_EQ(vpi_iterate(vpiImport, unit), nullptr);
      vpi_release_handle(unit);
      continue;
    }
    ++unitCount;
    auto local =
        talos::test::findVPINamedMember(unit, vpiVariables, "local_global");
    if (local) {
      vpi_release_handle(local);
      ASSERT_NO_FATAL_FAILURE(
          checkImports(unit, {"ANON_READY", "READY", "payload_t", "shared",
                              "status_t", "wire_value"}));
    } else {
      ASSERT_NO_FATAL_FAILURE(
          checkImports(unit, {"OTHER", "from_origin", "shared"}));
    }
    vpi_release_handle(unit);
  }
  EXPECT_EQ(unitCount, 2u);
  vpi_release_handle(consumer);
  vpi_release_handle(exported);
  for (auto &entry : expected)
    vpi_release_handle(entry.second);
  vpi_release_handle(origin);
  vpi_release_handle(facade);
}

TEST(GeneratedDesignDatabase, CompilationUnitImportsRead) {
  checkCompilationUnitImports(false);
}

TEST(GeneratedDesignDatabase, CompilationUnitImportsWritable) {
  checkCompilationUnitImports(true);
}

static void checkElaboratedImports(bool writable) {
  talos::EncodedSimulationDesign encoded;
  talos_rt_execution_descriptor_v1 execution{};
  ASSERT_NO_FATAL_FAILURE(
      encodeCompilationUnitFixture(writable, encoded, execution));
  HeaderView header(encoded.designDatabase.data());
  unsigned rows = 0;
  for (uint64_t index = 0; index != header.getRelationCount(); ++index) {
    RelationView row(encoded.designDatabase.data() +
                     header.getRelationOffset() + index * RelationLayout.size);
    rows += row.getSelector() == vpiImport;
  }
  EXPECT_EQ(rows, 25u);

  talos_rt_context *runtime = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&execution, &runtime),
            TALOS_RT_OK);
  std::unique_ptr<talos_rt_context, decltype(&talos_rt_v1_context_destroy)>
      guard(runtime, talos_rt_v1_context_destroy);
  ASSERT_EQ(talos_rt_v1_vpi_startup(runtime, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(runtime), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(runtime), TALOS_RT_OK);
  auto lookup = [](const char *name, vpiHandle scope = nullptr) {
    return vpi_handle_by_name(const_cast<char *>(name), scope);
  };
  auto checkImports = [&](vpiHandle scope,
                          const std::vector<std::string> &expected) {
    ASSERT_NE(scope, nullptr);
    vpiHandle imports = vpi_iterate(vpiImport, scope);
    if (expected.empty()) {
      EXPECT_EQ(imports, nullptr);
      EXPECT_EQ(vpi_chk_error(nullptr), 0);
      return;
    }
    ASSERT_NE(imports, nullptr);
    auto use = vpi_handle(vpiUse, imports);
    ASSERT_NE(use, nullptr);
    EXPECT_EQ(vpi_compare_objects(use, scope), 1);
    vpi_release_handle(use);
    std::vector<std::string> names;
    while (vpiHandle imported = vpi_scan(imports)) {
      auto local = vpi_get_str(vpiName, imported);
      ASSERT_NE(local, nullptr);
      std::string localName(local);
      auto canonicalName = llvm::find_if(expected, [&](llvm::StringRef name) {
        return name.rsplit("::").second == localName;
      });
      ASSERT_NE(canonicalName, expected.end()) << localName;
      names.push_back(*canonicalName);
      uint32_t kind = vpi_get(vpiType, imported);
      bool nettype = kind == uint32_t(VPIObjectKind::NettypeDecl);
      bool typespec =
          vpiObjectSetContains(VPIObjectSetID::TypedefTargetObjects, kind);
      vpiHandle original = nullptr;
      if (nettype || typespec) {
        auto provider = llvm::StringRef(*canonicalName).rsplit("::").first;
        auto owner = lookup((provider + "::").str().c_str());
        ASSERT_NE(owner, nullptr);
        auto selector =
            nettype ? static_cast<PLI_INT32>(VPIRelationKind::NetTypedefRel)
            : kind == vpiTypeParameter ? vpiTypeParameter
                                       : vpiTypedef;
        original =
            talos::test::findVPINamedMember(owner, selector, localName.c_str());
        vpi_release_handle(owner);
      } else {
        EXPECT_STREQ(vpi_get_str(vpiFullName, imported),
                     canonicalName->c_str());
        original = lookup(canonicalName->c_str());
      }
      ASSERT_NE(original, nullptr) << names.back();
      EXPECT_EQ(vpi_compare_objects(original, imported), 1);
      EXPECT_EQ(lookup(localName.c_str(), scope), nullptr);
      if (writable && names.back() == "routine_origin::routine_value") {
        s_vpi_value value{};
        value.format = vpiIntVal;
        value.value.integer = 17;
        vpi_put_value(imported, &value, nullptr, vpiNoDelay);
        EXPECT_EQ(vpi_chk_error(nullptr), 0);
        vpi_get_value(original, &value);
        EXPECT_EQ(vpi_chk_error(nullptr), 0);
        EXPECT_EQ(value.value.integer, 17);
      }
      vpi_release_handle(original);
      vpi_release_handle(imported);
    }
    llvm::sort(names);
    EXPECT_EQ(names, expected);
  };
  auto checkNamedScope = [&](const char *name,
                             const std::vector<std::string> &expected) {
    SCOPED_TRACE(name);
    auto scope = lookup(name);
    ASSERT_NE(scope, nullptr);
    checkImports(scope, expected);
    for (const auto &imported : expected) {
      auto localName = llvm::StringRef(imported).rsplit("::").second;
      std::string qualified = std::string(name) + "." + localName.str();
      EXPECT_EQ(lookup(qualified.c_str()), nullptr);
    }
    vpi_release_handle(scope);
  };
  auto roots = vpi_iterate(vpiInstance, nullptr);
  ASSERT_NE(roots, nullptr);
  unsigned units = 0;
  while (auto root = vpi_scan(roots)) {
    if (vpi_get(vpiType, root) == vpiPackage && vpi_get(vpiUnit, root)) {
      ++units;
      checkImports(root, {"unit_origin::UNIT_WIDTH"});
    }
    vpi_release_handle(root);
  }
  EXPECT_EQ(units, 1u);
  checkNamedScope("top", {"local_origin::signal_t"});
  for (const char *instance : {"top.used", "top.clone"}) {
    checkNamedScope(instance, {"leaf_origin::ACTIVE_WIDTH",
                               "leaf_origin::EXPLICIT_ACTIVE",
                               "leaf_origin::HEADER_WIDTH"});
    std::string branch = std::string(instance) + ".active";
    checkNamedScope(
        branch.c_str(),
        {"implicit_origin::incoming", "implicit_origin::wildcard_only",
         "local_origin::GENERATE_WIDTH", "local_origin::callee_value",
         "pattern_origin::byte_key_t", "pattern_origin::nibble_t"});
    for (const char *suffix :
         {".connected", ".by_wildcard", ".distinct_wildcard"})
      checkNamedScope((branch + suffix).c_str(), {});
    checkNamedScope((branch + ".routine").c_str(),
                    {"routine_origin::routine_value"});
  }
  checkNamedScope("top.iface",
                  {"local_origin::IFACE_WIDTH", "local_origin::signal_t"});
  checkNamedScope("top.prog", {"local_origin::PROGRAM_WIDTH"});
}

TEST(GeneratedDesignDatabase, ElaboratedImportsRead) {
  checkElaboratedImports(false);
}

TEST(GeneratedDesignDatabase, ElaboratedImportsWritable) {
  checkElaboratedImports(true);
}

TEST(GeneratedDesignDatabase, CompilationUnitClassIdentities) {
  talos::EncodedSimulationDesign encoded;
  talos_rt_execution_descriptor_v1 execution{};
  ASSERT_NO_FATAL_FAILURE(
      encodeCompilationUnitFixture(true, encoded, execution));
  talos_rt_context *runtime = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&execution, &runtime),
            TALOS_RT_OK);
  std::unique_ptr<talos_rt_context, decltype(&talos_rt_v1_context_destroy)>
      guard(runtime, talos_rt_v1_context_destroy);
  ASSERT_EQ(talos_rt_v1_vpi_startup(runtime, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(runtime), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(runtime), TALOS_RT_OK);

  auto lookup = [](const char *name) {
    return vpi_handle_by_name(const_cast<char *>(name), nullptr);
  };
  EXPECT_EQ(lookup("$unit::Item"), nullptr);
  EXPECT_EQ(lookup("$unit::Item::run"), nullptr);
  EXPECT_EQ(lookup("Item"), nullptr);
  EXPECT_EQ(lookup("$unit::ProgramItem"), nullptr);
  EXPECT_EQ(lookup("program_value"), nullptr);

  std::vector<vpiHandle> items, methods, nestedClasses, generics, programItems,
      programFunctions;
  unsigned explicitConstructors = 0;
  vpiHandle instances = vpi_iterate(vpiInstance, nullptr);
  ASSERT_NE(instances, nullptr);
  while (vpiHandle unit = vpi_scan(instances)) {
    if (vpi_get(vpiType, unit) != vpiPackage || !vpi_get(vpiUnit, unit)) {
      vpi_release_handle(unit);
      continue;
    }
    auto item = talos::test::findVPINamedMember(unit, vpiClassDefn, "Item");
    ASSERT_NE(item, nullptr);
    EXPECT_STREQ(vpi_get_str(vpiFullName, item), "$unit::Item");
    vpiHandle owner = vpi_handle(vpiInstance, item);
    ASSERT_NE(owner, nullptr);
    EXPECT_EQ(vpi_compare_objects(owner, unit), 1);
    vpi_release_handle(owner);
    items.push_back(item);
    auto method = talos::test::findVPINamedMember(item, vpiMethods, "run");
    ASSERT_NE(method, nullptr);
    EXPECT_STREQ(vpi_get_str(vpiFullName, method), "$unit::Item::run");
    vpiHandle instance = vpi_handle(vpiInstance, method);
    ASSERT_NE(instance, nullptr);
    EXPECT_EQ(vpi_compare_objects(instance, unit), 1);
    vpi_release_handle(instance);
    methods.push_back(method);
    if (auto constructor =
            talos::test::findVPINamedMember(item, vpiMethods, "new")) {
      ++explicitConstructors;
      EXPECT_STREQ(vpi_get_str(vpiFullName, constructor), "$unit::Item::new");
      vpi_release_handle(constructor);
    }
    auto nested =
        talos::test::findVPINamedMember(item, vpiInternalScope, "Nested");
    ASSERT_NE(nested, nullptr);
    EXPECT_STREQ(vpi_get_str(vpiFullName, nested), "$unit::Item::Nested");
    nestedClasses.push_back(nested);
    auto generic =
        talos::test::findVPINamedMember(unit, vpiClassDefn, "Generic");
    ASSERT_NE(generic, nullptr);
    vpiHandle specializations = vpi_iterate(vpiClassTypespec, generic);
    ASSERT_NE(specializations, nullptr);
    vpiHandle specialization = vpi_scan(specializations);
    ASSERT_NE(specialization, nullptr);
    EXPECT_STREQ(vpi_get_str(vpiName, specialization), "Generic#(4)");
    EXPECT_EQ(vpi_scan(specializations), nullptr);
    vpiHandle definition = vpi_handle(vpiClassDefn, specialization);
    ASSERT_NE(definition, nullptr);
    EXPECT_EQ(vpi_compare_objects(definition, generic), 1);
    generics.push_back(specialization);
    vpi_release_handle(definition);
    vpi_release_handle(generic);
    auto programItem =
        talos::test::findVPINamedMember(unit, vpiClassDefn, "ProgramItem");
    ASSERT_NE(programItem, nullptr);
    EXPECT_STREQ(vpi_get_str(vpiFullName, programItem), "$unit::ProgramItem");
    programItems.push_back(programItem);
    auto programFunction =
        talos::test::findVPINamedMember(unit, vpiTaskFunc, "program_value");
    ASSERT_NE(programFunction, nullptr);
    EXPECT_STREQ(vpi_get_str(vpiFullName, programFunction),
                 "$unit::program_value");
    programFunctions.push_back(programFunction);
    vpi_release_handle(unit);
  }
  EXPECT_EQ(explicitConstructors, 1u);
  for (const auto *objects : {&items, &methods, &nestedClasses, &generics,
                              &programItems, &programFunctions}) {
    ASSERT_EQ(objects->size(), 2u);
    EXPECT_EQ(vpi_compare_objects((*objects)[0], (*objects)[1]), 0);
    for (vpiHandle object : *objects)
      vpi_release_handle(object);
  }

  vpiHandle package = lookup("shared::");
  ASSERT_NE(package, nullptr);
  for (std::string_view name : {"Wrapper", "Outer"}) {
    auto declaration =
        talos::test::findVPINamedMember(package, vpiClassDefn, name);
    ASSERT_NE(declaration, nullptr);
    vpiHandle types = vpi_iterate(vpiClassTypespec, declaration);
    ASSERT_NE(types, nullptr);
    std::array<vpiHandle, 2> specializations{vpi_scan(types), vpi_scan(types)};
    ASSERT_NE(specializations[0], nullptr);
    ASSERT_NE(specializations[1], nullptr);
    EXPECT_EQ(vpi_scan(types), nullptr);
    EXPECT_EQ(vpi_compare_objects(specializations[0], specializations[1]), 0);
    std::array<vpiHandle, 2> counters;
    for (auto [index, specialization] : llvm::enumerate(specializations)) {
      if (name == "Wrapper") {
        EXPECT_STREQ(vpi_get_str(vpiName, specialization), "Wrapper#(Item)");
        auto method =
            talos::test::findVPINamedMember(specialization, vpiMethods, "run");
        ASSERT_NE(method, nullptr);
        EXPECT_STREQ(vpi_get_str(vpiFullName, method),
                     "shared::Wrapper#(Item)::run");
        vpiHandle instance = vpi_handle(vpiInstance, method);
        ASSERT_NE(instance, nullptr);
        EXPECT_EQ(vpi_compare_objects(instance, package), 1);
        vpi_release_handle(instance);
        vpi_release_handle(method);
      }
      auto definition = vpi_handle(vpiClassDefn, specialization);
      ASSERT_NE(definition, nullptr);
      EXPECT_EQ(vpi_compare_objects(definition, declaration), 1);
      vpi_release_handle(definition);
      counters[index] = talos::test::findVPINamedMember(specialization,
                                                        vpiVariables, "calls");
      ASSERT_NE(counters[index], nullptr);
      s_vpi_value value{};
      value.format = vpiIntVal;
      value.value.integer = 17 + index;
      vpi_put_value(counters[index], &value, nullptr, vpiNoDelay);
      EXPECT_EQ(vpi_chk_error(nullptr), 0);
      vpi_release_handle(specialization);
    }
    for (auto [index, counter] : llvm::enumerate(counters)) {
      s_vpi_value value{};
      value.format = vpiIntVal;
      vpi_get_value(counter, &value);
      EXPECT_EQ(value.value.integer, 17 + static_cast<int>(index));
      vpi_release_handle(counter);
    }
    vpi_release_handle(declaration);
  }
  auto label = talos::test::findVPINamedMember(package, vpiClassDefn, "Label");
  ASSERT_NE(label, nullptr);
  auto nestedLabel =
      talos::test::findVPINamedMember(label, vpiInternalScope, "Nested");
  ASSERT_NE(nestedLabel, nullptr);
  for (auto [declaration, expected] :
       {std::pair{label, R"(Label#("room.one::north\\"))"},
        std::pair{nestedLabel, R"(Nested#("view.two::\"west\""))"}}) {
    vpiHandle types = vpi_iterate(vpiClassTypespec, declaration);
    ASSERT_NE(types, nullptr);
    vpiHandle specialization = vpi_scan(types);
    ASSERT_NE(specialization, nullptr);
    EXPECT_STREQ(vpi_get_str(vpiName, specialization), expected);
    EXPECT_EQ(vpi_scan(types), nullptr);
    vpi_release_handle(specialization);
    vpi_release_handle(declaration);
  }
  vpiHandle channel = lookup("shared::label_channel");
  ASSERT_NE(channel, nullptr);
  vpiHandle mailbox = vpi_handle(vpiTypespec, channel);
  ASSERT_NE(mailbox, nullptr);
  EXPECT_EQ(vpi_get(vpiClassType, mailbox), vpiMailboxClass);
  EXPECT_STREQ(vpi_get_str(vpiName, mailbox),
               R"(mailbox#(Message#("mail.one::south")))");
  EXPECT_EQ(vpi_handle(vpiClassDefn, mailbox), nullptr);
  vpi_release_handle(mailbox);
  vpi_release_handle(channel);
  vpi_release_handle(package);
}

TEST(GeneratedDesignDatabase, ClassParameters) {
  const char *inputPath = std::getenv("TALOS_TEST_INPUT");
  ASSERT_NE(inputPath, nullptr);
  mlir::DialectRegistry registry;
  registry.insert<mlir::arith::ArithDialect, mlir::cf::ControlFlowDialect,
                  talos::schedule::ScheduleDialect,
                  talos::sim::TalosSimulationDialect>();
  mlir::MLIRContext context(registry);
  auto module = mlir::parseSourceFile<mlir::ModuleOp>(inputPath, &context);
  ASSERT_TRUE(module);
  auto design = *module->getOps<talos::sim::SimDesignOp>().begin();
  talos::SimulationBytecodeOptions options;
  options.vpi = "read";
  auto encoded = talos::encodeSimulationDesign(design, options);
  ASSERT_TRUE(mlir::succeeded(encoded));
  uint64_t bytecodeChecksum = 0;
  for (unsigned byte = 0; byte != 8; ++byte)
    bytecodeChecksum |= uint64_t{encoded->bytecode[32 + byte]} << (byte * 8);
  talos_rt_execution_descriptor_v1 execution{TALOS_RT_VERSION,
                                             encoded->executionFlags,
                                             0,
                                             encoded->bytecode.data(),
                                             encoded->bytecode.size(),
                                             encoded->designDatabase.data(),
                                             encoded->designDatabase.size(),
                                             encoded->stateBitCount,
                                             bytecodeChecksum,
                                             nullptr,
                                             0,
                                             0,
                                             0,
                                             nullptr,
                                             0,
                                             nullptr,
                                             0};
  ASSERT_EQ(talos_rt_v1_design_validate(&execution), TALOS_RT_OK);
  talos_rt_context *runtime = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&execution, &runtime),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(runtime, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(runtime), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(runtime), TALOS_RT_OK);
  vpiHandle definition = talos::test::findVPIUnitMember(vpiClassDefn, "C");
  vpiHandle alias = talos::test::findVPIUnitMember(vpiTypedef, "word");
  ASSERT_NE(definition, nullptr);
  ASSERT_NE(alias, nullptr);
  vpiHandle unit = vpi_handle(vpiInstance, definition);
  ASSERT_NE(unit, nullptr);
  EXPECT_EQ(vpi_get(vpiUnit, unit), 1);
  vpiHandle types = vpi_iterate(vpiClassTypespec, definition);
  ASSERT_NE(types, nullptr);
  vpiHandle canonical = vpi_scan(types);
  ASSERT_NE(canonical, nullptr);
  EXPECT_EQ(vpi_scan(types), nullptr);
  std::vector<vpiHandle> parameters;
  for (vpiHandle owner : {definition, canonical}) {
    vpiHandle iterator = vpi_iterate(vpiParameter, owner);
    ASSERT_NE(iterator, nullptr);
    vpiHandle value = vpi_scan(iterator);
    vpiHandle type = vpi_scan(iterator);
    ASSERT_NE(value, nullptr);
    ASSERT_NE(type, nullptr);
    EXPECT_EQ(vpi_scan(iterator), nullptr);
    EXPECT_EQ(vpi_get(vpiType, value), vpiParameter);
    EXPECT_EQ(vpi_get(vpiType, type), vpiTypeParameter);
    vpiHandle typeInstance = vpi_handle(vpiInstance, type);
    ASSERT_NE(typeInstance, nullptr);
    EXPECT_EQ(vpi_compare_objects(typeInstance, unit), 1);
    vpi_release_handle(typeInstance);
    EXPECT_STREQ(vpi_get_str(vpiName, value), "P");
    EXPECT_STREQ(vpi_get_str(vpiName, type), "T");
    EXPECT_STREQ(vpi_get_str(vpiFullName, type), "$unit::C::T");
    EXPECT_EQ(vpi_get(vpiLocalParam, value), 1);
    EXPECT_EQ(vpi_get(vpiLocalParam, type), 1);
    s_vpi_value actual{};
    actual.format = vpiIntVal;
    vpi_get_value(value, &actual);
    EXPECT_EQ(actual.value.integer, 7);
    for (vpiHandle parameter : {value, type}) {
      vpiHandle declared = vpi_handle(vpiTypespec, parameter);
      ASSERT_NE(declared, nullptr);
      EXPECT_EQ(vpi_compare_objects(declared, alias), 1);
      EXPECT_EQ(vpi_free_object(declared), 1);
      vpiHandle scope = vpi_handle(vpiScope, parameter);
      ASSERT_NE(scope, nullptr);
      EXPECT_EQ(vpi_compare_objects(scope, owner), 1);
      EXPECT_EQ(vpi_free_object(scope), 1);
      parameters.push_back(parameter);
    }
  }
  EXPECT_EQ(vpi_compare_objects(parameters[0], parameters[2]), 0);
  EXPECT_EQ(vpi_compare_objects(parameters[1], parameters[3]), 0);
  vpiHandle generic = talos::test::findVPIUnitMember(vpiClassDefn, "G");
  ASSERT_NE(generic, nullptr);
  vpiHandle specializations = vpi_iterate(vpiClassTypespec, generic);
  ASSERT_NE(specializations, nullptr);
  std::vector<int> effectiveKinds;
  while (vpiHandle specialization = vpi_scan(specializations)) {
    vpiHandle iterator = vpi_iterate(vpiParameter, specialization);
    ASSERT_NE(iterator, nullptr);
    vpiHandle type = vpi_scan(iterator);
    ASSERT_NE(type, nullptr);
    EXPECT_EQ(vpi_scan(iterator), nullptr);
    EXPECT_EQ(vpi_get(vpiType, type), vpiTypeParameter);
    EXPECT_EQ(vpi_get(vpiLocalParam, type), 0);
    EXPECT_STREQ(vpi_get_str(vpiName, type), "T");
    vpiHandle typeInstance = vpi_handle(vpiInstance, type);
    ASSERT_NE(typeInstance, nullptr);
    EXPECT_EQ(vpi_compare_objects(typeInstance, unit), 1);
    vpi_release_handle(typeInstance);
    vpiHandle declared = vpi_handle(vpiTypespec, type);
    ASSERT_NE(declared, nullptr);
    int effectiveKind = vpi_get(vpiType, declared);
    effectiveKinds.push_back(effectiveKind);
    EXPECT_STREQ(vpi_get_str(vpiFullName, type), effectiveKind == vpiIntTypespec
                                                     ? "$unit::G#(int)::T"
                                                     : "$unit::G#(bit)::T");
    vpiHandle scope = vpi_handle(vpiScope, type);
    ASSERT_NE(scope, nullptr);
    EXPECT_EQ(vpi_compare_objects(scope, specialization), 1);
    EXPECT_EQ(vpi_free_object(scope), 1);
    EXPECT_EQ(vpi_free_object(declared), 1);
    EXPECT_EQ(vpi_free_object(type), 1);
    EXPECT_EQ(vpi_free_object(specialization), 1);
  }
  vpi_release_handle(unit);
  llvm::sort(effectiveKinds);
  EXPECT_EQ(effectiveKinds, (std::vector<int>{vpiIntTypespec, vpiBitTypespec}));
  EXPECT_EQ(vpi_free_object(generic), 1);
  for (vpiHandle parameter : parameters)
    EXPECT_EQ(vpi_free_object(parameter), 1);
  EXPECT_EQ(vpi_free_object(alias), 1);
  EXPECT_EQ(vpi_free_object(canonical), 1);
  EXPECT_EQ(vpi_free_object(definition), 1);
  talos_rt_v1_context_destroy(runtime);
}

TEST(GeneratedDesignDatabase, LiveClassMembers) {
  const char *inputPath = std::getenv("TALOS_TEST_INPUT");
  ASSERT_NE(inputPath, nullptr);
  mlir::DialectRegistry registry;
  registry.insert<mlir::arith::ArithDialect, mlir::cf::ControlFlowDialect,
                  talos::schedule::ScheduleDialect,
                  talos::sim::TalosSimulationDialect>();
  mlir::MLIRContext context(registry);
  auto module = mlir::parseSourceFile<mlir::ModuleOp>(inputPath, &context);
  ASSERT_TRUE(module);
  auto design = *module->getOps<talos::sim::SimDesignOp>().begin();
  talos::SimulationBytecodeOptions options;
  options.vpi = "full";
  auto encoded = talos::encodeSimulationDesign(design, options);
  ASSERT_TRUE(mlir::succeeded(encoded));
  uint64_t bytecodeChecksum = 0;
  for (unsigned byte = 0; byte != 8; ++byte)
    bytecodeChecksum |= uint64_t{encoded->bytecode[32 + byte]} << (byte * 8);
  talos_rt_execution_descriptor_v1 execution{TALOS_RT_VERSION,
                                             encoded->executionFlags,
                                             0,
                                             encoded->bytecode.data(),
                                             encoded->bytecode.size(),
                                             encoded->designDatabase.data(),
                                             encoded->designDatabase.size(),
                                             encoded->stateBitCount,
                                             bytecodeChecksum,
                                             nullptr,
                                             0,
                                             0,
                                             0,
                                             nullptr,
                                             0,
                                             nullptr,
                                             0};
  ASSERT_EQ(talos_rt_v1_design_validate(&execution), TALOS_RT_OK);
  talos_rt_context *runtime = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&execution, &runtime),
            TALOS_RT_OK);
  talos_rt_gc_lane_v1 *lane = nullptr;
  ASSERT_EQ(talos_rt_v1_gc_lane_create(runtime, &lane), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_lane_enter(lane), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(runtime, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(runtime), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(runtime), TALOS_RT_OK);

  talos_rt_design_cursor_v1 canonicalCursor{};
  ASSERT_EQ(talos_rt_cached_vpi_class_typespec(runtime, 1, &canonicalCursor),
            TALOS_RT_OK);
  VPIClassMemberBinding noBinding{};
  EXPECT_EQ(
      talos_rt_cached_vpi_class_member(runtime, canonicalCursor, &noBinding),
      TALOS_RT_EOF);
  VPIRelationRange memberRange{};
  ASSERT_EQ(talos_rt_cached_vpi_relation_range(
                runtime, canonicalCursor, vpiVariables, true, &memberRange),
            TALOS_RT_OK);
  ASSERT_EQ(memberRange.count, 5u);
  std::unordered_map<std::string, VPIClassMemberBinding> bindings;
  for (uint64_t index = 0; index != memberRange.count; ++index) {
    talos_rt_design_cursor_v1 cursor{};
    uint32_t kind = 0;
    bool statement = false;
    ASSERT_EQ(talos_rt_cached_vpi_relation_target(runtime,
                                                  memberRange.first + index,
                                                  &cursor, &kind, &statement),
              TALOS_RT_OK);
    VPIClassMemberBinding binding{};
    ASSERT_EQ(talos_rt_cached_vpi_class_member(runtime, cursor, &binding),
              TALOS_RT_OK);
    const uint8_t *name = nullptr;
    uint64_t nameSize = 0;
    ASSERT_EQ(talos_rt_cached_design_name(runtime, cursor, &name, &nameSize),
              TALOS_RT_OK);
    std::string fullName(reinterpret_cast<const char *>(name), nameSize);
    bindings.emplace(fullName.substr(fullName.rfind('.') + 1), binding);
    EXPECT_EQ(binding.classID, 1u);
    EXPECT_EQ(binding.ownerTypespec.offset, canonicalCursor.offset);
    EXPECT_FALSE(binding.isMethod);
    EXPECT_EQ(binding.staticEventID, UINT64_MAX);
  }
  for (const char *name : {"number", "bits", "flags", "next", "shared"})
    ASSERT_EQ(bindings.count(name), 1u);
  EXPECT_TRUE(bindings.at("shared").isStatic);
  EXPECT_NE(bindings.at("shared").backingStorage.offset, 0u);
  EXPECT_EQ(bindings.at("shared").byteOffset, UINT64_MAX);
  EXPECT_FALSE(bindings.at("number").isStatic);
  EXPECT_EQ(bindings.at("number").backingStorage.offset, 0u);
  EXPECT_NE(bindings.at("number").byteOffset, UINT64_MAX);

  const uint64_t instanceSize = bindings.at("next").byteOffset + sizeof(void *);
  const talos_rt_trace_entry_v1 traceEntry{
      bindings.at("next").byteOffset, 0,      1, TALOS_RT_TRACE_STRONG,
      TALOS_RT_MANAGED_SLOT_CLASS,    nullptr};
  const talos_rt_trace_layout_v1 traceLayout{
      TALOS_RT_VERSION, 0, instanceSize, alignof(void *), &traceEntry, 1};
  talos_rt_class_descriptor_v1 descriptor{};
  descriptor.version = TALOS_RT_VERSION;
  descriptor.class_id = 1;
  descriptor.instance_size = instanceSize;
  descriptor.instance_alignment = alignof(void *);
  descriptor.layout = &traceLayout;
  ASSERT_EQ(talos_rt_v1_class_register(runtime, &descriptor), TALOS_RT_OK);
  std::array<talos_rt_object_v1 *, 2> objects{};
  std::array<talos_rt_gc_root_v1, 2> roots{};
  for (size_t index = 0; index != objects.size(); ++index) {
    ASSERT_EQ(talos_rt_v1_object_allocate(lane, &descriptor, &objects[index]),
              TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &roots[index], &objects[index]),
              TALOS_RT_OK);
    int32_t number = index ? 29 : 17;
    uint8_t bits = index ? 0xc3 : 0x5a;
    uint8_t flags = 0xa9, unknown = 0x0c;
    ASSERT_EQ(talos_rt_v1_object_write(objects[index],
                                       bindings.at("number").byteOffset,
                                       &number, sizeof(number)),
              TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_object_write(objects[index],
                                       bindings.at("bits").byteOffset, &bits,
                                       sizeof(bits)),
              TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_object_write_planes(objects[index],
                                              bindings.at("flags").byteOffset,
                                              &flags, &unknown, sizeof(flags)),
              TALOS_RT_OK);
  }
  ASSERT_EQ(talos_rt_v1_object_field_store(
                objects[0], bindings.at("next").byteOffset, objects[1]),
            TALOS_RT_OK);
  std::array<talos_rt_design_cursor_v1, 2> variables{};
  std::array<vpiHandle, 2> variableHandles{}, objectHandles{};
  for (size_t index = 0; index != objects.size(); ++index) {
    std::string name = index ? "top.second" : "top.first";
    ASSERT_EQ(talos_rt_cached_design_lookup(
                  runtime, reinterpret_cast<const uint8_t *>(name.data()),
                  name.size(), &variables[index]),
              TALOS_RT_OK);
    uint64_t word = talos_rt_managed_word_from_object(objects[index]);
    ASSERT_EQ(
        talos_rt_v1_design_write(runtime, variables[index], &word, nullptr, 64),
        TALOS_RT_OK);
    variableHandles[index] = vpi_handle_by_name(name.data(), nullptr);
    ASSERT_NE(variableHandles[index], nullptr);
    objectHandles[index] = vpi_handle(vpiClassObj, variableHandles[index]);
    ASSERT_NE(objectHandles[index], nullptr);
  }
  uint64_t sharedValue = 41;
  ASSERT_EQ(talos_rt_v1_design_write(runtime,
                                     bindings.at("shared").backingStorage,
                                     &sharedValue, nullptr, 32),
            TALOS_RT_OK);
  auto members = [](vpiHandle owner) {
    std::unordered_map<std::string, vpiHandle> result;
    vpiHandle iterator = vpi_iterate(vpiVariables, owner);
    EXPECT_NE(iterator, nullptr);
    if (!iterator)
      return result;
    vpiHandle use = vpi_handle(vpiUse, iterator);
    EXPECT_NE(use, nullptr);
    EXPECT_EQ(vpi_compare_objects(use, owner), 1);
    EXPECT_EQ(vpi_release_handle(use), 1);
    while (vpiHandle member = vpi_scan(iterator)) {
      const char *name = vpi_get_str(vpiName, member);
      EXPECT_NE(name, nullptr);
      if (name)
        result.emplace(name, member);
    }
    return result;
  };
  auto first = members(objectHandles[0]);
  auto second = members(objectHandles[1]);
  vpiHandle canonicalType = vpi_handle(vpiClassTypespec, variableHandles[0]);
  ASSERT_NE(canonicalType, nullptr);
  auto specialized = members(canonicalType);
  vpiHandle definition = vpi_handle(vpiClassDefn, canonicalType);
  ASSERT_NE(definition, nullptr);
  auto lexical = members(definition);
  ASSERT_EQ(first.size(), 5u);
  ASSERT_EQ(second.size(), 5u);
  ASSERT_EQ(specialized.size(), 5u);
  ASSERT_EQ(lexical.size(), 2u);
  for (auto [owner, expected] :
       {std::pair{canonicalType, specialized.at("flags")},
        std::pair{objectHandles[0], first.at("flags")}}) {
    vpiHandle iterator = vpi_iterate(vpiReg, owner);
    ASSERT_NE(iterator, nullptr);
    vpiHandle reg = vpi_scan(iterator);
    ASSERT_NE(reg, nullptr);
    EXPECT_EQ(vpi_compare_objects(reg, expected), 1);
    EXPECT_EQ(vpi_scan(iterator), nullptr);
    EXPECT_EQ(vpi_release_handle(reg), 1);
  }
  vpiHandle numberType = vpi_handle(vpiTypespec, first.at("number"));
  ASSERT_NE(numberType, nullptr);
  EXPECT_EQ(vpi_get(vpiType, numberType), vpiIntTypespec);
  EXPECT_EQ(vpi_release_handle(numberType), 1);
  auto expectInteger = [](vpiHandle handle, int32_t expected) {
    s_vpi_value value{};
    value.format = vpiIntVal;
    vpi_get_value(handle, &value);
    EXPECT_EQ(vpi_chk_error(nullptr), 0);
    EXPECT_EQ(value.value.integer, expected);
  };
  expectInteger(first.at("number"), 17);
  expectInteger(second.at("number"), 29);
  EXPECT_EQ(vpi_compare_objects(first.at("number"), second.at("number")), 0);
  EXPECT_EQ(vpi_get(vpiAutomatic, first.at("number")), 1);
  EXPECT_EQ(vpi_get(vpiHasActual, first.at("number")), 1);
  EXPECT_EQ(vpi_get(vpiHasActual, specialized.at("number")), 0);
  for (vpiHandle unbound :
       {specialized.at("number"), lexical.at("number"), lexical.at("shared")}) {
    s_vpi_value value{};
    value.format = vpiIntVal;
    value.value.integer = 99;
    vpi_get_value(unbound, &value);
    EXPECT_EQ(vpi_chk_error(nullptr), vpiNotice);
    EXPECT_EQ(value.value.integer, 99);
  }
  for (vpiHandle shared :
       {first.at("shared"), second.at("shared"), specialized.at("shared")}) {
    expectInteger(shared, 41);
    EXPECT_EQ(vpi_get(vpiAutomatic, shared), 0);
    EXPECT_EQ(vpi_compare_objects(shared, specialized.at("shared")), 1);
  }
  char staticName[] = "top.Node.shared";
  vpiHandle directStatic = vpi_handle_by_name(staticName, nullptr);
  ASSERT_NE(directStatic, nullptr);
  EXPECT_EQ(vpi_compare_objects(directStatic, specialized.at("shared")), 1);
  expectInteger(directStatic, 41);
  vpiHandle scope = vpi_handle(vpiScope, first.at("number"));
  ASSERT_NE(scope, nullptr);
  EXPECT_EQ(vpi_compare_objects(scope, objectHandles[0]), 1);
  EXPECT_EQ(vpi_release_handle(scope), 1);
  vpiHandle childObject = vpi_handle(vpiClassObj, first.at("next"));
  ASSERT_NE(childObject, nullptr);
  EXPECT_EQ(vpi_compare_objects(childObject, objectHandles[1]), 1);
  EXPECT_EQ(vpi_get64(vpiObjId, first.at("next")),
            static_cast<PLI_INT64>(talos_rt_v1_object_id(objects[1])));
  vpiHandle childType = vpi_handle(vpiClassTypespec, first.at("next"));
  ASSERT_NE(childType, nullptr);
  EXPECT_EQ(vpi_compare_objects(childType, canonicalType), 1);
  vpiHandle bit = vpi_handle_by_index(first.at("bits"), 1);
  ASSERT_NE(bit, nullptr);
  expectInteger(bit, 1);
  vpiHandle flagX = vpi_handle_by_index(first.at("flags"), 2);
  vpiHandle flagZ = vpi_handle_by_index(first.at("flags"), 3);
  ASSERT_NE(flagX, nullptr);
  ASSERT_NE(flagZ, nullptr);
  for (auto [handle, expected] :
       {std::pair{flagX, vpiX}, std::pair{flagZ, vpiZ}}) {
    s_vpi_value value{};
    value.format = vpiScalarVal;
    vpi_get_value(handle, &value);
    EXPECT_EQ(vpi_chk_error(nullptr), 0);
    EXPECT_EQ(value.value.scalar, expected);
  }
  s_vpi_value vector{};
  vector.format = vpiVectorVal;
  vpi_get_value(first.at("flags"), &vector);
  ASSERT_NE(vector.value.vector, nullptr);
  EXPECT_EQ(vector.value.vector[0].aval, 0xa5);
  EXPECT_EQ(vector.value.vector[0].bval, 0x0c);
  EXPECT_EQ(vpi_chk_error(nullptr), 0);
  vpiHandle pending = vpi_iterate(vpiVariables, objectHandles[0]);
  ASSERT_NE(pending, nullptr);
  EXPECT_EQ(vpi_release_handle(objectHandles[0]), 1);
  vpiHandle pendingUse = vpi_handle(vpiUse, pending);
  ASSERT_NE(pendingUse, nullptr);
  EXPECT_EQ(vpi_get64(vpiObjId, pendingUse),
            static_cast<PLI_INT64>(talos_rt_v1_object_id(objects[0])));
  for (auto variable : variables) {
    uint64_t nullWord = 0;
    ASSERT_EQ(
        talos_rt_v1_design_write(runtime, variable, &nullWord, nullptr, 64),
        TALOS_RT_OK);
  }
  ASSERT_EQ(talos_rt_v1_gc_root_pop(lane, &roots[1]), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_root_pop(lane, &roots[0]), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_collect(lane), TALOS_RT_OK);
  for (vpiHandle stale : {first.at("number"), second.at("next"), childObject,
                          pendingUse, bit, flagX, flagZ}) {
    EXPECT_EQ(vpi_get(vpiType, stale), vpiUndefined);
    EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
  }
  EXPECT_EQ(vpi_scan(pending), nullptr);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
  expectInteger(first.at("shared"), 41);
  expectInteger(directStatic, 41);
  EXPECT_EQ(vpi_get(vpiType, canonicalType), vpiClassTypespec);
  EXPECT_EQ(vpi_compare_objects(childType, canonicalType), 1);
  for (auto *inventory : {&specialized, &lexical})
    for (auto [name, handle] : *inventory)
      EXPECT_EQ(vpi_release_handle(handle), 1);
  for (vpiHandle handle :
       {first.at("shared"), second.at("shared"), directStatic, canonicalType,
        childType, definition, variableHandles[0], variableHandles[1]})
    EXPECT_EQ(vpi_release_handle(handle), 1);
  ASSERT_EQ(talos_rt_v1_gc_lane_leave(lane), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_lane_destroy(lane), TALOS_RT_OK);
  talos_rt_v1_context_destroy(runtime);

  HeaderView header(encoded->designDatabase.data());
  SemanticDirectoryView directory(encoded->designDatabase.data() +
                                  header.getReserved());
  ASSERT_EQ(directory.getClassMemberBindingCount(), 7u);
  const uint64_t bindingOffset = directory.getClassMemberBindingOffset();
  ClassMemberBindingView firstBinding(encoded->designDatabase.data() +
                                      bindingOffset);
  uint64_t instanceRow = UINT64_MAX, staticRow = UINT64_MAX;
  for (uint64_t index = 0; index != directory.getClassMemberBindingCount();
       ++index) {
    uint64_t offset = bindingOffset + index * ClassMemberBindingLayout.size;
    ClassMemberBindingView binding(encoded->designDatabase.data() + offset);
    if (binding.getFlags() & 1)
      staticRow = offset;
    else
      instanceRow = offset;
  }
  ASSERT_NE(instanceRow, UINT64_MAX);
  ASSERT_NE(staticRow, UINT64_MAX);
  auto original = [&] {
    return std::vector<uint8_t>(encoded->designDatabase.begin(),
                                encoded->designDatabase.end());
  };
  auto expectRejected = [&](std::vector<uint8_t> image) {
    put64(image, field::HeaderChecksum, imageChecksum(image));
    execution.design_database = image.data();
    execution.design_database_size = image.size();
    EXPECT_EQ(talos_rt_v1_design_validate(&execution), TALOS_RT_INVALID_DESIGN);
  };
  for (uint64_t badClass : {UINT64_C(0), UINT64_C(42)}) {
    auto image = original();
    ClassMemberBindingWriter(image.data() + instanceRow).setClassID(badClass);
    expectRejected(std::move(image));
  }
  auto image = original();
  ClassMemberBindingWriter(image.data() + bindingOffset +
                           ClassMemberBindingLayout.size)
      .setMemberIndexAndTable(firstBinding.getMemberIndexAndTable());
  expectRejected(std::move(image));
  image = original();
  ClassMemberBindingWriter(image.data() + instanceRow).setFlags(2);
  expectRejected(std::move(image));
  image = original();
  ClassMemberBindingWriter(image.data() + instanceRow)
      .setByteOffset(UINT64_MAX);
  expectRejected(std::move(image));
  image = original();
  ClassMemberBindingWriter(image.data() + staticRow)
      .setStorageIndexAndTable(firstBinding.getOwnerIndexAndTable());
  expectRejected(std::move(image));
}

TEST(GeneratedDesignDatabase, InheritedClassMembers) {
  const char *inputPath = std::getenv("TALOS_TEST_INPUT");
  ASSERT_NE(inputPath, nullptr);
  mlir::DialectRegistry registry;
  registry.insert<mlir::arith::ArithDialect, mlir::cf::ControlFlowDialect,
                  talos::schedule::ScheduleDialect,
                  talos::sim::TalosSimulationDialect>();
  mlir::MLIRContext context(registry);
  auto module = mlir::parseSourceFile<mlir::ModuleOp>(inputPath, &context);
  ASSERT_TRUE(module);
  auto design = *module->getOps<talos::sim::SimDesignOp>().begin();
  auto layouts = talos::analysis::ManagedClassLayoutAnalysis::compute(
      design,
      llvm::DataLayout((*module)
                           ->getAttrOfType<mlir::StringAttr>("llvm.data_layout")
                           .getValue()));
  ASSERT_TRUE(mlir::succeeded(layouts));
  ASSERT_EQ(layouts->classes.size(), 2u);
  talos::SimulationBytecodeOptions options;
  options.vpi = "full";
  auto encoded = talos::encodeSimulationDesign(design, options);
  ASSERT_TRUE(mlir::succeeded(encoded));
  uint64_t bytecodeChecksum = 0;
  for (unsigned byte = 0; byte != 8; ++byte)
    bytecodeChecksum |= uint64_t{encoded->bytecode[32 + byte]} << (byte * 8);
  talos_rt_execution_descriptor_v1 execution{TALOS_RT_VERSION,
                                             encoded->executionFlags,
                                             0,
                                             encoded->bytecode.data(),
                                             encoded->bytecode.size(),
                                             encoded->designDatabase.data(),
                                             encoded->designDatabase.size(),
                                             encoded->stateBitCount,
                                             bytecodeChecksum,
                                             nullptr,
                                             0,
                                             0,
                                             0,
                                             nullptr,
                                             0,
                                             nullptr,
                                             0};
  ASSERT_EQ(talos_rt_v1_design_validate(&execution), TALOS_RT_OK);
  talos_rt_context *runtime = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&execution, &runtime),
            TALOS_RT_OK);
  talos_rt_gc_lane_v1 *lane = nullptr;
  ASSERT_EQ(talos_rt_v1_gc_lane_create(runtime, &lane), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_lane_enter(lane), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(runtime, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(runtime), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(runtime), TALOS_RT_OK);

  // Use the compiler's target layout and real descriptor inheritance. The
  // VPI field binding must point at the same byte as executable field access.
  std::array<talos_rt_class_descriptor_v1, 2> descriptors{};
  std::unordered_map<std::string, uint64_t> offsets;
  for (uint64_t id = 1; id != 3; ++id) {
    const auto *layout = layouts->lookup(id);
    ASSERT_NE(layout, nullptr);
    auto &descriptor = descriptors[id - 1];
    descriptor.version = TALOS_RT_VERSION;
    descriptor.class_id = id;
    descriptor.instance_size = layout->size;
    descriptor.instance_alignment = layout->alignment;
    descriptor.base = id == 2 ? &descriptors[0] : nullptr;
    ASSERT_EQ(talos_rt_v1_class_register(runtime, &descriptor), TALOS_RT_OK);
    for (const auto &field : layout->fields) {
      auto declaration = field.declaration;
      offsets.emplace(declaration.getSymName().str(), field.offset);
    }
    talos_rt_design_cursor_v1 type{};
    ASSERT_EQ(talos_rt_cached_vpi_class_typespec(runtime, id, &type),
              TALOS_RT_OK);
    VPIRelationRange range{};
    ASSERT_EQ(talos_rt_cached_vpi_relation_range(runtime, type, vpiVariables,
                                                 true, &range),
              TALOS_RT_OK);
    ASSERT_EQ(range.count, layout->fields.size());
    for (uint64_t index = 0; index != range.count; ++index) {
      talos_rt_design_cursor_v1 member{};
      uint32_t kind = 0;
      bool statement = false;
      ASSERT_EQ(talos_rt_cached_vpi_relation_target(
                    runtime, range.first + index, &member, &kind, &statement),
                TALOS_RT_OK);
      VPIClassMemberBinding binding{};
      ASSERT_EQ(talos_rt_cached_vpi_class_member(runtime, member, &binding),
                TALOS_RT_OK);
      std::string name(reinterpret_cast<const char *>(binding.name),
                       binding.nameSize);
      EXPECT_EQ(binding.classID, id);
      EXPECT_EQ(binding.ownerTypespec.offset, type.offset);
      EXPECT_EQ(binding.byteOffset,
                offsets.at(name == "payload.value" ? "escaped" : name));
    }
  }
  ASSERT_GE(offsets.at("own"), descriptors[0].instance_size);
  talos_rt_object_v1 *object = nullptr;
  ASSERT_EQ(talos_rt_v1_object_allocate(lane, &descriptors[1], &object),
            TALOS_RT_OK);
  talos_rt_gc_root_v1 root{};
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &root, &object), TALOS_RT_OK);
  for (auto [name, number] :
       {std::pair{"number", int32_t{17}}, std::pair{"escaped", int32_t{23}},
        std::pair{"record", int32_t{52}}, std::pair{"own", int32_t{41}}})
    ASSERT_EQ(talos_rt_v1_object_write(object, offsets.at(name), &number,
                                       sizeof(number)),
              TALOS_RT_OK);
  uint8_t flags = 0x55, unknown = 0;
  ASSERT_EQ(talos_rt_v1_object_write_planes(object, offsets.at("flags"), &flags,
                                            &unknown, sizeof(flags)),
            TALOS_RT_OK);
  char variableName[] = "top.obj";
  talos_rt_design_cursor_v1 variable{};
  ASSERT_EQ(talos_rt_cached_design_lookup(
                runtime, reinterpret_cast<const uint8_t *>(variableName),
                sizeof(variableName) - 1, &variable),
            TALOS_RT_OK);
  uint64_t word = talos_rt_managed_word_from_object(object);
  ASSERT_EQ(talos_rt_v1_design_write(runtime, variable, &word, nullptr, 64),
            TALOS_RT_OK);
  char arrayName[] = "top.objects";
  talos_rt_design_cursor_v1 array{};
  ASSERT_EQ(talos_rt_cached_design_lookup(
                runtime, reinterpret_cast<const uint8_t *>(arrayName),
                sizeof(arrayName) - 1, &array),
            TALOS_RT_OK);
  std::array<uint64_t, 2> arrayWords{word, word};
  ASSERT_EQ(
      talos_rt_v1_design_write(runtime, array, arrayWords.data(), nullptr, 128),
      TALOS_RT_OK);
  vpiHandle variableHandle = vpi_handle_by_name(variableName, nullptr);
  ASSERT_NE(variableHandle, nullptr);
  vpiHandle objectHandle = vpi_handle(vpiClassObj, variableHandle);
  vpiHandle derivedType = vpi_handle(vpiClassTypespec, variableHandle);
  ASSERT_NE(objectHandle, nullptr);
  ASSERT_NE(derivedType, nullptr);
  vpiHandle baseType = vpi_handle(vpiExtends, derivedType);
  ASSERT_NE(baseType, nullptr);
  auto inventory = [](PLI_INT32 selector, vpiHandle owner) {
    std::unordered_map<std::string, vpiHandle> result;
    vpiHandle iterator = vpi_iterate(selector, owner);
    EXPECT_NE(iterator, nullptr);
    if (!iterator)
      return result;
    while (vpiHandle member = vpi_scan(iterator)) {
      const char *name = vpi_get_str(vpiName, member);
      EXPECT_NE(name, nullptr);
      if (name) {
        EXPECT_TRUE(result.emplace(name, member).second);
      }
    }
    return result;
  };
  auto fields = inventory(vpiVariables, objectHandle);
  auto typeFields = inventory(vpiVariables, derivedType);
  ASSERT_EQ(fields.size(), 5u);
  ASSERT_EQ(typeFields.size(), 5u);
  for (auto [name, expected] :
       {std::pair{"number", 17}, std::pair{"payload.value", 23},
        std::pair{"flags", 0x55}, std::pair{"own", 41}}) {
    ASSERT_EQ(fields.count(name), 1u);
    s_vpi_value value{};
    value.format = vpiIntVal;
    vpi_get_value(fields.at(name), &value);
    EXPECT_EQ(vpi_chk_error(nullptr), 0);
    EXPECT_EQ(value.value.integer, expected);
    vpiHandle scope = vpi_handle(vpiScope, fields.at(name));
    ASSERT_NE(scope, nullptr);
    EXPECT_EQ(vpi_compare_objects(scope, objectHandle), 1);
    EXPECT_EQ(vpi_release_handle(scope), 1);
  }
  for (vpiHandle owner : {objectHandle, derivedType}) {
    auto regs = inventory(vpiReg, owner);
    ASSERT_EQ(regs.size(), 1u);
    EXPECT_EQ(regs.count("flags"), 1u);
    EXPECT_EQ(vpi_release_handle(regs.at("flags")), 1);
  }
  char escapedName[] = "\\payload.value ";
  char escapedPath[] = "top.obj.\\payload.value ";
  for (vpiHandle escaped : {vpi_handle_by_name(escapedName, objectHandle),
                            vpi_handle_by_name(escapedPath, nullptr)}) {
    ASSERT_NE(escaped, nullptr);
    EXPECT_EQ(vpi_compare_objects(escaped, fields.at("payload.value")), 1);
    EXPECT_STREQ(vpi_get_str(vpiName, escaped), "payload.value");
    EXPECT_EQ(vpi_release_handle(escaped), 1);
  }
  for (const char *path :
       {"top.obj.record.value", "top.objects[0].record.value",
        "top.objects[1].record.value"}) {
    std::string name(path);
    vpiHandle selected = vpi_handle_by_name(name.data(), nullptr);
    ASSERT_NE(selected, nullptr) << path;
    s_vpi_value value{};
    value.format = vpiIntVal;
    vpi_get_value(selected, &value);
    EXPECT_EQ(vpi_chk_error(nullptr), 0);
    EXPECT_EQ(value.value.integer, 52);
    EXPECT_EQ(vpi_release_handle(selected), 1);
  }
  auto methods = inventory(vpiMethods, objectHandle);
  auto typeMethods = inventory(vpiMethods, derivedType);
  auto baseMethods = inventory(vpiMethods, baseType);
  ASSERT_EQ(methods.size(), 3u);
  ASSERT_EQ(typeMethods.size(), 3u);
  ASSERT_EQ(baseMethods.size(), 3u);
  char topName[] = "top";
  vpiHandle top = vpi_handle_by_name(topName, nullptr);
  ASSERT_NE(top, nullptr);
  for (const char *name : {"visit", "other.visit", "ping"}) {
    ASSERT_EQ(methods.count(name), 1u);
    ASSERT_EQ(typeMethods.count(name), 1u);
    ASSERT_EQ(baseMethods.count(name), 1u);
    EXPECT_EQ(vpi_get(vpiType, methods.at(name)), vpiFunction);
    for (auto *inventory : {&methods, &typeMethods, &baseMethods}) {
      vpiHandle instance = vpi_handle(vpiInstance, inventory->at(name));
      ASSERT_NE(instance, nullptr) << name;
      EXPECT_EQ(vpi_compare_objects(instance, top), 1);
      vpi_release_handle(instance);
    }
  }
  vpi_release_handle(top);
  EXPECT_STREQ(vpi_get_str(vpiFullName, typeMethods.at("visit")),
               "top.Derived.visit");
  EXPECT_EQ(
      vpi_compare_objects(typeMethods.at("visit"), baseMethods.at("visit")), 0);
  EXPECT_EQ(vpi_compare_objects(typeMethods.at("other.visit"),
                                baseMethods.at("other.visit")),
            1);
  EXPECT_EQ(vpi_compare_objects(methods.at("ping"), typeMethods.at("ping")), 1);
  char methodName[] = "visit";
  char dottedName[] = "\\other.visit ";
  for (auto [name, expected] :
       {std::pair{methodName, methods.at("visit")},
        std::pair{dottedName, methods.at("other.visit")}}) {
    vpiHandle found = vpi_handle_by_name(name, objectHandle);
    ASSERT_NE(found, nullptr);
    EXPECT_EQ(vpi_compare_objects(found, expected), 1);
    EXPECT_EQ(vpi_release_handle(found), 1);
  }
  vpiHandle methodScope = vpi_handle(vpiScope, methods.at("other.visit"));
  ASSERT_NE(methodScope, nullptr);
  EXPECT_EQ(vpi_compare_objects(methodScope, objectHandle), 1);
  EXPECT_EQ(vpi_release_handle(methodScope), 1);
  vpiHandle pending = vpi_iterate(vpiMethods, objectHandle);
  ASSERT_NE(pending, nullptr);
  vpiHandle use = vpi_handle(vpiUse, pending);
  ASSERT_NE(use, nullptr);
  EXPECT_EQ(vpi_compare_objects(use, objectHandle), 1);
  word = 0;
  ASSERT_EQ(talos_rt_v1_design_write(runtime, variable, &word, nullptr, 64),
            TALOS_RT_OK);
  arrayWords.fill(0);
  ASSERT_EQ(
      talos_rt_v1_design_write(runtime, array, arrayWords.data(), nullptr, 128),
      TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_root_pop(lane, &root), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_collect(lane), TALOS_RT_OK);
  for (vpiHandle stale : {methods.at("visit"), methods.at("other.visit"),
                          fields.at("number"), use}) {
    EXPECT_EQ(vpi_get(vpiType, stale), vpiUndefined);
    EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
  }
  EXPECT_EQ(vpi_scan(pending), nullptr);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
  EXPECT_EQ(vpi_get(vpiType, methods.at("ping")), vpiFunction);
  EXPECT_EQ(vpi_compare_objects(methods.at("ping"), typeMethods.at("ping")), 1);
  for (auto *handles : {&typeFields, &typeMethods, &baseMethods})
    for (auto [name, handle] : *handles) {
      EXPECT_NE(vpi_get(vpiType, handle), vpiUndefined);
      EXPECT_EQ(vpi_release_handle(handle), 1);
    }
  for (vpiHandle handle :
       {methods.at("ping"), baseType, derivedType, variableHandle})
    EXPECT_EQ(vpi_release_handle(handle), 1);
  ASSERT_EQ(talos_rt_v1_gc_lane_leave(lane), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_lane_destroy(lane), TALOS_RT_OK);
  talos_rt_v1_context_destroy(runtime);
}

TEST(GeneratedDesignDatabase, ClassMemberArrays) {
  const char *inputPath = std::getenv("TALOS_TEST_INPUT");
  ASSERT_NE(inputPath, nullptr);
  mlir::DialectRegistry registry;
  registry.insert<mlir::arith::ArithDialect, mlir::cf::ControlFlowDialect,
                  talos::schedule::ScheduleDialect,
                  talos::sim::TalosSimulationDialect>();
  mlir::MLIRContext context(registry);
  auto module = mlir::parseSourceFile<mlir::ModuleOp>(inputPath, &context);
  ASSERT_TRUE(module);
  auto design = *module->getOps<talos::sim::SimDesignOp>().begin();
  auto layouts = talos::analysis::ManagedClassLayoutAnalysis::compute(
      design,
      llvm::DataLayout((*module)
                           ->getAttrOfType<mlir::StringAttr>("llvm.data_layout")
                           .getValue()));
  ASSERT_TRUE(mlir::succeeded(layouts));
  talos::SimulationBytecodeOptions options;
  options.vpi = "full";
  auto encoded = talos::encodeSimulationDesign(design, options);
  ASSERT_TRUE(mlir::succeeded(encoded));
  uint64_t checksum = 0;
  for (unsigned byte = 0; byte != 8; ++byte)
    checksum |= uint64_t{encoded->bytecode[32 + byte]} << (byte * 8);
  talos_rt_execution_descriptor_v1 execution{TALOS_RT_VERSION,
                                             encoded->executionFlags,
                                             0,
                                             encoded->bytecode.data(),
                                             encoded->bytecode.size(),
                                             encoded->designDatabase.data(),
                                             encoded->designDatabase.size(),
                                             encoded->stateBitCount,
                                             checksum,
                                             nullptr,
                                             0,
                                             0,
                                             0,
                                             nullptr,
                                             0,
                                             nullptr,
                                             0};
  ASSERT_EQ(talos_rt_v1_design_validate(&execution), TALOS_RT_OK);
  talos_rt_context *runtime = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&execution, &runtime),
            TALOS_RT_OK);
  talos_rt_gc_lane_v1 *lane = nullptr;
  ASSERT_EQ(talos_rt_v1_gc_lane_create(runtime, &lane), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_lane_enter(lane), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(runtime, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(runtime), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(runtime), TALOS_RT_OK);
  const auto *layout = layouts->lookup(uint64_t{1});
  ASSERT_NE(layout, nullptr);
  std::unordered_map<std::string, uint64_t> offsets;
  for (const auto &field : layout->fields) {
    auto declaration = field.declaration;
    offsets.emplace(declaration.getSymName().str(), field.offset);
  }
  talos_rt_class_descriptor_v1 descriptor{};
  descriptor.version = TALOS_RT_VERSION;
  descriptor.class_id = 1;
  descriptor.instance_size = layout->size;
  descriptor.instance_alignment = layout->alignment;
  ASSERT_EQ(talos_rt_v1_class_register(runtime, &descriptor), TALOS_RT_OK);
  talos_rt_object_v1 *object = nullptr;
  ASSERT_EQ(talos_rt_v1_object_allocate(lane, &descriptor, &object),
            TALOS_RT_OK);
  talos_rt_gc_root_v1 root{};
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &root, &object), TALOS_RT_OK);
  std::array<uint64_t, 9> eventIDs{};
  for (auto &id : eventIDs)
    ASSERT_EQ(talos_rt_v1_scheduler_event_create(runtime, &id), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_object_write(object, offsets.at("ready"),
                                     eventIDs.data(), sizeof(uint64_t)),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_object_write(object, offsets.at("events"),
                                     eventIDs.data() + 1, 4 * sizeof(uint64_t)),
            TALOS_RT_OK);
  talos_rt_design_cursor_v1 canonicalCursor{};
  ASSERT_EQ(talos_rt_cached_vpi_class_typespec(runtime, 1, &canonicalCursor),
            TALOS_RT_OK);
  VPIRelationRange arrayRange{};
  ASSERT_EQ(talos_rt_cached_vpi_relation_range(runtime, canonicalCursor,
                                               vpiNamedEventArray, true,
                                               &arrayRange),
            TALOS_RT_OK);
  ASSERT_EQ(arrayRange.count, 2u);
  talos_rt_design_cursor_v1 staticStorage{};
  for (uint64_t index = 0; index != arrayRange.count; ++index) {
    talos_rt_design_cursor_v1 member{};
    uint32_t kind = 0;
    bool statement = false;
    ASSERT_EQ(talos_rt_cached_vpi_relation_target(runtime,
                                                  arrayRange.first + index,
                                                  &member, &kind, &statement),
              TALOS_RT_OK);
    VPIClassMemberBinding binding{};
    ASSERT_EQ(talos_rt_cached_vpi_class_member(runtime, member, &binding),
              TALOS_RT_OK);
    if (binding.isStatic) {
      staticStorage = binding.backingStorage;
    } else {
      EXPECT_EQ(binding.byteOffset, offsets.at("events"));
    }
  }
  ASSERT_NE(staticStorage.offset, 0u);
  ASSERT_EQ(talos_rt_v1_design_write(runtime, staticStorage,
                                     eventIDs.data() + 5, nullptr, 256),
            TALOS_RT_OK);
  char variableName[] = "top.obj";
  talos_rt_design_cursor_v1 variable{};
  ASSERT_EQ(talos_rt_cached_design_lookup(
                runtime, reinterpret_cast<const uint8_t *>(variableName),
                sizeof(variableName) - 1, &variable),
            TALOS_RT_OK);
  uint64_t word = talos_rt_managed_word_from_object(object);
  ASSERT_EQ(talos_rt_v1_design_write(runtime, variable, &word, nullptr, 64),
            TALOS_RT_OK);
  vpiHandle variableHandle = vpi_handle_by_name(variableName, nullptr);
  ASSERT_NE(variableHandle, nullptr);
  vpiHandle objectHandle = vpi_handle(vpiClassObj, variableHandle);
  vpiHandle canonical = vpi_handle(vpiClassTypespec, variableHandle);
  ASSERT_NE(objectHandle, nullptr);
  ASSERT_NE(canonical, nullptr);
  auto inventory = [](PLI_INT32 selector, vpiHandle owner) {
    std::unordered_map<std::string, vpiHandle> result;
    vpiHandle iterator = vpi_iterate(selector, owner);
    EXPECT_NE(iterator, nullptr);
    if (!iterator)
      return result;
    while (vpiHandle member = vpi_scan(iterator)) {
      const char *name = vpi_get_str(vpiName, member);
      EXPECT_NE(name, nullptr);
      if (name) {
        EXPECT_TRUE(result.emplace(name, member).second);
      }
    }
    return result;
  };
  auto integer = [](vpiHandle handle) {
    s_vpi_value value{};
    value.format = vpiIntVal;
    vpi_get_value(handle, &value);
    EXPECT_EQ(vpi_chk_error(nullptr), 0);
    return value.value.integer;
  };
  auto arrays = inventory(vpiNamedEventArray, objectHandle);
  auto typeArrays = inventory(vpiNamedEventArray, canonical);
  vpiHandle definition = vpi_handle(vpiClassDefn, canonical);
  ASSERT_NE(definition, nullptr);
  auto lexicalArrays = inventory(vpiNamedEventArray, definition);
  auto events = inventory(vpiNamedEvent, objectHandle);
  ASSERT_EQ(arrays.size(), 2u);
  ASSERT_EQ(typeArrays.size(), 2u);
  ASSERT_EQ(lexicalArrays.size(), 1u);
  ASSERT_EQ(events.size(), 1u);
  EXPECT_EQ(events.count("ready"), 1u);
  EXPECT_EQ(vpi_iterate(vpiIndex, events.at("ready")), nullptr);
  EXPECT_EQ(vpi_get(vpiAutomatic, events.at("ready")), 1);
  EXPECT_EQ(vpi_get(vpiAutomatic, arrays.at("events")), 1);
  EXPECT_EQ(vpi_get(vpiAutomatic, arrays.at("shared_events")), 0);
  EXPECT_EQ(vpi_compare_objects(arrays.at("shared_events"),
                                typeArrays.at("shared_events")),
            1);
  for (auto [owner, rootArray] :
       {std::pair{objectHandle, arrays.at("events")},
        std::pair{canonical, typeArrays.at("events")},
        std::pair{canonical, arrays.at("shared_events")},
        std::pair{definition, lexicalArrays.at("shared_events")}}) {
    const char *rootName = vpi_get_str(vpiName, rootArray);
    ASSERT_NE(rootName, nullptr);
    const std::string prefix(rootName);
    bool shared = prefix == "shared_events";
    vpiHandle iterator = vpi_iterate(vpiNamedEvent, rootArray);
    ASSERT_NE(iterator, nullptr);
    std::vector<std::string> names;
    while (vpiHandle event = vpi_scan(iterator)) {
      EXPECT_EQ(vpi_get(vpiType, event), vpiNamedEvent);
      const char *name = vpi_get_str(vpiName, event);
      ASSERT_NE(name, nullptr);
      names.emplace_back(name);
      EXPECT_EQ(vpi_release_handle(event), 1);
    }
    EXPECT_EQ(names, (std::vector<std::string>{
                         prefix + "[1][-1]", prefix + "[1][0]",
                         prefix + "[0][-1]", prefix + "[0][0]"}));
    PLI_INT32 indices[]{0, -1};
    vpiHandle selected = vpi_handle_by_multi_index(rootArray, 2, indices);
    ASSERT_NE(selected, nullptr);
    EXPECT_EQ(vpi_get(vpiArrayMember, selected), 1);
    EXPECT_EQ(vpi_get(vpiAutomatic, selected), shared ? 0 : 1);
    vpiHandle parent = vpi_handle(vpiParent, selected);
    ASSERT_NE(parent, nullptr);
    EXPECT_EQ(vpi_compare_objects(parent, rootArray), 1);
    EXPECT_EQ(vpi_release_handle(parent), 1);
    vpiHandle scope = vpi_handle(vpiScope, selected);
    ASSERT_NE(scope, nullptr);
    EXPECT_EQ(vpi_compare_objects(scope, owner), 1);
    EXPECT_EQ(vpi_release_handle(scope), 1);
    vpiHandle indicesIterator = vpi_iterate(vpiIndex, selected);
    ASSERT_NE(indicesIterator, nullptr);
    for (int expected : {-1, 0}) {
      vpiHandle index = vpi_scan(indicesIterator);
      ASSERT_NE(index, nullptr);
      EXPECT_EQ(integer(index), expected);
      EXPECT_EQ(vpi_release_handle(index), 1);
    }
    EXPECT_EQ(vpi_scan(indicesIterator), nullptr);
    vpiHandle ranges = vpi_iterate(vpiRange, rootArray);
    ASSERT_NE(ranges, nullptr);
    for (auto expected : {std::pair{1, 0}, std::pair{-1, 0}}) {
      vpiHandle range = vpi_scan(ranges);
      ASSERT_NE(range, nullptr);
      vpiHandle left = vpi_handle(vpiLeftRange, range);
      vpiHandle right = vpi_handle(vpiRightRange, range);
      ASSERT_NE(left, nullptr);
      ASSERT_NE(right, nullptr);
      EXPECT_EQ(integer(left), expected.first);
      EXPECT_EQ(integer(right), expected.second);
      for (vpiHandle handle : {left, right, range})
        EXPECT_EQ(vpi_release_handle(handle), 1);
    }
    EXPECT_EQ(vpi_scan(ranges), nullptr);
    vpiHandle partial = vpi_handle_by_index(rootArray, 0);
    ASSERT_NE(partial, nullptr);
    EXPECT_EQ(vpi_get(vpiType, partial), vpiNamedEventArray);
    vpiHandle partialIterator = vpi_iterate(vpiNamedEvent, partial);
    ASSERT_NE(partialIterator, nullptr);
    for (const char *suffix : {"[0][-1]", "[0][0]"}) {
      vpiHandle event = vpi_scan(partialIterator);
      ASSERT_NE(event, nullptr);
      EXPECT_STREQ(vpi_get_str(vpiName, event), (prefix + suffix).c_str());
      EXPECT_EQ(vpi_release_handle(event), 1);
    }
    EXPECT_EQ(vpi_scan(partialIterator), nullptr);
    vpiHandle leaf = vpi_handle_by_index(partial, -1);
    ASSERT_NE(leaf, nullptr);
    EXPECT_EQ(vpi_compare_objects(leaf, selected), 1);
    for (vpiHandle handle : {partial, leaf, selected})
      EXPECT_EQ(vpi_release_handle(handle), 1);
  }
  char eventPath[] = "top.obj.events[0][-1]";
  vpiHandle selectedEvent = vpi_handle_by_name(eventPath, nullptr);
  ASSERT_NE(selectedEvent, nullptr);
  vpiHandle eventType = vpi_handle(vpiTypespec, selectedEvent);
  ASSERT_NE(eventType, nullptr);
  EXPECT_EQ(vpi_get(vpiType, eventType), vpiEventTypespec);
  PLI_INT32 selectedIndices[]{0, -1};
  vpiHandle lexicalEvent = vpi_handle_by_multi_index(
      lexicalArrays.at("shared_events"), 2, selectedIndices);
  ASSERT_NE(lexicalEvent, nullptr);
  s_vpi_value trigger{};
  trigger.format = vpiSuppressVal;
  EXPECT_EQ(vpi_put_value(lexicalEvent, &trigger, nullptr, vpiNoDelay),
            nullptr);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiNotice);
  vpiHandle staticEvent =
      vpi_handle_by_multi_index(arrays.at("shared_events"), 2, selectedIndices);
  ASSERT_NE(staticEvent, nullptr);
  vpiHandle staticType = vpi_handle(vpiTypespec, staticEvent);
  ASSERT_NE(staticType, nullptr);
  EXPECT_EQ(vpi_get(vpiType, staticType), vpiEventTypespec);

  auto variables = inventory(vpiVariables, objectHandle);
  auto typeVariables = inventory(vpiVariables, canonical);
  ASSERT_EQ(variables.size(), 2u);
  ASSERT_EQ(typeVariables.size(), 2u);
  EXPECT_EQ(vpi_get(vpiType, variables.at("ports")), vpiArrayVar);
  EXPECT_EQ(vpi_get(vpiType, variables.at("single_port")),
            vpiVirtualInterfaceVar);
  auto ports = inventory(vpiVirtualInterfaceVar, objectHandle);
  auto typePorts = inventory(vpiVirtualInterfaceVar, canonical);
  ASSERT_EQ(ports.size(), 5u);
  ASSERT_EQ(typePorts.size(), 5u);
  vpiHandle interfaceType =
      vpi_handle(vpiTypespec, variables.at("single_port"));
  ASSERT_NE(interfaceType, nullptr);
  EXPECT_EQ(vpi_get(vpiType, interfaceType), vpiInterfaceTypespec);
  for (const char *name : {"single_port", "ports[2][-1]", "ports[2][0]",
                           "ports[1][-1]", "ports[1][0]"}) {
    ASSERT_EQ(ports.count(name), 1u);
    ASSERT_EQ(typePorts.count(name), 1u);
    EXPECT_EQ(vpi_get(vpiType, ports.at(name)), vpiVirtualInterfaceVar);
    EXPECT_EQ(vpi_get(vpiArrayMember, ports.at(name)),
              std::string_view(name) != "single_port");
    vpiHandle type = vpi_handle(vpiTypespec, ports.at(name));
    ASSERT_NE(type, nullptr);
    EXPECT_EQ(vpi_compare_objects(type, interfaceType), 1);
    EXPECT_EQ(vpi_release_handle(type), 1);
    vpiHandle scope = vpi_handle(vpiScope, ports.at(name));
    ASSERT_NE(scope, nullptr);
    EXPECT_EQ(vpi_compare_objects(scope, objectHandle), 1);
    EXPECT_EQ(vpi_release_handle(scope), 1);
    std::string path = "top.obj." + std::string(name);
    vpiHandle named = vpi_handle_by_name(path.data(), nullptr);
    ASSERT_NE(named, nullptr);
    EXPECT_EQ(vpi_compare_objects(named, ports.at(name)), 1);
    EXPECT_EQ(vpi_release_handle(named), 1);
  }
  EXPECT_EQ(
      vpi_compare_objects(ports.at("ports[2][-1]"), ports.at("ports[2][0]")),
      0);
  vpiHandle pendingEvents = vpi_iterate(vpiNamedEvent, arrays.at("events"));
  vpiHandle pendingPorts = vpi_iterate(vpiVirtualInterfaceVar, objectHandle);
  ASSERT_NE(pendingEvents, nullptr);
  ASSERT_NE(pendingPorts, nullptr);
  bool enteredArray = false;
  while (vpiHandle port = vpi_scan(pendingPorts)) {
    const char *name = vpi_get_str(vpiName, port);
    ASSERT_NE(name, nullptr);
    enteredArray = std::string_view(name).substr(0, 6) == "ports[";
    EXPECT_EQ(vpi_release_handle(port), 1);
    if (enteredArray)
      break;
  }
  ASSERT_TRUE(enteredArray);
  vpiHandle use = vpi_handle(vpiUse, pendingPorts);
  ASSERT_NE(use, nullptr);
  EXPECT_EQ(vpi_compare_objects(use, objectHandle), 1);
  word = 0;
  ASSERT_EQ(talos_rt_v1_design_write(runtime, variable, &word, nullptr, 64),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_root_pop(lane, &root), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_collect(lane), TALOS_RT_OK);
  for (vpiHandle stale :
       {selectedEvent, arrays.at("events"), ports.at("ports[2][-1]"), use}) {
    EXPECT_EQ(vpi_get(vpiType, stale), vpiUndefined);
    EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
  }
  for (vpiHandle iterator : {pendingEvents, pendingPorts}) {
    EXPECT_EQ(vpi_scan(iterator), nullptr);
    EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
  }
  EXPECT_EQ(vpi_get(vpiType, staticEvent), vpiNamedEvent);
  EXPECT_EQ(vpi_get(vpiType, lexicalEvent), vpiNamedEvent);
  EXPECT_EQ(vpi_put_value(lexicalEvent, &trigger, nullptr, vpiNoDelay),
            nullptr);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiNotice);
  EXPECT_EQ(vpi_get(vpiType, arrays.at("shared_events")), vpiNamedEventArray);
  EXPECT_EQ(vpi_get(vpiType, eventType), vpiEventTypespec);
  EXPECT_EQ(vpi_get(vpiType, interfaceType), vpiInterfaceTypespec);
  for (auto *handles :
       {&typeArrays, &lexicalArrays, &typeVariables, &typePorts})
    for (auto [name, handle] : *handles) {
      EXPECT_NE(vpi_get(vpiType, handle), vpiUndefined);
      EXPECT_EQ(vpi_release_handle(handle), 1);
    }
  for (vpiHandle handle :
       {arrays.at("shared_events"), staticEvent, staticType, lexicalEvent,
        definition, eventType, interfaceType, canonical, variableHandle})
    EXPECT_EQ(vpi_release_handle(handle), 1);
  ASSERT_EQ(talos_rt_v1_gc_lane_leave(lane), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_lane_destroy(lane), TALOS_RT_OK);
  talos_rt_v1_context_destroy(runtime);
}

TEST(GeneratedDesignDatabase, VirtualInterfaceActual) {
  const char *inputPath = std::getenv("TALOS_TEST_INPUT");
  ASSERT_NE(inputPath, nullptr);
  mlir::DialectRegistry registry;
  registry.insert<mlir::arith::ArithDialect, mlir::cf::ControlFlowDialect,
                  talos::schedule::ScheduleDialect,
                  talos::sim::TalosSimulationDialect>();
  mlir::MLIRContext context(registry);
  auto module = mlir::parseSourceFile<mlir::ModuleOp>(inputPath, &context);
  ASSERT_TRUE(module);
  auto design = *module->getOps<talos::sim::SimDesignOp>().begin();
  auto layouts = talos::analysis::ManagedClassLayoutAnalysis::compute(
      design,
      llvm::DataLayout((*module)
                           ->getAttrOfType<mlir::StringAttr>("llvm.data_layout")
                           .getValue()));
  ASSERT_TRUE(mlir::succeeded(layouts));
  talos::SimulationBytecodeOptions options;
  options.vpi = "full";
  auto encoded = talos::encodeSimulationDesign(design, options);
  ASSERT_TRUE(mlir::succeeded(encoded));
  uint64_t checksum = 0;
  for (unsigned byte = 0; byte != 8; ++byte)
    checksum |= uint64_t{encoded->bytecode[32 + byte]} << (byte * 8);
  talos_rt_execution_descriptor_v1 execution{TALOS_RT_VERSION,
                                             encoded->executionFlags,
                                             0,
                                             encoded->bytecode.data(),
                                             encoded->bytecode.size(),
                                             encoded->designDatabase.data(),
                                             encoded->designDatabase.size(),
                                             encoded->stateBitCount,
                                             checksum,
                                             nullptr,
                                             0,
                                             0,
                                             0,
                                             nullptr,
                                             0,
                                             nullptr,
                                             0};
  ASSERT_EQ(talos_rt_v1_design_validate(&execution), TALOS_RT_OK);
  {
    const auto &image = encoded->designDatabase;
    HeaderView header(image.data());
    SemanticDirectoryView directory(image.data() + header.getReserved());
    ASSERT_EQ(directory.getExpressionNodeCount(), 2u);
    uint64_t eventOffset = directory.getExpressionNodeOffset();
    uint64_t clockOffset = eventOffset + ExpressionNodeLayout.size;
    ExpressionNodeView eventNode(image.data() + eventOffset);
    ExpressionNodeView clockNode(image.data() + clockOffset);
    ASSERT_EQ(eventNode.getKind(), vpiNamedEvent);
    ASSERT_EQ(clockNode.getKind(), vpiClockingBlock);
    ASSERT_NE(eventNode.getFrozenValueIndex(), 0u);
    EXPECT_EQ(clockNode.getFrozenValueIndex(), eventNode.getFrozenValueIndex());
    EXPECT_EQ(eventNode.getOperandCount(), 1u);
    EXPECT_EQ(clockNode.getOperandCount(), 1u);
    auto rejectsClockingName = [&](uint32_t eventName, uint32_t clockName) {
      auto bytes = image;
      ExpressionNodeWriter(bytes.data() + eventOffset)
          .setFrozenValueIndex(eventName);
      ExpressionNodeWriter(bytes.data() + clockOffset)
          .setFrozenValueIndex(clockName);
      HeaderWriter(bytes.data())
          .setChecksum(talos_stable_image_checksum(bytes.data(), bytes.size(),
                                                   field::HeaderChecksum));
      auto invalid = execution;
      invalid.design_database = bytes.data();
      EXPECT_EQ(talos_rt_v1_design_validate(&invalid), TALOS_RT_INVALID_DESIGN);
    };
    auto name = eventNode.getFrozenValueIndex();
    rejectsClockingName(name + 1,
                        name + 1); // Suffix inside an interned string.
    rejectsClockingName(name, eventNode.getFile());
  }
  talos_rt_context *runtime = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&execution, &runtime),
            TALOS_RT_OK);
  talos_rt_gc_lane_v1 *lane = nullptr;
  ASSERT_EQ(talos_rt_v1_gc_lane_create(runtime, &lane), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_lane_enter(lane), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(runtime, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(runtime), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(runtime), TALOS_RT_OK);
  auto lookup = [&](std::string_view name) {
    talos_rt_design_cursor_v1 cursor{};
    EXPECT_EQ(talos_rt_cached_design_lookup(
                  runtime, reinterpret_cast<const uint8_t *>(name.data()),
                  name.size(), &cursor),
              TALOS_RT_OK)
        << name;
    return cursor;
  };
  auto named = [](std::string name) {
    vpiHandle handle = vpi_handle_by_name(name.data(), nullptr);
    EXPECT_NE(handle, nullptr) << name;
    return handle;
  };
  auto inventory = [](PLI_INT32 selector, vpiHandle owner) {
    std::unordered_map<std::string, vpiHandle> result;
    vpiHandle iterator = vpi_iterate(selector, owner);
    EXPECT_NE(iterator, nullptr);
    if (!iterator)
      return result;
    while (vpiHandle member = vpi_scan(iterator)) {
      const char *name = vpi_get_str(vpiName, member);
      EXPECT_NE(name, nullptr);
      if (name) {
        EXPECT_TRUE(result.emplace(name, member).second) << name;
      }
    }
    EXPECT_EQ(vpi_chk_error(nullptr), 0);
    return result;
  };
  vpiHandle top = named("top");
  vpiHandle first = named("top.first");
  vpiHandle second = named("top.second");
  const auto plainStorage = lookup("top.plain");
  auto firstPorts = inventory(vpiModport, first);
  auto secondPorts = inventory(vpiModport, second);
  ASSERT_EQ(firstPorts.size(), 3u);
  ASSERT_EQ(secondPorts.size(), 2u);
  ASSERT_EQ(firstPorts.count("m.dot"), 1u);
  ASSERT_EQ(secondPorts.count("m.dot"), 1u);
  ASSERT_EQ(firstPorts.count("spare"), 1u);
  EXPECT_EQ(secondPorts.count("spare"), 0u);
  EXPECT_EQ(
      vpi_compare_objects(firstPorts.at("m.dot"), secondPorts.at("m.dot")), 0);
  EXPECT_STREQ(vpi_get_str(vpiFullName, firstPorts.at("m.dot")),
               "top.first.\\m.dot ");
  for (auto [id, scopeHandle, scopeName, ports] :
       {std::tuple{UINT64_C(2), first, "top.first", &firstPorts},
        std::tuple{UINT64_C(3), second, "top.second", &secondPorts}}) {
    talos_rt_design_cursor_v1 scope{};
    ASSERT_EQ(talos_rt_cached_vpi_scope(runtime, id, &scope), TALOS_RT_OK);
    EXPECT_EQ(scope.offset, lookup(scopeName).offset);
    for (auto &[name, handle] : *ports) {
      talos_rt_design_cursor_v1 modport{};
      ASSERT_EQ(talos_rt_cached_vpi_modport(
                    runtime, scope,
                    reinterpret_cast<const uint8_t *>(name.data()), name.size(),
                    &modport),
                TALOS_RT_OK);
      VPIModportBinding binding{};
      ASSERT_EQ(talos_rt_cached_vpi_modport_binding(runtime, modport, &binding),
                TALOS_RT_OK);
      EXPECT_EQ(binding.scope.offset, scope.offset);
      EXPECT_EQ(std::string_view(reinterpret_cast<const char *>(binding.name),
                                 binding.nameSize),
                name);
      vpiHandle owner = vpi_handle(vpiInterface, handle);
      ASSERT_NE(owner, nullptr);
      EXPECT_EQ(vpi_compare_objects(owner, scopeHandle), 1);
      EXPECT_EQ(vpi_release_handle(owner), 1);
    }
    talos_rt_design_cursor_v1 absent{};
    const uint8_t suffix[] = "dot";
    EXPECT_EQ(talos_rt_cached_vpi_modport(runtime, scope, suffix, 3, &absent),
              TALOS_RT_EOF);
    VPIModportBinding absentBinding{};
    EXPECT_EQ(
        talos_rt_cached_vpi_modport_binding(runtime, scope, &absentBinding),
        TALOS_RT_INVALID_HANDLE);
  }
  talos_rt_design_cursor_v1 absent{};
  EXPECT_EQ(talos_rt_cached_vpi_scope(runtime, 999, &absent), TALOS_RT_EOF);

  const auto *layout = layouts->lookup(uint64_t{1});
  ASSERT_NE(layout, nullptr);
  std::unordered_map<std::string, uint64_t> offsets;
  for (const auto &field : layout->fields) {
    auto declaration = field.declaration;
    offsets.emplace(declaration.getSymName().str(), field.offset);
  }
  const auto *baseLayout = layouts->lookup(uint64_t{2});
  ASSERT_NE(baseLayout, nullptr);
  talos_rt_class_descriptor_v1 baseDescriptor{};
  baseDescriptor.version = TALOS_RT_VERSION;
  baseDescriptor.class_id = 2;
  baseDescriptor.instance_size = baseLayout->size;
  baseDescriptor.instance_alignment = baseLayout->alignment;
  ASSERT_EQ(talos_rt_v1_class_register(runtime, &baseDescriptor), TALOS_RT_OK);
  talos_rt_class_descriptor_v1 descriptor{};
  descriptor.base = &baseDescriptor;
  descriptor.version = TALOS_RT_VERSION;
  descriptor.class_id = 1;
  descriptor.instance_size = layout->size;
  descriptor.instance_alignment = layout->alignment;
  ASSERT_EQ(talos_rt_v1_class_register(runtime, &descriptor), TALOS_RT_OK);
  talos_rt_object_v1 *object = nullptr;
  ASSERT_EQ(talos_rt_v1_object_allocate(lane, &descriptor, &object),
            TALOS_RT_OK);
  talos_rt_gc_root_v1 root{};
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &root, &object), TALOS_RT_OK);
  auto objectStorage = lookup("top.obj");
  uint64_t objectWord = talos_rt_managed_word_from_object(object);
  ASSERT_EQ(talos_rt_v1_design_write(runtime, objectStorage, &objectWord,
                                     nullptr, 64),
            TALOS_RT_OK);
  vpiHandle variable = named("top.obj");
  vpiHandle receiver = vpi_handle(vpiClassObj, variable);
  vpiHandle canonical = vpi_handle(vpiClassTypespec, variable);
  ASSERT_NE(receiver, nullptr);
  ASSERT_NE(canonical, nullptr);
  vpiHandle definition = vpi_handle(vpiClassDefn, canonical);
  ASSERT_NE(definition, nullptr);
  auto variables = inventory(vpiVariables, top);
  auto fields = inventory(vpiVariables, receiver);
  auto declaredFields = inventory(vpiVariables, canonical);
  auto lexicalFields = inventory(vpiVariables, definition);
  EXPECT_EQ(variables.size(), 5u);
  vpiHandle mailbox = vpi_handle(vpiClassTypespec, variables.at("mb"));
  ASSERT_NE(mailbox, nullptr);
  EXPECT_EQ(vpi_get(vpiClassType, mailbox), vpiMailboxClass);
  vpi_release_handle(mailbox);
  ASSERT_EQ(fields.size(), 4u);
  ASSERT_EQ(declaredFields.size(), 4u);
  ASSERT_EQ(lexicalFields.size(), 1u);
  EXPECT_EQ(vpi_get(vpiType, variables.at("ports")), vpiArrayVar);
  auto globalPorts = inventory(vpiVirtualInterfaceVar, top);
  auto objectPorts = inventory(vpiVirtualInterfaceVar, receiver);
  // A lexical extends node does not turn declaration iteration into a
  // specialized class ancestry walk.
  auto lexicalPorts = inventory(vpiVirtualInterfaceVar, definition);
  ASSERT_EQ(lexicalPorts.size(), 1u);
  ASSERT_EQ(lexicalPorts.count("shared"), 1u);
  EXPECT_EQ(vpi_compare_objects(lexicalPorts.at("shared"),
                                lexicalFields.at("shared")),
            1);
  EXPECT_EQ(vpi_get(vpiIsModPort, lexicalPorts.at("shared")), 1);
  EXPECT_EQ(vpi_handle(vpiActual, lexicalPorts.at("shared")), nullptr);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiNotice);
  ASSERT_EQ(globalPorts.size(), 5u);
  ASSERT_EQ(objectPorts.size(), 6u);
  for (auto *ports : {&globalPorts, &objectPorts})
    for (auto &[name, handle] : *ports) {
      EXPECT_EQ(vpi_handle(vpiActual, handle), nullptr) << name;
      EXPECT_EQ(vpi_chk_error(nullptr), 0) << name;
      EXPECT_EQ(vpi_get(vpiIsModPort, handle), name != "plain");
    }
  EXPECT_EQ(vpi_handle(vpiActual, declaredFields.at("port")), nullptr);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiNotice);
  EXPECT_EQ(vpi_handle(vpiActual, lexicalFields.at("shared")), nullptr);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiNotice);

  auto writeGlobal = [&](std::string_view name, uint64_t scopeID) {
    EXPECT_EQ(
        talos_rt_v1_design_write(runtime, lookup(name), &scopeID, nullptr, 64),
        TALOS_RT_OK);
  };
  auto writeField = [&](const char *name, uint64_t scopeID) {
    EXPECT_EQ(talos_rt_v1_object_write(object, offsets.at(name), &scopeID,
                                       sizeof(scopeID)),
              TALOS_RT_OK);
  };
  talos_rt_design_cursor_v1 canonicalCursor{};
  ASSERT_EQ(talos_rt_cached_vpi_class_typespec(runtime, 1, &canonicalCursor),
            TALOS_RT_OK);
  VPIRelationRange members{};
  ASSERT_EQ(talos_rt_cached_vpi_relation_range(runtime, canonicalCursor,
                                               vpiVariables, true, &members),
            TALOS_RT_OK);
  talos_rt_design_cursor_v1 staticStorage{};
  for (uint64_t index = 0; index != members.count; ++index) {
    talos_rt_design_cursor_v1 member{};
    uint32_t kind = 0;
    bool statement = false;
    ASSERT_EQ(talos_rt_cached_vpi_relation_target(
                  runtime, members.first + index, &member, &kind, &statement),
              TALOS_RT_OK);
    VPIClassMemberBinding binding{};
    ASSERT_EQ(talos_rt_cached_vpi_class_member(runtime, member, &binding),
              TALOS_RT_OK);
    if (binding.isStatic)
      staticStorage = binding.backingStorage;
  }
  ASSERT_NE(staticStorage.offset, 0u);
  writeGlobal("top.plain", 2);
  writeGlobal("top.port", 3);
  std::array<uint64_t, 3> globalValues{2, 3, 0};
  ASSERT_EQ(talos_rt_v1_design_write(runtime, lookup("top.ports"),
                                     globalValues.data(), nullptr, 192),
            TALOS_RT_OK);
  writeField("plain", 3);
  writeField("port", 2);
  std::array<uint64_t, 3> objectValues{0, 2, 3};
  ASSERT_EQ(talos_rt_v1_object_write(object, offsets.at("ports"),
                                     objectValues.data(), sizeof(objectValues)),
            TALOS_RT_OK);
  uint64_t sharedValue = 3;
  ASSERT_EQ(talos_rt_v1_design_write(runtime, staticStorage, &sharedValue,
                                     nullptr, 64),
            TALOS_RT_OK);
  auto expectActual = [](vpiHandle source, vpiHandle expected) {
    vpiHandle actual = vpi_handle(vpiActual, source);
    EXPECT_EQ(vpi_chk_error(nullptr), 0);
    if (expected) {
      EXPECT_NE(actual, nullptr);
      if (actual) {
        EXPECT_EQ(vpi_compare_objects(actual, expected), 1);
        EXPECT_EQ(vpi_release_handle(actual), 1);
      }
    } else {
      EXPECT_EQ(actual, nullptr);
    }
  };
  // IEEE 1800-2023 37.48 and 37.61. A retained occurrence follows the
  // changing virtual-interface value, even for an escaped clocking name.
  vpiHandle initial = named("top.initial");
  ASSERT_NE(initial, nullptr);
  vpiHandle control = vpi_handle(vpiStmt, initial);
  ASSERT_NE(control, nullptr);
  EXPECT_EQ(vpi_get(vpiType, control), vpiEventControl);
  vpiHandle event = vpi_handle(vpiCondition, control);
  ASSERT_NE(event, nullptr);
  EXPECT_EQ(vpi_get(vpiType, event), vpiNamedEvent);
  vpiHandle clocking = vpi_handle(vpiPrefix, event);
  ASSERT_NE(clocking, nullptr);
  EXPECT_EQ(vpi_get(vpiType, clocking), vpiClockingBlock);
  vpiHandle clockReceiver = vpi_handle(vpiPrefix, clocking);
  ASSERT_NE(clockReceiver, nullptr);
  EXPECT_EQ(vpi_compare_objects(clockReceiver, globalPorts.at("plain")), 1);
  EXPECT_STREQ(vpi_get_str(vpiName, event), "cb.dot");
  EXPECT_STREQ(vpi_get_str(vpiName, clocking), "cb.dot");
  EXPECT_STREQ(vpi_get_str(vpiFile, event), "virtual-clocking.sv");
  EXPECT_EQ(vpi_get(vpiLineNo, clocking), 10);
  auto firstBlocks = inventory(vpiClockingBlock, first);
  auto secondBlocks = inventory(vpiClockingBlock, second);
  ASSERT_EQ(firstBlocks.count("cb.dot"), 1u);
  ASSERT_EQ(secondBlocks.count("cb.dot"), 1u);
  expectActual(clocking, firstBlocks.at("cb.dot"));
  EXPECT_EQ(vpi_get(vpiHasActual, event), 1);
  writeGlobal("top.plain", 3);
  expectActual(clocking, secondBlocks.at("cb.dot"));
  EXPECT_EQ(vpi_get(vpiHasActual, event), 1);
  writeGlobal("top.plain", 0);
  expectActual(clocking, nullptr);
  EXPECT_EQ(vpi_get(vpiHasActual, event), 0);
  writeGlobal("top.plain", 2);
  for (vpiHandle handle : {firstBlocks.at("cb.dot"), secondBlocks.at("cb.dot"),
                           clockReceiver, clocking, event, control, initial})
    EXPECT_EQ(vpi_release_handle(handle), 1);
  expectActual(globalPorts.at("plain"), first);
  expectActual(globalPorts.at("port"), secondPorts.at("m.dot"));
  expectActual(globalPorts.at("ports[-1]"), firstPorts.at("m.dot"));
  expectActual(globalPorts.at("ports[0]"), secondPorts.at("m.dot"));
  expectActual(globalPorts.at("ports[1]"), nullptr);
  expectActual(objectPorts.at("plain"), second);
  expectActual(objectPorts.at("port"), firstPorts.at("m.dot"));
  expectActual(objectPorts.at("ports[-1]"), nullptr);
  expectActual(objectPorts.at("ports[0]"), firstPorts.at("m.dot"));
  expectActual(objectPorts.at("ports[1]"), secondPorts.at("m.dot"));
  expectActual(objectPorts.at("shared"), secondPorts.at("m.dot"));
  expectActual(declaredFields.at("shared"), secondPorts.at("m.dot"));
  for (auto [array, index, expected] :
       {std::tuple{variables.at("ports"), -1, globalPorts.at("ports[-1]")},
        std::tuple{fields.at("ports"), 0, objectPorts.at("ports[0]")}}) {
    vpiHandle selected = vpi_handle_by_index(array, index);
    ASSERT_NE(selected, nullptr);
    EXPECT_EQ(vpi_compare_objects(selected, expected), 1);
    expectActual(selected, firstPorts.at("m.dot"));
    EXPECT_EQ(vpi_release_handle(selected), 1);
  }
  vpiHandle declaredType = vpi_handle(vpiTypespec, fields.at("port"));
  vpiHandle plainType = vpi_handle(vpiTypespec, globalPorts.at("plain"));
  vpiHandle selectedType = vpi_handle(vpiTypespec, globalPorts.at("ports[-1]"));
  ASSERT_NE(declaredType, nullptr);
  ASSERT_NE(plainType, nullptr);
  ASSERT_NE(selectedType, nullptr);
  EXPECT_EQ(vpi_get(vpiIsModPort, declaredType), 1);
  EXPECT_EQ(vpi_get(vpiIsModPort, plainType), 0);
  EXPECT_EQ(vpi_compare_objects(declaredType, selectedType), 1);
  vpiHandle savedInterface = vpi_handle(vpiActual, globalPorts.at("plain"));
  vpiHandle savedModport = vpi_handle(vpiActual, objectPorts.at("port"));
  ASSERT_NE(savedInterface, nullptr);
  ASSERT_NE(savedModport, nullptr);
  writeGlobal("top.plain", 3);
  writeField("port", 3);
  globalValues[0] = 3;
  ASSERT_EQ(talos_rt_v1_design_write(runtime, lookup("top.ports"),
                                     globalValues.data(), nullptr, 192),
            TALOS_RT_OK);
  objectValues[1] = 3;
  ASSERT_EQ(talos_rt_v1_object_write(object, offsets.at("ports"),
                                     objectValues.data(), sizeof(objectValues)),
            TALOS_RT_OK);
  sharedValue = 2;
  ASSERT_EQ(talos_rt_v1_design_write(runtime, staticStorage, &sharedValue,
                                     nullptr, 64),
            TALOS_RT_OK);
  expectActual(globalPorts.at("plain"), second);
  expectActual(objectPorts.at("port"), secondPorts.at("m.dot"));
  expectActual(globalPorts.at("ports[-1]"), secondPorts.at("m.dot"));
  expectActual(objectPorts.at("ports[0]"), secondPorts.at("m.dot"));
  expectActual(objectPorts.at("shared"), firstPorts.at("m.dot"));
  EXPECT_EQ(vpi_compare_objects(savedInterface, first), 1);
  EXPECT_EQ(vpi_compare_objects(savedModport, firstPorts.at("m.dot")), 1);
  EXPECT_EQ(vpi_handle(vpiActual, lexicalFields.at("shared")), nullptr);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiNotice);

  objectWord = 0;
  ASSERT_EQ(talos_rt_v1_design_write(runtime, objectStorage, &objectWord,
                                     nullptr, 64),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_root_pop(lane, &root), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_collect(lane), TALOS_RT_OK);
  EXPECT_EQ(vpi_handle(vpiActual, objectPorts.at("port")), nullptr);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
  EXPECT_EQ(vpi_get(vpiType, savedInterface), vpiInterface);
  EXPECT_EQ(vpi_get(vpiType, savedModport), vpiModport);
  EXPECT_EQ(vpi_get(vpiType, declaredType), vpiInterfaceTypespec);
  expectActual(objectPorts.at("shared"), firstPorts.at("m.dot"));
  EXPECT_EQ(vpi_handle(vpiActual, lexicalFields.at("shared")), nullptr);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiNotice);
  for (auto *handles : {&firstPorts, &secondPorts, &variables, &globalPorts,
                        &declaredFields, &lexicalFields, &lexicalPorts})
    for (auto &[name, handle] : *handles)
      EXPECT_EQ(vpi_release_handle(handle), 1);
  for (vpiHandle handle :
       {top, first, second, variable, canonical, definition,
        fields.at("shared"), objectPorts.at("shared"), declaredType, plainType,
        selectedType, savedInterface, savedModport})
    EXPECT_EQ(vpi_release_handle(handle), 1);
  ASSERT_EQ(talos_rt_v1_gc_lane_leave(lane), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_lane_destroy(lane), TALOS_RT_OK);
  talos_rt_v1_context_destroy(runtime);

  HeaderView header(encoded->designDatabase.data());
  SemanticDirectoryView directory(encoded->designDatabase.data() +
                                  header.getReserved());
  ASSERT_EQ(directory.getModportBindingCount(), 5u);
  const uint64_t bindingOffset = directory.getModportBindingOffset();
  ModportBindingView firstBinding(encoded->designDatabase.data() +
                                  bindingOffset);
  uint64_t sameScopeRow = UINT64_MAX, otherScopeRow = UINT64_MAX;
  uint32_t interiorName = 0;
  for (uint64_t index = 1; index != directory.getModportBindingCount();
       ++index) {
    uint64_t offset = bindingOffset + index * ModportBindingLayout.size;
    ModportBindingView binding(encoded->designDatabase.data() + offset);
    if (std::strlen(reinterpret_cast<const char *>(
            encoded->designDatabase.data() + header.getStringOffset() +
            binding.getName())) > 1)
      interiorName = binding.getName();
    if (binding.getScopeIndex() == firstBinding.getScopeIndex())
      sameScopeRow = offset;
    else
      otherScopeRow = offset;
  }
  ASSERT_NE(sameScopeRow, UINT64_MAX);
  ASSERT_NE(otherScopeRow, UINT64_MAX);
  ASSERT_NE(interiorName, 0u);
  auto original = [&] {
    return std::vector<uint8_t>(encoded->designDatabase.begin(),
                                encoded->designDatabase.end());
  };
  auto expectRejected = [&](std::vector<uint8_t> image) {
    put64(image, field::HeaderChecksum, imageChecksum(image));
    execution.design_database = image.data();
    execution.design_database_size = image.size();
    EXPECT_EQ(talos_rt_v1_design_validate(&execution), TALOS_RT_INVALID_DESIGN);
  };
  auto image = original();
  uint32_t packed = 0;
  ASSERT_TRUE(tryPackTableIndex(TableKind::Scope, 0, packed));
  ModportBindingWriter(image.data() + bindingOffset)
      .setModportIndexAndTable(packed);
  expectRejected(std::move(image));
  image = original();
  ModportBindingWriter(image.data() + bindingOffset).setScopeIndex(UINT32_MAX);
  expectRejected(std::move(image));
  image = original();
  ModportBindingWriter(image.data() + bindingOffset).setScopeIndex(0);
  expectRejected(std::move(image));
  image = original();
  ModportBindingWriter(image.data() + bindingOffset)
      .setScopeIndex(
          ModportBindingView(image.data() + otherScopeRow).getScopeIndex());
  expectRejected(std::move(image));
  image = original();
  ModportBindingWriter(image.data() + sameScopeRow)
      .setModportIndexAndTable(firstBinding.getModportIndexAndTable());
  expectRejected(std::move(image));
  image = original();
  ModportBindingWriter(image.data() + sameScopeRow)
      .setName(firstBinding.getName());
  expectRejected(std::move(image));
  image = original();
  ModportBindingWriter(image.data() + bindingOffset).setName(UINT32_MAX);
  expectRejected(std::move(image));
  image = original();
  ModportBindingWriter(image.data() + bindingOffset).setName(interiorName + 1);
  expectRejected(std::move(image));
  image = original();
  SemanticDirectoryWriter(image.data() + header.getReserved())
      .setModportBindingCount(directory.getModportBindingCount() - 1);
  expectRejected(std::move(image));
  image = original();
  ModportBindingWriter(image.data() + bindingOffset).setReserved(1);
  expectRejected(std::move(image));
  image = original();
  ObjectWriter(image.data() + staticStorage.offset)
      .setCaps(ObjectView(image.data() + staticStorage.offset).getCaps() &
               ~TALOS_RT_DESIGN_CAP_LEXICAL_ANCHOR);
  expectRejected(std::move(image));
  image = original();
  ObjectWriter(image.data() + plainStorage.offset)
      .setCaps(ObjectView(image.data() + plainStorage.offset).getCaps() |
               TALOS_RT_DESIGN_CAP_LEXICAL_ANCHOR);
  expectRejected(std::move(image));
}

TEST(GeneratedDesignDatabase, BuiltinClassInheritance) {
  const char *inputPath = std::getenv("TALOS_TEST_INPUT");
  ASSERT_NE(inputPath, nullptr);
  mlir::DialectRegistry registry;
  registry.insert<mlir::arith::ArithDialect, mlir::cf::ControlFlowDialect,
                  talos::schedule::ScheduleDialect,
                  talos::sim::TalosSimulationDialect>();
  mlir::MLIRContext context(registry);
  auto module = mlir::parseSourceFile<mlir::ModuleOp>(inputPath, &context);
  ASSERT_TRUE(module);
  auto design = *module->getOps<talos::sim::SimDesignOp>().begin();
  talos::SimulationBytecodeOptions options;
  options.vpi = "read";
  auto encoded = talos::encodeSimulationDesign(design, options);
  ASSERT_TRUE(mlir::succeeded(encoded));
  uint64_t checksum = 0;
  for (unsigned byte = 0; byte != 8; ++byte)
    checksum |= uint64_t{encoded->bytecode[32 + byte]} << (byte * 8);
  talos_rt_execution_descriptor_v1 execution{TALOS_RT_VERSION,
                                             encoded->executionFlags,
                                             0,
                                             encoded->bytecode.data(),
                                             encoded->bytecode.size(),
                                             encoded->designDatabase.data(),
                                             encoded->designDatabase.size(),
                                             encoded->stateBitCount,
                                             checksum,
                                             nullptr,
                                             0,
                                             0,
                                             0,
                                             nullptr,
                                             0,
                                             nullptr,
                                             0};
  ASSERT_EQ(talos_rt_v1_design_validate(&execution), TALOS_RT_OK);
  talos_rt_context *runtime = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&execution, &runtime),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(runtime, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(runtime), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(runtime), TALOS_RT_OK);

  vpiHandle sharedBuiltinType = nullptr;
  for (const char *name : {"S", "E"}) {
    vpiHandle definition = talos::test::findVPIUnitMember(vpiClassDefn, name);
    ASSERT_NE(definition, nullptr);
    EXPECT_EQ(vpi_get(vpiType, definition), vpiClassDefn);
    vpiHandle iterator = vpi_iterate(vpiClassTypespec, definition);
    ASSERT_NE(iterator, nullptr);
    vpiHandle specialization = vpi_scan(iterator);
    ASSERT_NE(specialization, nullptr);
    EXPECT_EQ(vpi_scan(iterator), nullptr);
    EXPECT_EQ(vpi_get(vpiClassType, specialization), vpiUserDefinedClass);
    vpiHandle builtinType = vpi_handle(vpiExtends, specialization);
    ASSERT_NE(builtinType, nullptr);
    EXPECT_EQ(vpi_get(vpiType, builtinType), vpiClassTypespec);
    EXPECT_EQ(vpi_get(vpiClassType, builtinType), vpiSemaphoreClass);
    EXPECT_EQ(vpi_handle(vpiClassDefn, builtinType), nullptr);
    EXPECT_EQ(vpi_chk_error(nullptr), 0);
    EXPECT_EQ(vpi_handle(vpiExtends, builtinType), nullptr);
    EXPECT_EQ(vpi_chk_error(nullptr), 0);
    for (PLI_INT32 relation : {vpiVariables, vpiMethods}) {
      EXPECT_EQ(vpi_iterate(relation, builtinType), nullptr);
      EXPECT_EQ(vpi_chk_error(nullptr), 0);
    }

    // The lexical extends node and specialized direct base refer to the same
    // declared builtin type. Separate derived definitions share that identity.
    vpiHandle extends = vpi_handle(vpiExtends, definition);
    ASSERT_NE(extends, nullptr);
    EXPECT_EQ(vpi_get(vpiType, extends), vpiExtends);
    vpiHandle owner = vpi_handle(vpiClassDefn, extends);
    ASSERT_NE(owner, nullptr);
    EXPECT_EQ(vpi_compare_objects(owner, definition), 1);
    vpiHandle lexicalBase = vpi_handle(vpiClassTypespec, extends);
    ASSERT_NE(lexicalBase, nullptr);
    EXPECT_EQ(vpi_compare_objects(lexicalBase, builtinType), 1);
    if (sharedBuiltinType) {
      EXPECT_EQ(vpi_compare_objects(sharedBuiltinType, builtinType), 1);
      EXPECT_EQ(vpi_release_handle(builtinType), 1);
    } else {
      sharedBuiltinType = builtinType;
    }
    // The private payload field is an implementation detail, not a source
    // class variable, in either view of these otherwise fieldless classes.
    EXPECT_EQ(vpi_iterate(vpiVariables, definition), nullptr);
    EXPECT_EQ(vpi_chk_error(nullptr), 0);
    EXPECT_EQ(vpi_iterate(vpiVariables, specialization), nullptr);
    EXPECT_EQ(vpi_chk_error(nullptr), 0);
    for (vpiHandle handle :
         {lexicalBase, owner, extends, specialization, definition})
      EXPECT_EQ(vpi_release_handle(handle), 1);
  }
  ASSERT_NE(sharedBuiltinType, nullptr);
  EXPECT_EQ(vpi_release_handle(sharedBuiltinType), 1);
  talos_rt_v1_context_destroy(runtime);
}

TEST(GeneratedDesignDatabase, LiveBuiltinClasses) {
  const char *inputPath = std::getenv("TALOS_TEST_INPUT");
  ASSERT_NE(inputPath, nullptr);
  mlir::DialectRegistry registry;
  registry.insert<mlir::arith::ArithDialect, mlir::cf::ControlFlowDialect,
                  talos::schedule::ScheduleDialect,
                  talos::sim::TalosSimulationDialect>();
  mlir::MLIRContext context(registry);
  auto module = mlir::parseSourceFile<mlir::ModuleOp>(inputPath, &context);
  ASSERT_TRUE(module);
  auto design = *module->getOps<talos::sim::SimDesignOp>().begin();
  auto layouts = talos::analysis::ManagedClassLayoutAnalysis::compute(
      design,
      llvm::DataLayout((*module)
                           ->getAttrOfType<mlir::StringAttr>("llvm.data_layout")
                           .getValue()));
  ASSERT_TRUE(mlir::succeeded(layouts));
  talos::SimulationBytecodeOptions options;
  options.vpi = "full";
  auto encoded = talos::encodeSimulationDesign(design, options);
  ASSERT_TRUE(mlir::succeeded(encoded));
  uint64_t checksum = 0;
  for (unsigned byte = 0; byte != 8; ++byte)
    checksum |= uint64_t{encoded->bytecode[32 + byte]} << (byte * 8);
  talos_rt_execution_descriptor_v1 execution{TALOS_RT_VERSION,
                                             encoded->executionFlags,
                                             0,
                                             encoded->bytecode.data(),
                                             encoded->bytecode.size(),
                                             encoded->designDatabase.data(),
                                             encoded->designDatabase.size(),
                                             encoded->stateBitCount,
                                             checksum,
                                             nullptr,
                                             0,
                                             0,
                                             0,
                                             nullptr,
                                             0,
                                             nullptr,
                                             0};
  ASSERT_EQ(talos_rt_v1_design_validate(&execution), TALOS_RT_OK);
  talos_rt_context *runtime = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&execution, &runtime),
            TALOS_RT_OK);
  talos_rt_gc_lane_v1 *lane = nullptr;
  ASSERT_EQ(talos_rt_v1_gc_lane_create(runtime, &lane), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_lane_enter(lane), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(runtime, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(runtime), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(runtime), TALOS_RT_OK);

  std::vector<vpiHandle> handles;
  auto keep = [&](vpiHandle handle) {
    EXPECT_NE(handle, nullptr);
    if (handle)
      handles.push_back(handle);
    return handle;
  };
  auto lookup = [&](std::string name) {
    return keep(vpi_handle_by_name(name.data(), nullptr));
  };
  auto specialization = [&](const char *name) {
    vpiHandle definition = lookup(name);
    vpiHandle iterator = vpi_iterate(vpiClassTypespec, definition);
    EXPECT_NE(iterator, nullptr);
    vpiHandle type = keep(iterator ? vpi_scan(iterator) : nullptr);
    if (iterator) {
      EXPECT_EQ(vpi_scan(iterator), nullptr);
    }
    return type;
  };
  vpiHandle semaphoreVariable = lookup("top.semaphore");
  vpiHandle aliasedVariable = lookup("top.aliased");
  vpiHandle mailboxVariable = lookup("top.mailbox");
  vpiHandle wideVariable = lookup("top.wide_mailbox");
  vpiHandle firstClassMailbox = lookup("top.mailbox_one");
  vpiHandle secondClassMailbox = lookup("top.mailbox_two");
  vpiHandle sType = specialization("top.S");
  vpiHandle tType = specialization("top.T");
  vpiHandle mType = specialization("top.M");
  vpiHandle semaphoreType = keep(vpi_handle(vpiExtends, sType));
  vpiHandle mailboxType = keep(vpi_handle(vpiExtends, mType));
  vpiHandle declaredSemaphore =
      keep(vpi_handle(vpiClassTypespec, semaphoreVariable));
  vpiHandle declaredMailbox =
      keep(vpi_handle(vpiClassTypespec, mailboxVariable));
  vpiHandle declaredAlias = keep(vpi_handle(vpiClassTypespec, aliasedVariable));
  EXPECT_EQ(vpi_compare_objects(declaredSemaphore, semaphoreType), 1);
  EXPECT_EQ(vpi_compare_objects(declaredMailbox, mailboxType), 1);
  EXPECT_EQ(vpi_compare_objects(declaredAlias, mailboxType), 1);
  EXPECT_EQ(vpi_get(vpiClassType, semaphoreType), vpiSemaphoreClass);
  EXPECT_EQ(vpi_get(vpiClassType, mailboxType), vpiMailboxClass);
  EXPECT_EQ(vpi_handle(vpiClassDefn, semaphoreType), nullptr);
  EXPECT_EQ(vpi_handle(vpiClassDefn, mailboxType), nullptr);
  EXPECT_EQ(vpi_chk_error(nullptr), 0);
  vpiHandle wideType = keep(vpi_handle(vpiClassTypespec, wideVariable));
  EXPECT_EQ(vpi_compare_objects(wideType, mailboxType), 0);
  vpiHandle firstMailboxType =
      keep(vpi_handle(vpiClassTypespec, firstClassMailbox));
  vpiHandle secondMailboxType =
      keep(vpi_handle(vpiClassTypespec, secondClassMailbox));
  EXPECT_EQ(vpi_compare_objects(firstMailboxType, secondMailboxType), 0);
  vpiHandle processVariable = lookup("top.process");
  vpiHandle processAliasVariable = lookup("top.process_alias");
  vpiHandle processType = keep(vpi_handle(vpiClassTypespec, processVariable));
  vpiHandle processAliasType =
      keep(vpi_handle(vpiClassTypespec, processAliasVariable));
  EXPECT_EQ(vpi_compare_objects(processType, processAliasType), 1);
  EXPECT_EQ(vpi_get(vpiClassType, processType), vpiProcessClass);
  EXPECT_EQ(vpi_handle(vpiClassDefn, processType), nullptr);
  EXPECT_EQ(vpi_chk_error(nullptr), 0);

  std::array<talos_rt_class_descriptor_v1, 3> descriptors{};
  std::array<talos_rt_trace_entry_v1, 3> traces{};
  std::array<talos_rt_trace_layout_v1, 3> runtimeLayouts{};
  for (uint64_t id = 1; id <= descriptors.size(); ++id) {
    const auto *layout = layouts->lookup(id);
    ASSERT_NE(layout, nullptr);
    auto &descriptor = descriptors[id - 1];
    auto &trace = traces[id - 1];
    auto &runtimeLayout = runtimeLayouts[id - 1];
    runtimeLayout = {TALOS_RT_VERSION,  0,      layout->size,
                     layout->alignment, &trace, 1};
    trace.count = 1;
    descriptor.version = TALOS_RT_VERSION;
    descriptor.class_id = id;
    descriptor.instance_size = layout->size;
    descriptor.instance_alignment = layout->alignment;
    descriptor.layout = &runtimeLayout;
    if (id == 2) {
      descriptor.base = &descriptors[0];
      trace.kind = TALOS_RT_TRACE_EMBEDDED;
      trace.child_layout = &runtimeLayouts[0];
    } else {
      ASSERT_TRUE(layout->builtinBaseOffset);
      descriptor.builtin_base_offset = *layout->builtinBaseOffset;
      descriptor.builtin_base_kind = id == 1 ? TALOS_RT_BUILTIN_CLASS_SEMAPHORE
                                             : TALOS_RT_BUILTIN_CLASS_MAILBOX;
      trace.offset = *layout->builtinBaseOffset;
      trace.kind = TALOS_RT_TRACE_STRONG;
      trace.slot_kind = id == 1 ? TALOS_RT_MANAGED_SLOT_SEMAPHORE
                                : TALOS_RT_MANAGED_SLOT_MAILBOX;
    }
    ASSERT_EQ(talos_rt_v1_class_register(runtime, &descriptor), TALOS_RT_OK);
  }
  std::array<talos_rt_object_v1 *, 4> objects{};
  talos_rt_gc_root_range_v1 roots{};
  ASSERT_EQ(talos_rt_v1_gc_root_range_push(lane, &roots, objects.data(),
                                           objects.size()),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_semaphore_create(lane, 2, &objects[0]), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_object_allocate(lane, &descriptors[1], &objects[1]),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_mailbox_create_typed(lane, 77, TALOS_RT_ELEMENT_BITS,
                                             TALOS_RT_ELEMENT_SIGNED, 4, 4, 32,
                                             nullptr, 0, 0, &objects[2]),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_object_allocate(lane, &descriptors[2], &objects[3]),
            TALOS_RT_OK);
  for (size_t i = 0; i != 2; ++i) {
    uint64_t payload = talos_rt_managed_word_from_object(objects[2 * i]);
    ASSERT_EQ(
        talos_rt_v1_object_write(objects[2 * i + 1],
                                 descriptors[i ? 2 : 0].builtin_base_offset,
                                 &payload, sizeof(payload)),
        TALOS_RT_OK);
  }
  std::array<talos_rt_design_cursor_v1, 8> storage{};
  const std::array<const char *, 8> names{
      "top.semaphore",   "top.aliased",     "top.mailbox", "top.wide_mailbox",
      "top.mailbox_one", "top.mailbox_two", "top.process", "top.process_alias"};
  for (size_t i = 0; i != names.size(); ++i) {
    ASSERT_EQ(talos_rt_cached_design_lookup(
                  runtime, reinterpret_cast<const uint8_t *>(names[i]),
                  std::strlen(names[i]), &storage[i]),
              TALOS_RT_OK);
  }
  // Match generated scheduler initialization: design state is rooted only
  // after its managed slots are registered with the runtime.
  for (size_t i = 0; i != 6; ++i) {
    ObjectView object(encoded->designDatabase.data() + storage[i].offset);
    ASSERT_EQ(talos_rt_v1_gc_design_candidate_root_register(
                  runtime, object.getStateOffset(),
                  TALOS_RT_MANAGED_ROOT_KIND_CLASS |
                      TALOS_RT_MANAGED_ROOT_KIND_CONTAINER),
              TALOS_RT_OK);
  }
  for (size_t i = 0; i != 3; ++i) {
    uint64_t word = talos_rt_managed_word_from_object(objects[i ? 3 : 1]);
    ASSERT_EQ(talos_rt_v1_design_write(runtime, storage[i], &word, nullptr, 64),
              TALOS_RT_OK);
  }
  vpiHandle semaphoreObject = vpi_handle(vpiClassObj, semaphoreVariable);
  vpiHandle mailboxObject = vpi_handle(vpiClassObj, aliasedVariable);
  vpiHandle mailboxAlias = vpi_handle(vpiClassObj, mailboxVariable);
  ASSERT_NE(semaphoreObject, nullptr);
  ASSERT_NE(mailboxObject, nullptr);
  ASSERT_NE(mailboxAlias, nullptr);
  EXPECT_EQ(vpi_compare_objects(mailboxObject, mailboxAlias), 1);
  EXPECT_EQ(vpi_get64(vpiObjId, semaphoreObject),
            static_cast<PLI_INT64>(talos_rt_v1_object_id(objects[1])));
  EXPECT_NE(vpi_get64(vpiObjId, semaphoreObject),
            static_cast<PLI_INT64>(talos_rt_v1_object_id(objects[0])));
  vpiHandle actualSemaphore =
      keep(vpi_handle(vpiClassTypespec, semaphoreObject));
  vpiHandle actualMailbox = keep(vpi_handle(vpiClassTypespec, mailboxObject));
  EXPECT_EQ(vpi_compare_objects(actualSemaphore, tType), 1);
  EXPECT_EQ(vpi_compare_objects(actualMailbox, mType), 1);
  EXPECT_EQ(vpi_compare_objects(actualSemaphore, semaphoreType), 0);
  EXPECT_EQ(vpi_compare_objects(actualMailbox, mailboxType), 0);
  EXPECT_EQ(vpi_get(vpiClassType, actualSemaphore), vpiUserDefinedClass);
  ASSERT_EQ(talos_rt_v1_gc_root_range_pop(lane, &roots), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_collect(lane), TALOS_RT_OK);
  // Only the builtin-typed design roots retain these outer class objects.
  EXPECT_EQ(vpi_get(vpiType, semaphoreObject), vpiClassObj);
  EXPECT_EQ(vpi_get(vpiType, mailboxObject), vpiClassObj);
  uint32_t success = 0;
  ASSERT_EQ(talos_rt_v1_semaphore_try_get(objects[1], 2, &success),
            TALOS_RT_OK);
  EXPECT_EQ(success, 1u);
  uint32_t message = 23;
  ASSERT_EQ(talos_rt_v1_mailbox_try_put(lane, objects[3], &message, nullptr,
                                        &success),
            TALOS_RT_OK);
  EXPECT_EQ(success, 1u);

  HeaderView header(encoded->designDatabase.data());
  SemanticDirectoryView directory(encoded->designDatabase.data() +
                                  header.getReserved());
  EXPECT_EQ(directory.getClassTypeBindingCount(), 5u);
  std::array<uint64_t, 8> bindingOffsets{};
  std::array<uint32_t, 8> targets{};
  for (size_t i = 0; i != storage.size(); ++i) {
    talos_rt_design_cursor_v1 semantic{};
    ASSERT_EQ(
        talos_rt_cached_design_semantic_root(runtime, storage[i], &semantic),
        TALOS_RT_OK);
    ASSERT_GT(semantic.offset, 0u);
    ASSERT_LE(semantic.offset, directory.getSemanticTypeCount());
    const uint64_t semanticIndex = semantic.offset - 1;
    bool found = false;
    for (uint64_t j = 0; j != directory.getSemanticClassBindingCount(); ++j) {
      uint64_t offset = directory.getSemanticClassBindingOffset() +
                        j * SemanticClassBindingLayout.size;
      SemanticClassBindingView binding(encoded->designDatabase.data() + offset);
      if (binding.getSemanticType() == semanticIndex) {
        bindingOffsets[i] = offset;
        targets[i] = binding.getTypespecIndexAndTable();
        found = true;
        break;
      }
    }
    ASSERT_TRUE(found);
  }
  EXPECT_EQ(targets[1], targets[2]);
  EXPECT_NE(targets[2], targets[3]);
  EXPECT_NE(targets[4], targets[5]);
  EXPECT_EQ(targets[6], targets[7]);
  EXPECT_NE(bindingOffsets[6], bindingOffsets[7]);
  talos_rt_design_cursor_v1 typedefCursor{};
  const char aliasName[] = "top.MailboxAlias";
  ASSERT_EQ(talos_rt_cached_design_lookup(
                runtime, reinterpret_cast<const uint8_t *>(aliasName),
                sizeof(aliasName) - 1, &typedefCursor),
            TALOS_RT_OK);
  ASSERT_TRUE(isRecordOffset(typedefCursor.offset, header.getObjectOffset(),
                             header.getObjectCount(), ObjectLayout.size));
  const uint32_t aliasPacked =
      (static_cast<uint32_t>(TableKind::Object) << 30) |
      static_cast<uint32_t>((typedefCursor.offset - header.getObjectOffset()) /
                            ObjectLayout.size);

  const uint64_t zero = 0;
  for (size_t i = 0; i != 3; ++i)
    ASSERT_EQ(talos_rt_v1_design_write(runtime, storage[i], &zero, nullptr, 64),
              TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_collect(lane), TALOS_RT_OK);
  for (vpiHandle handle : {semaphoreObject, mailboxObject, mailboxAlias}) {
    EXPECT_EQ(vpi_get(vpiType, handle), vpiUndefined);
    EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
  }
  EXPECT_EQ(vpi_get(vpiType, actualSemaphore), vpiClassTypespec);
  EXPECT_EQ(vpi_compare_objects(actualMailbox, mType), 1);
  for (vpiHandle handle : handles)
    EXPECT_EQ(vpi_release_handle(handle), 1);
  ASSERT_EQ(talos_rt_v1_gc_lane_leave(lane), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_lane_destroy(lane), TALOS_RT_OK);
  talos_rt_v1_context_destroy(runtime);

  auto original = [&] {
    return std::vector<uint8_t>(encoded->designDatabase.begin(),
                                encoded->designDatabase.end());
  };
  auto expectRejected = [&](std::vector<uint8_t> bytes) {
    put64(bytes, field::HeaderChecksum, imageChecksum(bytes));
    execution.design_database = bytes.data();
    execution.design_database_size = bytes.size();
    EXPECT_EQ(talos_rt_v1_design_validate(&execution), TALOS_RT_INVALID_DESIGN);
  };
  auto bytes = original();
  SemanticClassBindingWriter(bytes.data() + bindingOffsets[1])
      .setTypespecIndexAndTable(targets[3]);
  expectRejected(std::move(bytes));
  bytes = original();
  SemanticClassBindingWriter(bytes.data() + bindingOffsets[4])
      .setTypespecIndexAndTable(targets[5]);
  expectRejected(std::move(bytes));
  bytes = original();
  // Redirect all matching roots so alias consistency remains intact: only
  // the fact that a typedef cannot be the canonical builtin target rejects it.
  for (uint64_t i = 0; i != directory.getSemanticClassBindingCount(); ++i) {
    uint64_t offset = directory.getSemanticClassBindingOffset() +
                      i * SemanticClassBindingLayout.size;
    if (SemanticClassBindingView(bytes.data() + offset)
            .getTypespecIndexAndTable() == targets[2])
      SemanticClassBindingWriter(bytes.data() + offset)
          .setTypespecIndexAndTable(aliasPacked);
  }
  expectRejected(std::move(bytes));
  // Without any incoming canonical binding the semaphore type remains a
  // valid legacy semantic view; the image format does not encode its origin.
  bytes = original();
  const uint64_t bindingEnd = directory.getSemanticClassBindingOffset() +
                              directory.getSemanticClassBindingCount() *
                                  SemanticClassBindingLayout.size;
  auto removeBinding = [&](uint64_t offset) {
    std::memmove(bytes.data() + offset,
                 bytes.data() + offset + SemanticClassBindingLayout.size,
                 bindingEnd - offset - SemanticClassBindingLayout.size);
    SemanticDirectoryWriter(bytes.data() + header.getReserved())
        .setSemanticClassBindingCount(directory.getSemanticClassBindingCount() -
                                      1);
  };
  removeBinding(bindingOffsets[0]);
  put64(bytes, field::HeaderChecksum, imageChecksum(bytes));
  execution.design_database = bytes.data();
  execution.design_database_size = bytes.size();
  EXPECT_EQ(talos_rt_v1_design_validate(&execution), TALOS_RT_OK);
  // The remaining aliased Process source still targets the canonical Process
  // typespec, so removing that target's own binding is inconsistent.
  bytes = original();
  removeBinding(bindingOffsets[6]);
  expectRejected(std::move(bytes));
}

TEST(GeneratedDesignDatabase, BuiltinClassAliases) {
  const char *inputPath = std::getenv("TALOS_TEST_INPUT");
  ASSERT_NE(inputPath, nullptr);
  mlir::DialectRegistry registry;
  registry.insert<mlir::arith::ArithDialect, mlir::cf::ControlFlowDialect,
                  talos::schedule::ScheduleDialect,
                  talos::sim::TalosSimulationDialect>();
  mlir::MLIRContext context(registry);
  auto module = mlir::parseSourceFile<mlir::ModuleOp>(inputPath, &context);
  ASSERT_TRUE(module);
  auto design = *module->getOps<talos::sim::SimDesignOp>().begin();
  talos::SimulationBytecodeOptions options;
  options.vpi = "full";
  auto encoded = talos::encodeSimulationDesign(design, options);
  ASSERT_TRUE(mlir::succeeded(encoded));
  uint64_t checksum = 0;
  for (unsigned byte = 0; byte != 8; ++byte)
    checksum |= uint64_t{encoded->bytecode[32 + byte]} << (byte * 8);
  const talos_rt_execution_descriptor_v1 execution{
      TALOS_RT_VERSION,
      encoded->executionFlags,
      0,
      encoded->bytecode.data(),
      encoded->bytecode.size(),
      encoded->designDatabase.data(),
      encoded->designDatabase.size(),
      encoded->stateBitCount,
      checksum,
      nullptr,
      0,
      0,
      0,
      nullptr,
      0,
      nullptr,
      0};
  ASSERT_EQ(talos_rt_v1_design_validate(&execution), TALOS_RT_OK);
  HeaderView header(encoded->designDatabase.data());
  SemanticDirectoryView directory(encoded->designDatabase.data() +
                                  header.getReserved());
  EXPECT_EQ(directory.getClassTypeBindingCount(), 0u);
  EXPECT_GE(directory.getSemanticClassBindingCount(), 3u);
  talos_rt_context *runtime = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&execution, &runtime),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(runtime, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(runtime), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(runtime), TALOS_RT_OK);
  const std::array<const char *, 3> names{"sem", "process", "mailbox"};
  const std::array<PLI_INT32, 3> kinds{vpiSemaphoreClass, vpiProcessClass,
                                       vpiMailboxClass};
  for (size_t i = 0; i != names.size(); ++i) {
    std::string name = std::string("top.") + names[i];
    std::string aliasName = name + "_alias";
    vpiHandle variable = vpi_handle_by_name(name.data(), nullptr);
    vpiHandle alias = vpi_handle_by_name(aliasName.data(), nullptr);
    ASSERT_NE(variable, nullptr);
    ASSERT_NE(alias, nullptr);
    vpiHandle type = vpi_handle(vpiClassTypespec, variable);
    vpiHandle aliasType = vpi_handle(vpiClassTypespec, alias);
    ASSERT_NE(type, nullptr);
    ASSERT_NE(aliasType, nullptr);
    EXPECT_EQ(vpi_compare_objects(type, aliasType), 1);
    EXPECT_EQ(vpi_get(vpiType, type), vpiClassTypespec);
    EXPECT_EQ(vpi_get(vpiClassType, type), kinds[i]);
    EXPECT_NE(vpi_get_str(vpiName, type), nullptr);
    EXPECT_EQ(vpi_handle(vpiClassDefn, type), nullptr);
    EXPECT_EQ(vpi_chk_error(nullptr), 0);
    EXPECT_EQ(vpi_get64(vpiObjId, variable), 0);
    EXPECT_EQ(vpi_handle(vpiClassObj, variable), nullptr);
    EXPECT_EQ(vpi_chk_error(nullptr), 0);
    if (std::string_view(names[i]) == "mailbox") {
      vpiHandle iterator = vpi_iterate(vpiParameter, type);
      ASSERT_NE(iterator, nullptr);
      vpiHandle parameter = vpi_scan(iterator);
      ASSERT_NE(parameter, nullptr);
      EXPECT_EQ(vpi_scan(iterator), nullptr);
      EXPECT_EQ(vpi_get(vpiType, parameter), vpiTypeParameter);
      EXPECT_STREQ(vpi_get_str(vpiName, parameter), "T");
      EXPECT_EQ(vpi_get(vpiLocalParam, parameter), 0);
      vpiHandle owner = vpi_handle(vpiScope, parameter);
      ASSERT_NE(owner, nullptr);
      EXPECT_EQ(vpi_compare_objects(owner, type), 1);
      vpiHandle actual = vpi_handle(vpiTypespec, parameter);
      ASSERT_NE(actual, nullptr);
      vpiHandle word = talos::test::findVPIUnitMember(vpiTypedef, "Word");
      ASSERT_NE(word, nullptr);
      EXPECT_EQ(vpi_compare_objects(actual, word), 1);
      talos_rt_gc_lane_v1 *lane = nullptr;
      ASSERT_EQ(talos_rt_v1_gc_lane_create(runtime, &lane), TALOS_RT_OK);
      ASSERT_EQ(talos_rt_v1_gc_lane_enter(lane), TALOS_RT_OK);
      talos_rt_object_v1 *mailbox = nullptr;
      ASSERT_EQ(talos_rt_v1_mailbox_create_typed(
                    lane, 77, TALOS_RT_ELEMENT_BITS, TALOS_RT_ELEMENT_SIGNED, 4,
                    4, 32, nullptr, 0, 0, &mailbox),
                TALOS_RT_OK);
      talos_rt_gc_root_v1 root{};
      ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &root, &mailbox), TALOS_RT_OK);
      talos_rt_design_cursor_v1 cursor{};
      ASSERT_EQ(talos_rt_cached_design_lookup(
                    runtime, reinterpret_cast<const uint8_t *>(name.data()),
                    name.size(), &cursor),
                TALOS_RT_OK);
      uint64_t value = talos_rt_managed_word_from_object(mailbox);
      ASSERT_EQ(talos_rt_v1_design_write(runtime, cursor, &value, nullptr, 64),
                TALOS_RT_OK);
      vpiHandle object = vpi_handle(vpiClassObj, variable);
      ASSERT_NE(object, nullptr);
      vpiHandle objectIterator = vpi_iterate(vpiParameter, object);
      ASSERT_NE(objectIterator, nullptr);
      vpiHandle use = vpi_handle(vpiUse, objectIterator);
      ASSERT_NE(use, nullptr);
      EXPECT_EQ(vpi_compare_objects(use, object), 1);
      EXPECT_EQ(vpi_release_handle(use), 1);
      vpiHandle objectParameter = vpi_scan(objectIterator);
      ASSERT_NE(objectParameter, nullptr);
      EXPECT_EQ(vpi_scan(objectIterator), nullptr);
      EXPECT_EQ(vpi_compare_objects(objectParameter, parameter), 1);
      value = 0;
      ASSERT_EQ(talos_rt_v1_design_write(runtime, cursor, &value, nullptr, 64),
                TALOS_RT_OK);
      ASSERT_EQ(talos_rt_v1_gc_root_pop(lane, &root), TALOS_RT_OK);
      ASSERT_EQ(talos_rt_v1_gc_collect(lane), TALOS_RT_OK);
      EXPECT_EQ(vpi_get(vpiType, object), vpiUndefined);
      EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
      EXPECT_EQ(vpi_get(vpiType, objectParameter), vpiTypeParameter);
      EXPECT_STREQ(vpi_get_str(vpiName, objectParameter), "T");
      EXPECT_EQ(vpi_release_handle(objectParameter), 1);
      ASSERT_EQ(talos_rt_v1_gc_lane_leave(lane), TALOS_RT_OK);
      ASSERT_EQ(talos_rt_v1_gc_lane_destroy(lane), TALOS_RT_OK);
      for (vpiHandle handle : {word, actual, owner, parameter})
        EXPECT_EQ(vpi_release_handle(handle), 1);
    }
    for (vpiHandle handle : {type, aliasType, variable, alias})
      EXPECT_EQ(vpi_release_handle(handle), 1);
  }
  talos_rt_v1_context_destroy(runtime);
}

TEST(GeneratedDesignDatabase, SourceTypeParameters) {
  const char *inputPath = std::getenv("TALOS_TEST_INPUT");
  ASSERT_NE(inputPath, nullptr);
  mlir::DialectRegistry registry;
  registry.insert<mlir::arith::ArithDialect, mlir::cf::ControlFlowDialect,
                  talos::schedule::ScheduleDialect,
                  talos::sim::TalosSimulationDialect>();
  mlir::MLIRContext context(registry);
  auto module = mlir::parseSourceFile<mlir::ModuleOp>(inputPath, &context);
  ASSERT_TRUE(module);
  auto design = *module->getOps<talos::sim::SimDesignOp>().begin();
  talos::SimulationBytecodeOptions options;
  options.vpi = "read";
  auto encoded = talos::encodeSimulationDesign(design, options);
  ASSERT_TRUE(mlir::succeeded(encoded));
  uint64_t bytecodeChecksum = 0;
  for (unsigned byte = 0; byte != 8; ++byte)
    bytecodeChecksum |= uint64_t{encoded->bytecode[32 + byte]} << (byte * 8);
  talos_rt_execution_descriptor_v1 execution{TALOS_RT_VERSION,
                                             encoded->executionFlags,
                                             0,
                                             encoded->bytecode.data(),
                                             encoded->bytecode.size(),
                                             encoded->designDatabase.data(),
                                             encoded->designDatabase.size(),
                                             encoded->stateBitCount,
                                             bytecodeChecksum,
                                             nullptr,
                                             0,
                                             0,
                                             0,
                                             nullptr,
                                             0,
                                             nullptr,
                                             0};
  ASSERT_EQ(talos_rt_v1_design_validate(&execution), TALOS_RT_OK);
  talos_rt_context *runtime = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&execution, &runtime),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(runtime, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(runtime), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(runtime), TALOS_RT_OK);
  vpiHandle definition = talos::test::findVPIUnitMember(vpiClassDefn, "G");
  ASSERT_NE(definition, nullptr);
  EXPECT_EQ(vpi_iterate(vpiClassTypespec, definition), nullptr);
  vpiHandle iterator = vpi_iterate(vpiParameter, definition);
  ASSERT_NE(iterator, nullptr);
  std::array<vpiHandle, 4> parameters{};
  for (size_t index = 0; index != parameters.size(); ++index) {
    parameters[index] = vpi_scan(iterator);
    ASSERT_NE(parameters[index], nullptr);
    EXPECT_EQ(vpi_get(vpiType, parameters[index]), vpiTypeParameter);
    EXPECT_STREQ(vpi_get_str(vpiName, parameters[index]),
                 (std::array<const char *, 4>{"T", "U", "V", "W"})[index]);
    EXPECT_EQ(vpi_get(vpiLocalParam, parameters[index]), index == 3);
    vpiHandle owner = vpi_handle(vpiScope, parameters[index]);
    ASSERT_NE(owner, nullptr);
    EXPECT_EQ(vpi_compare_objects(owner, definition), 1);
    EXPECT_EQ(vpi_free_object(owner), 1);
    // An unresolved declaration is the typespec referenced by its users;
    // there is no effective specialization type behind it.
    EXPECT_EQ(vpi_handle(vpiTypespec, parameters[index]), nullptr);
  }
  EXPECT_EQ(vpi_scan(iterator), nullptr);
  vpiHandle concrete = vpi_handle(vpiExpr, parameters[0]);
  ASSERT_NE(concrete, nullptr);
  EXPECT_EQ(vpi_get(vpiType, concrete), vpiIntTypespec);
  EXPECT_EQ(vpi_get_str(vpiName, concrete), nullptr);
  vpiHandle reference = vpi_handle(vpiExpr, parameters[1]);
  ASSERT_NE(reference, nullptr);
  EXPECT_EQ(vpi_get(vpiType, reference), vpiTypeParameter);
  EXPECT_EQ(vpi_compare_objects(reference, parameters[0]), 1);
  EXPECT_EQ(vpi_handle(vpiExpr, parameters[2]), nullptr);
  EXPECT_EQ(vpi_chk_error(nullptr), 0);
  EXPECT_EQ(vpi_handle(vpiExpr, parameters[3]), nullptr);
  s_vpi_error_info error{};
  EXPECT_EQ(vpi_chk_error(&error), vpiNotice);
  ASSERT_NE(error.message, nullptr);
  EXPECT_NE(std::string_view(error.message).find("original parameter default"),
            std::string_view::npos);
  for (auto handle : parameters)
    EXPECT_EQ(vpi_free_object(handle), 1);
  EXPECT_EQ(vpi_free_object(concrete), 1);
  EXPECT_EQ(vpi_free_object(reference), 1);
  EXPECT_EQ(vpi_free_object(definition), 1);
  talos_rt_v1_context_destroy(runtime);

  HeaderView header(encoded->designDatabase.data());
  SemanticDirectoryView directory(encoded->designDatabase.data() +
                                  header.getReserved());
  uint64_t parameterRow = 0;
  uint32_t parameterIndex = UINT32_MAX;
  uint32_t packageEndpoint = UINT32_MAX;
  for (uint32_t index = 0; index != directory.getStaticObjectCount(); ++index) {
    uint64_t row = directory.getStaticObjectOffset() +
                   uint64_t{index} * StaticObjectLayout.size;
    StaticObjectView object(encoded->designDatabase.data() + row);
    std::string name;
    ASSERT_TRUE(relativeStringAt(
        encoded->designDatabase.data(), header.getStringOffset(),
        header.getStringSize(), object.getName(), name));
    if (name == "$unit::G::T") {
      parameterRow = row;
      parameterIndex = index;
    }
    if (object.getVPIKind() == vpiPackage)
      packageEndpoint =
          (static_cast<uint32_t>(TableKind::StaticObject) << 30) | index;
  }
  ASSERT_NE(parameterRow, 0u);
  ASSERT_NE(parameterIndex, UINT32_MAX);
  ASSERT_NE(packageEndpoint, UINT32_MAX);
  auto original = [&] {
    return std::vector<uint8_t>(encoded->designDatabase.begin(),
                                encoded->designDatabase.end());
  };
  auto expectRejected = [&](std::vector<uint8_t> image) {
    put64(image, field::HeaderChecksum, imageChecksum(image));
    execution.design_database = image.data();
    execution.design_database_size = image.size();
    EXPECT_EQ(talos_rt_v1_design_validate(&execution), TALOS_RT_INVALID_DESIGN);
  };
  // Rootless typespecs require the exact unresolved declaration proof.
  auto image = original();
  StaticObjectWriter(image.data() + parameterRow).setFlags(0);
  expectRejected(std::move(image));
  // A present unsupported default cannot coexist with the existing Expr edge.
  image = original();
  StaticObjectWriter(image.data() + parameterRow)
      .setFlags(TALOS_RT_DESIGN_CAP_UNRESOLVED_TYPE_PARAMETER |
                TALOS_RT_DESIGN_CAP_UNAVAILABLE_PARAMETER_DEFAULT);
  expectRejected(std::move(image));
  // The same capability bits are not legal on an arbitrary source object.
  image = original();
  const uint32_t packageIndex = unpackTableIndex(packageEndpoint);
  StaticObjectWriter(image.data() + directory.getStaticObjectOffset() +
                     uint64_t{packageIndex} * StaticObjectLayout.size)
      .setFlags(TALOS_RT_DESIGN_CAP_UNRESOLVED_TYPE_PARAMETER);
  expectRejected(std::move(image));
  // A parameter's ordinary legal Scope edge must specifically identify its
  // lexical ClassDefn when the effective type is unresolved.
  bool mutatedScope = false;
  image = original();
  for (uint64_t index = 0; index != header.getRelationCount(); ++index) {
    uint64_t row = header.getRelationOffset() + index * RelationLayout.size;
    RelationView relation(image.data() + row);
    if (unpackRelationSourceTable(relation.getSourceKindAndTable()) ==
            TableKind::StaticObject &&
        relation.getSourceIndex() == parameterIndex &&
        relation.getSelector() == vpiScope) {
      RelationWriter(image.data() + row)
          .setTargetIndexAndTable(packageEndpoint);
      mutatedScope = true;
      break;
    }
  }
  ASSERT_TRUE(mutatedScope);
  expectRejected(std::move(image));
}
