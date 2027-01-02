//===- GeneratedVPIAttributesTest.cpp - Authored VPI attributes -----------===//

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlow.h"
#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/DialectRegistry.h"
#include "mlir/Parser/Parser.h"
#include "talos/Conversion/SimulationToBytecode.h"
#include "talos/Dialect/Schedule/ScheduleDialect.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Reflection/DesignReflection.h"
#include "talos/Runtime/Runtime.h"
#include "talos/Runtime/StableHash.h"
#include "gtest/gtest.h"

#include "sv_vpi_user.h"
#include <cstdlib>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <vector>

TEST(GeneratedDesignDatabase, Attributes) {
  using namespace talos::reflection;
  auto input = std::getenv("TALOS_TEST_INPUT");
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
  auto design = *module->getOps<talos::sim::SimDesignOp>().begin();
  talos::SimulationBytecodeOptions options;
  options.vpi = "full";
  auto encoded = talos::encodeSimulationDesign(design, options);
  ASSERT_TRUE(mlir::succeeded(encoded));
  talos_rt_execution_descriptor_v1 execution{};
  execution.version = TALOS_RT_VERSION;
  execution.flags = encoded->executionFlags;
  execution.bytecode = encoded->bytecode.data();
  execution.bytecode_size = encoded->bytecode.size();
  execution.design_database = encoded->designDatabase.data();
  execution.design_database_size = encoded->designDatabase.size();
  execution.state_bit_count = encoded->stateBitCount;
  for (unsigned byte = 0; byte != 8; ++byte)
    execution.checksum |= uint64_t{encoded->bytecode[32 + byte]} << (byte * 8);
  ASSERT_EQ(talos_rt_v1_design_validate(&execution), TALOS_RT_OK);

  const auto &image = encoded->designDatabase;
  HeaderView header(image.data());
  SemanticDirectoryView directory(image.data() + header.getReserved());
  unsigned attributeCount = 0;
  std::set<uint32_t> attributeSources;
  for (uint64_t i = 0; i != directory.getStaticObjectCount(); ++i) {
    StaticObjectView record(image.data() + directory.getStaticObjectOffset() +
                            i * StaticObjectLayout.size);
    if (record.getVPIKind() == vpiAttribute) {
      ++attributeCount;
      uint32_t source = 0;
      ASSERT_TRUE(tryPackTableIndex(TableKind::StaticObject, i, source));
      attributeSources.insert(source);
    }
  }
  EXPECT_GE(attributeCount, 14u);
  for (uint64_t i = 0; i != directory.getFixedPropertyCount(); ++i) {
    FixedPropertyView property(image.data() +
                               directory.getFixedPropertyOffset() +
                               i * FixedPropertyLayout.size);
    EXPECT_EQ(attributeSources.count(property.getSourceIndexAndTable()), 0u);
  }
  std::set<uint32_t> frozenValues;
  unsigned frozenBindings = 0;
  for (uint64_t i = 0; i != directory.getFrozenValueBindingCount(); ++i) {
    FrozenValueBindingView binding(image.data() +
                                   directory.getFrozenValueBindingOffset() +
                                   i * FrozenValueBindingLayout.size);
    if (attributeSources.count(binding.getSourceIndexAndTable())) {
      ++frozenBindings;
      frozenValues.insert(binding.getValue());
    }
  }
  EXPECT_EQ(frozenBindings, attributeCount);
  EXPECT_LT(frozenValues.size(), attributeCount);
  uint64_t firstParent = 0, mismatchedParent = 0;
  uint32_t firstTarget = UINT32_MAX;
  for (uint64_t i = 0; i != header.getRelationCount(); ++i) {
    uint64_t offset = header.getRelationOffset() + i * RelationLayout.size;
    RelationView relation(image.data() + offset);
    if (relation.getSelector() != vpiParent ||
        unpackRelationSourceKind(relation.getSourceKindAndTable()) !=
            vpiAttribute)
      continue;
    if (!firstParent) {
      firstParent = offset;
      firstTarget = relation.getTargetIndexAndTable();
    } else if (relation.getTargetIndexAndTable() != firstTarget)
      mismatchedParent = offset;
  }
  ASSERT_NE(firstParent, 0u);
  ASSERT_NE(mismatchedParent, 0u);
  auto rejects = [&](auto mutate) {
    auto corrupt = image;
    mutate(corrupt.data());
    HeaderWriter(corrupt.data())
        .setChecksum(talos_stable_image_checksum(corrupt.data(), corrupt.size(),
                                                 field::HeaderChecksum));
    auto invalid = execution;
    invalid.design_database = corrupt.data();
    EXPECT_EQ(talos_rt_v1_design_validate(&invalid), TALOS_RT_INVALID_DESIGN);
  };
  rejects([&](uint8_t *data) {
    RelationWriter(data + mismatchedParent).setTargetIndexAndTable(firstTarget);
  });
  ASSERT_NE(header.getProfile() & expressionAttributeProfile, 0u);
  ExpressionAttributeDirectoryView expressionAttributes(
      image.data() + header.getReserved() + SemanticDirectoryLayout.size);
  ASSERT_EQ(expressionAttributes.getCount(), 7u);
  std::vector<uint32_t> roots;
  uint64_t matchAttributeOffset = 0;
  for (uint64_t i = 0; i != expressionAttributes.getCount(); ++i) {
    ExpressionAttributeView entry(image.data() +
                                  expressionAttributes.getOffset() +
                                  i * ExpressionAttributeLayout.size);
    StaticObjectView attribute(image.data() +
                               directory.getStaticObjectOffset() +
                               entry.getObject() * StaticObjectLayout.size);
    std::string_view name(reinterpret_cast<const char *>(
        image.data() + header.getStringOffset() + attribute.getName()));
    if (name == "operator_mark")
      roots.push_back(entry.getRoot());
    if (name == "match_mark")
      matchAttributeOffset =
          expressionAttributes.getOffset() + i * ExpressionAttributeLayout.size;
  }
  ASSERT_EQ(roots.size(), 2u);
  EXPECT_NE(roots[0], roots[1]);
  auto recipe = [&](uint32_t root) {
    return ExpressionRootBindingView(
               image.data() + directory.getExpressionRootBindingOffset() +
               root * ExpressionRootBindingLayout.size)
        .getTemplateIndex();
  };
  EXPECT_EQ(recipe(roots[0]), recipe(roots[1]));
  ASSERT_NE(matchAttributeOffset, 0u);
  ExpressionAttributeView matchAttribute(image.data() + matchAttributeOffset);
  ExpressionTemplateView matchTemplate(
      image.data() + directory.getExpressionTemplateOffset() +
      recipe(matchAttribute.getRoot()) * ExpressionTemplateLayout.size);
  ExpressionNodeView projection(
      image.data() + directory.getExpressionNodeOffset() +
      (matchTemplate.getFirstNode() + matchAttribute.getNode()) *
          ExpressionNodeLayout.size);
  ExpressionOperandView privateSubject(
      image.data() + directory.getExpressionOperandOffset() +
      (matchTemplate.getFirstOperand() + projection.getFirstOperand()) *
          ExpressionOperandLayout.size);
  ASSERT_LT(privateSubject.getTarget(), matchTemplate.getNodeCount());
  rejects([&](uint8_t *data) {
    ExpressionAttributeWriter(data + matchAttributeOffset)
        .setNode(privateSubject.getTarget());
  });
  rejects([&](uint8_t *data) {
    ExpressionAttributeWriter(data + expressionAttributes.getOffset())
        .setRoot(UINT32_MAX);
  });
  rejects([&](uint8_t *data) {
    ExpressionAttributeWriter(data + expressionAttributes.getOffset())
        .setNode(UINT32_MAX);
  });
  rejects([&](uint8_t *data) {
    detail::writeU32LE(data + expressionAttributes.getReverseOffset(),
                       UINT32_MAX);
  });

  talos_rt_context *raw = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&execution, &raw),
            TALOS_RT_OK);
  std::unique_ptr<talos_rt_context, decltype(&talos_rt_v1_context_destroy)>
      runtime(raw, talos_rt_v1_context_destroy);
  ASSERT_EQ(talos_rt_v1_vpi_startup(raw, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(raw), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(raw), TALOS_RT_OK);
  std::vector<vpiHandle> retained;
  auto keep = [&](vpiHandle handle) {
    if (handle)
      retained.push_back(handle);
    return handle;
  };
  auto named = [&](const char *name) {
    return keep(vpi_handle_by_name(const_cast<char *>(name), nullptr));
  };
  using Attributes = std::map<std::pair<std::string, bool>, vpiHandle>;
  auto attributes = [&](vpiHandle owner) {
    Attributes result;
    EXPECT_NE(owner, nullptr);
    if (!owner)
      return result;
    auto iterator = vpi_iterate(vpiAttribute, owner);
    if (!iterator)
      return result;
    while (auto attribute = keep(vpi_scan(iterator))) {
      EXPECT_EQ(vpi_get(vpiType, attribute), vpiAttribute);
      auto parent = keep(vpi_handle(vpiParent, attribute));
      EXPECT_NE(parent, nullptr);
      if (parent)
        EXPECT_EQ(vpi_compare_objects(parent, owner), 1);
      const char *name = vpi_get_str(vpiName, attribute);
      EXPECT_NE(name, nullptr);
      if (!name)
        continue;
      std::string stableName(name);
      bool fromDefinition = vpi_get(vpiDefAttribute, attribute) == 1;
      const char *file = vpi_get_str(vpiDefFile, attribute);
      EXPECT_NE(file, nullptr);
      if (file)
        EXPECT_NE(std::string(file).find("vpi-attributes.sv"),
                  std::string::npos);
      EXPECT_GT(vpi_get(vpiDefLineNo, attribute), 0);
      EXPECT_TRUE(
          result.emplace(std::pair(stableName, fromDefinition), attribute)
              .second);
    }
    return result;
  };
  auto value = [](vpiHandle attribute, int format) {
    s_vpi_value result{};
    result.format = format;
    vpi_get_value(attribute, &result);
    EXPECT_EQ(vpi_chk_error(nullptr), 0);
    return result;
  };
  auto expectInteger = [&](const Attributes &map, const char *name,
                           bool onDefinition, int expected) {
    auto it = map.find({name, onDefinition});
    ASSERT_NE(it, map.end());
    EXPECT_EQ(value(it->second, vpiIntVal).value.integer, expected);
  };

  auto moduleHandle = named("top.instance_name");
  ASSERT_NE(moduleHandle, nullptr);
  auto moduleAttributes = attributes(moduleHandle);
  expectInteger(moduleAttributes, "common", false, 22);
  expectInteger(moduleAttributes, "common", true, 11);
  for (auto [name, expected] :
       {std::pair("real_mark", 2.5), std::pair("short_mark", 0.75)}) {
    auto position = moduleAttributes.find({name, true});
    ASSERT_NE(position, moduleAttributes.end());
    auto actual = value(position->second, vpiObjTypeVal);
    EXPECT_EQ(actual.format, vpiRealVal);
    EXPECT_DOUBLE_EQ(actual.value.real, expected);
  }
  for (auto [name, expected] :
       {std::pair("text_mark", "hello"), std::pair("empty_mark", "")}) {
    auto position = moduleAttributes.find({name, true});
    ASSERT_NE(position, moduleAttributes.end());
    auto actual = value(position->second, vpiObjTypeVal);
    EXPECT_EQ(actual.format, vpiStringVal);
    EXPECT_STREQ(actual.value.str, expected);
  }

  auto signalAttributes = attributes(named("top.go"));
  auto flag = signalAttributes.find({"flag", false});
  ASSERT_NE(flag, signalAttributes.end());
  auto defaultValue = value(flag->second, vpiObjTypeVal);
  EXPECT_EQ(defaultValue.format, vpiScalarVal);
  EXPECT_EQ(defaultValue.value.scalar, vpi1);
  s_vpi_value replacement{};
  replacement.format = vpiIntVal;
  replacement.value.integer = 0;
  vpi_put_value(flag->second, &replacement, nullptr, vpiNoDelay);
  EXPECT_NE(vpi_chk_error(nullptr), 0);
  EXPECT_EQ(value(flag->second, vpiIntVal).value.integer, 1);
  auto wide = signalAttributes.find({"wide", false});
  ASSERT_NE(wide, signalAttributes.end());
  auto words = value(wide->second, vpiVectorVal).value.vector;
  ASSERT_NE(words, nullptr);
  EXPECT_EQ(words[0].aval, 1u);
  EXPECT_EQ(words[1].aval, 0u);
  EXPECT_EQ(words[2].aval, 1u);
  auto quad = signalAttributes.find({"quad", false});
  ASSERT_NE(quad, signalAttributes.end());
  words = value(quad->second, vpiVectorVal).value.vector;
  ASSERT_NE(words, nullptr);
  EXPECT_EQ(words[0].aval, 13u);
  EXPECT_EQ(words[0].bval, 4u);
  expectInteger(signalAttributes, "dotted.name", false, 8);
  EXPECT_EQ(vpi_handle_by_name(const_cast<char *>("top.go.flag"), nullptr),
            nullptr);
  expectInteger(attributes(named("top.another")), "last", false, 2);
  expectInteger(attributes(named("top.instance_name.other")), "net_mark", false,
                3);

  auto ports = vpi_iterate(vpiPort, moduleHandle);
  ASSERT_NE(ports, nullptr);
  auto port = keep(vpi_scan(ports));
  ASSERT_NE(port, nullptr);
  EXPECT_EQ(vpi_scan(ports), nullptr);
  auto portAttributes = attributes(port);
  expectInteger(portAttributes, "port_decl", true, 13);
  expectInteger(portAttributes, "port_conn", false, 17);

  auto processes = vpi_iterate(vpiProcess, named("top"));
  ASSERT_NE(processes, nullptr);
  auto process = keep(vpi_scan(processes));
  ASSERT_NE(process, nullptr);
  EXPECT_EQ(vpi_scan(processes), nullptr);
  expectInteger(attributes(process), "on_process", false, 5);
  auto body = keep(vpi_handle(vpiStmt, process));
  ASSERT_NE(body, nullptr);
  auto assignments = vpi_iterate(vpiStmt, body);
  ASSERT_NE(assignments, nullptr);
  unsigned markedAssignments = 0;
  while (auto assignment = keep(vpi_scan(assignments))) {
    auto marks = attributes(assignment);
    if (marks.empty())
      continue;
    EXPECT_EQ(vpi_get(vpiType, assignment), vpiAssignment);
    expectInteger(marks, "on_assignment", false, 4);
    ++markedAssignments;
  }
  EXPECT_EQ(markedAssignments, 1u);

  std::vector<vpiHandle> operatorMarks;
  for (const char *name : {"top.instance_name", "top.copy_name"}) {
    auto leaf = named(name);
    ASSERT_NE(leaf, nullptr);
    auto leafProcesses = vpi_iterate(vpiProcess, leaf);
    ASSERT_NE(leafProcesses, nullptr);
    auto initial = keep(vpi_scan(leafProcesses));
    ASSERT_NE(initial, nullptr);
    EXPECT_EQ(vpi_get(vpiType, initial), vpiInitial);
    EXPECT_EQ(vpi_scan(leafProcesses), nullptr);
    auto assignment = keep(vpi_handle(vpiStmt, initial));
    ASSERT_NE(assignment, nullptr);
    auto operation = keep(vpi_handle(vpiRhs, assignment));
    ASSERT_NE(operation, nullptr);
    EXPECT_EQ(vpi_get(vpiOpType, operation), vpiAddOp);
    auto outerAttributes = attributes(operation);
    expectInteger(outerAttributes, "operator_mark", false, 23);
    expectInteger(outerAttributes, "operator_flag", false, 1);
    ASSERT_NE(outerAttributes.find({"operator_mark", false}),
              outerAttributes.end());
    operatorMarks.push_back(outerAttributes.at({"operator_mark", false}));
    auto operands = vpi_iterate(vpiOperand, operation);
    ASSERT_NE(operands, nullptr);
    auto input = keep(vpi_scan(operands));
    auto inner = keep(vpi_scan(operands));
    ASSERT_NE(input, nullptr);
    ASSERT_NE(inner, nullptr);
    EXPECT_EQ(vpi_scan(operands), nullptr);
    EXPECT_EQ(vpi_get(vpiOpType, inner), vpiBitXorOp);
    expectInteger(attributes(inner), "inner_mark", false, 31);
  }
  EXPECT_EQ(vpi_compare_objects(operatorMarks[0], operatorMarks[1]), 0);

  auto sequence = named("top.tagged_match");
  ASSERT_NE(sequence, nullptr);
  auto subject = keep(vpi_handle(vpiExpr, sequence));
  ASSERT_NE(subject, nullptr);
  auto matchAttributes = attributes(subject);
  expectInteger(matchAttributes, "match_mark", false, 19);
  ASSERT_NE(matchAttributes.find({"match_mark", false}), matchAttributes.end());
  auto projectedParent =
      keep(vpi_handle(vpiParent, matchAttributes.at({"match_mark", false})));
  ASSERT_NE(projectedParent, nullptr);
  auto matchItems = vpi_iterate(vpiMatchItem, projectedParent);
  ASSERT_NE(matchItems, nullptr);
  auto action = keep(vpi_scan(matchItems));
  ASSERT_NE(action, nullptr);
  EXPECT_EQ(vpi_get(vpiType, action), vpiAssignment);
  EXPECT_EQ(vpi_scan(matchItems), nullptr);
  auto variableSequence = named("top.tagged_variable");
  ASSERT_NE(variableSequence, nullptr);
  auto projectedVariable = keep(vpi_handle(vpiExpr, variableSequence));
  ASSERT_NE(projectedVariable, nullptr);
  expectInteger(attributes(projectedVariable), "flag", false, 1);

  for (auto handle : retained)
    EXPECT_EQ(vpi_release_handle(handle), 1);
  EXPECT_EQ(talos_rt_v1_vpi_end_simulation(raw), TALOS_RT_OK);
}
