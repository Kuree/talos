//===- GeneratedVPIEventConditionsTest.cpp - Event ownership -------------===//
#include "../lib/RuntimeInternal.h"
#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlow.h"
#include "mlir/IR/BuiltinOps.h"
#include "mlir/Parser/Parser.h"
#include "talos/Analysis/NativeStateLayoutAnalysis.h"
#include "talos/Conversion/SimulationToBytecode.h"
#include "talos/Dialect/Schedule/ScheduleDialect.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Dialect/Simulation/SimulationVPI.h"
#include "talos/Reflection/DesignReflection.h"
#include "talos/Reflection/VPITimingCheck.h"
#include "talos/Runtime/StableHash.h"

// After the MLIR headers: vpi_user.h defines macros such as vpiType.
#include "sv_vpi_user.h"
#include "vpi_user.h"
#include "gtest/gtest.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

static void checkEventConditions(unsigned expectedDirect) {
  using namespace talos;
  const char *input = std::getenv("TALOS_TEST_INPUT");
  ASSERT_NE(input, nullptr);
  mlir::DialectRegistry registry;
  registry.insert<mlir::arith::ArithDialect, mlir::cf::ControlFlowDialect,
                  schedule::ScheduleDialect, sim::TalosSimulationDialect>();
  mlir::MLIRContext context(registry);
  auto module = mlir::parseSourceFile<mlir::ModuleOp>(input, &context);
  ASSERT_TRUE(module);
  auto design = *module->getOps<sim::SimDesignOp>().begin();
  SimulationBytecodeOptions options;
  options.vpi = "read";
  auto encoded = encodeSimulationDesign(design, options);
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
  talos_rt_context *raw = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&execution, &raw),
            TALOS_RT_OK);
  std::unique_ptr<talos_rt_context, decltype(&talos_rt_v1_context_destroy)>
      runtime(raw, talos_rt_v1_context_destroy);
  ASSERT_EQ(talos_rt_v1_vpi_startup(raw, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(raw), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(raw), TALOS_RT_OK);
  std::vector<vpiHandle> handles;
  auto keep = [&](vpiHandle handle) {
    if (handle)
      handles.push_back(handle);
    return handle;
  };
  auto top = keep(vpi_handle_by_name(const_cast<char *>("top"), nullptr));
  auto clk = keep(vpi_handle_by_name(const_cast<char *>("top.clk"), nullptr));
  ASSERT_NE(top, nullptr);
  ASSERT_NE(clk, nullptr);
  auto processes = vpi_iterate(vpiProcess, top);
  ASSERT_NE(processes, nullptr);
  auto reset =
      keep(vpi_handle_by_name(const_cast<char *>("top.reset"), nullptr));
  auto enable =
      keep(vpi_handle_by_name(const_cast<char *>("top.enable"), nullptr));
  ASSERT_NE(reset, nullptr);
  ASSERT_NE(enable, nullptr);
  auto checkEdge = [&](vpiHandle expression, int operation,
                       vpiHandle declaration) {
    ASSERT_NE(expression, nullptr);
    EXPECT_EQ(vpi_get(vpiType, expression), vpiOperation);
    EXPECT_EQ(vpi_get(vpiOpType, expression), operation);
    auto operands = vpi_iterate(vpiOperand, expression);
    ASSERT_NE(operands, nullptr);
    auto operand = keep(vpi_scan(operands));
    ASSERT_NE(operand, nullptr);
    EXPECT_EQ(vpi_compare_objects(operand, declaration), 1);
    EXPECT_EQ(vpi_scan(operands), nullptr);
  };
  std::vector<vpiHandle> controls;
  unsigned processCount = 0, directCount = 0, posedgeCount = 0;
  unsigned assignmentCount = 0, repeatedCount = 0;
  vpiHandle listControl = nullptr, iffControl = nullptr;
  // Process iteration has no source-order guarantee.
  while (auto process = keep(vpi_scan(processes))) {
    ++processCount;
    EXPECT_EQ(vpi_get(vpiType, process), vpiInitial);
    auto statement = keep(vpi_handle(vpiStmt, process));
    ASSERT_NE(statement, nullptr);
    int statementKind = vpi_get(vpiType, statement);
    auto control = statement;
    if (statementKind == vpiAssignment || statementKind == vpiRepeatControl)
      control = keep(vpi_handle(vpiEventControl, statement));
    ASSERT_NE(control, nullptr);
    EXPECT_EQ(vpi_get(vpiType, control), vpiEventControl);
    if (statementKind == vpiAssignment)
      ++assignmentCount;
    else if (statementKind == vpiRepeatControl) {
      ++repeatedCount;
      auto count = keep(vpi_handle(vpiExpr, statement));
      ASSERT_NE(count, nullptr);
      EXPECT_EQ(vpi_get(vpiType, count),
                expectedDirect == 3 ? vpiConstant : vpiOperation);
      if (expectedDirect != 3)
        EXPECT_EQ(vpi_get(vpiOpType, count), vpiAddOp);
      EXPECT_EQ(vpi_compare_objects(count, control), 0);
      s_vpi_value value{};
      value.format = vpiIntVal;
      vpi_get_value(count, &value);
      EXPECT_EQ(vpi_chk_error(nullptr), 0);
      EXPECT_EQ(value.value.integer, 2);
    } else
      EXPECT_EQ(statementKind, vpiEventControl);
    for (auto previous : controls)
      EXPECT_EQ(vpi_compare_objects(control, previous), 0);
    controls.push_back(control);
    auto condition = keep(vpi_handle(vpiCondition, control));
    ASSERT_NE(condition, nullptr);
    if (vpi_compare_objects(condition, clk))
      ++directCount;
    else {
      EXPECT_EQ(vpi_get(vpiType, condition), vpiOperation);
      int operation = vpi_get(vpiOpType, condition);
      if (operation == vpiPosedgeOp) {
        ++posedgeCount;
        checkEdge(condition, vpiPosedgeOp, clk);
      } else if (operation == vpiEventOrOp) {
        ASSERT_EQ(listControl, nullptr);
        listControl = control;
        auto operands = vpi_iterate(vpiOperand, condition);
        ASSERT_NE(operands, nullptr);
        std::vector<vpiHandle> edges;
        for (unsigned i = 0; i != 3; ++i) {
          auto edge = keep(vpi_scan(operands));
          ASSERT_NE(edge, nullptr);
          checkEdge(edge, i == 1 ? vpiNegedgeOp : vpiPosedgeOp,
                    i == 1 ? reset : clk);
          for (auto previous : edges)
            EXPECT_EQ(vpi_compare_objects(previous, edge), 0);
          edges.push_back(edge);
        }
        EXPECT_EQ(vpi_scan(operands), nullptr);
        EXPECT_STREQ(vpi_get_str(vpiDecompile, condition),
                     "posedge clk or negedge reset or posedge clk");
      } else {
        EXPECT_EQ(operation, vpiIffOp);
        ASSERT_EQ(iffControl, nullptr);
        iffControl = control;
        auto operands = vpi_iterate(vpiOperand, condition);
        ASSERT_NE(operands, nullptr);
        auto event = keep(vpi_scan(operands));
        ASSERT_NE(event, nullptr);
        if (expectedDirect == 3)
          EXPECT_EQ(vpi_compare_objects(event, clk), 1);
        else
          checkEdge(event, vpiPosedgeOp, clk);
        auto guard = keep(vpi_scan(operands));
        ASSERT_NE(guard, nullptr);
        EXPECT_EQ(vpi_compare_objects(guard, enable), 1);
        EXPECT_EQ(vpi_scan(operands), nullptr);
      }
    }
    auto owner = keep(vpi_handle(vpiScope, control));
    ASSERT_NE(owner, nullptr);
    EXPECT_EQ(vpi_compare_objects(owner, top), 1);
    auto body = keep(vpi_handle(vpiStmt, control));
    if (statementKind == vpiAssignment) {
      // IEEE 37.65 detail1: intra-assignment event control has no statement.
      EXPECT_EQ(body, nullptr);
    } else {
      ASSERT_NE(body, nullptr);
      EXPECT_EQ(vpi_get(vpiType, body), vpiNullStmt);
    }
  }
  EXPECT_EQ(processCount, 6u);
  EXPECT_EQ(directCount, expectedDirect);
  EXPECT_EQ(posedgeCount, 4u - expectedDirect);
  EXPECT_EQ(assignmentCount, 1u);
  EXPECT_EQ(repeatedCount, 1u);
  ASSERT_NE(listControl, nullptr);
  ASSERT_NE(iffControl, nullptr);
  for (auto [declaration, expected] :
       {std::pair{reset, listControl}, std::pair{enable, iffControl}}) {
    auto uses = vpi_iterate(vpiUse, declaration);
    ASSERT_NE(uses, nullptr);
    auto use = keep(vpi_scan(uses));
    ASSERT_NE(use, nullptr);
    EXPECT_EQ(vpi_compare_objects(use, expected), 1);
    EXPECT_EQ(vpi_scan(uses), nullptr);
  }
  auto uses = vpi_iterate(vpiUse, clk);
  ASSERT_NE(uses, nullptr);
  std::vector<bool> seen(controls.size());
  unsigned count = 0;
  while (auto use = keep(vpi_scan(uses))) {
    EXPECT_EQ(vpi_get(vpiType, use), vpiEventControl);
    unsigned match = controls.size();
    for (unsigned i = 0; i != controls.size(); ++i)
      if (vpi_compare_objects(use, controls[i]))
        match = i;
    ASSERT_LT(match, controls.size());
    EXPECT_FALSE(seen[match]);
    seen[match] = true;
    ++count;
  }
  EXPECT_EQ(count, 6u);
  for (auto handle : handles)
    EXPECT_EQ(vpi_free_object(handle), 1);
  EXPECT_EQ(talos_rt_v1_vpi_end_simulation(raw), TALOS_RT_OK);
}

TEST(GeneratedDesignDatabase, DirectEventConditions) {
  checkEventConditions(3);
}

TEST(GeneratedDesignDatabase, CompoundEventConditions) {
  checkEventConditions(1);
}

// The --vpi=full delay cells the generated main would bind: the state bit
// offset of each cell and the owner records (see
// talos_rt_v1_vpi_bind_delay_cells), with the compiled delays the state image
// starts the cells at.
struct DelayCellFixture {
  // A gate by its full name, or a timing check by its module's full name and
  // its vpiTchkType.
  using Object = std::pair<std::string, int>;

  std::vector<uint64_t> cellBits;
  std::vector<uint64_t> initial;
  std::vector<uint64_t> owners;
  // The object of each owner record, in record order.
  std::vector<Object> objects;
  // The sites of the gates without a delay specification and the bytecode
  // functions that drive them (see talos_rt_v1_vpi_bind_gate_sites).
  std::vector<uint64_t> gateSites;
  std::vector<uint64_t> gateFunctions;
  talos_rt_context *context = nullptr;

  talos_rt_status bind(talos_rt_context *target) {
    context = target;
    return talos_rt_v1_vpi_bind_delay_cells(
        target, cellBits.data(), cellBits.size(), owners.data(),
        owners.size() / TALOS_RT_VPI_DELAY_CELL_OWNER_WORDS);
  }
  // Starts the cells at their compiled delays, as the state image does
  // before VPI starts, and binds them and the gate sites.
  talos_rt_status start(talos_rt_context *target) {
    for (auto [bit, ticks] : llvm::zip(cellBits, initial))
      if (talos_rt_status status =
              talos_rt_write_delay_cell(target, bit, ticks);
          status != TALOS_RT_OK)
        return status;
    if (!gateSites.empty())
      if (talos_rt_status status = talos_rt_v1_vpi_bind_gate_sites(
              target, gateSites.data(),
              gateSites.size() / TALOS_RT_VPI_GATE_SITE_WORDS,
              gateFunctions.data(),
              gateFunctions.size() / TALOS_RT_VPI_GATE_FUNCTION_WORDS, nullptr,
              0);
          status != TALOS_RT_OK)
        return status;
    return bind(target);
  }
  // The state word at bit `bit` of the bound context's state.
  uint64_t word(uint64_t bit) const {
    uint64_t value = 0;
    for (unsigned index = 0; index != 64; ++index) {
      uint64_t absolute = bit + index;
      value |= ((context->stateValue[absolute / 64] >> (absolute % 64)) & 1)
               << index;
    }
    return value;
  }
  // Every cell's state word, in cell order.
  std::vector<uint64_t> words() const {
    std::vector<uint64_t> result;
    for (uint64_t bit : cellBits)
      result.push_back(word(bit));
    return result;
  }
  // Whether the cells of `object` itself hold exactly `expected`. The object
  // is a named gate or a timing check.
  bool holds(vpiHandle object, llvm::ArrayRef<uint64_t> expected) const {
    Object key;
    if (vpi_get(vpiType, object) == vpiTchk) {
      vpiHandle module = vpi_handle(vpiModule, object);
      const char *name = module ? vpi_get_str(vpiFullName, module) : nullptr;
      if (name)
        key = {name, vpi_get(vpiTchkType, object)};
      if (module)
        vpi_release_handle(module);
      if (!name)
        return false;
    } else if (const char *name = vpi_get_str(vpiFullName, object)) {
      key = {name, 0};
    } else {
      return false;
    }
    auto found = llvm::find(objects, key);
    if (!context || found == objects.end())
      return false;
    const uint64_t *owner =
        owners.data() +
        (found - objects.begin()) * TALOS_RT_VPI_DELAY_CELL_OWNER_WORDS;
    if (owner[3] != expected.size())
      return false;
    for (auto [index, ticks] : llvm::enumerate(expected))
      if (word(cellBits[owner[2] + index]) != ticks)
        return false;
    return true;
  }
};

static void
encodeSourceTimingFixture(talos::EncodedSimulationDesign &result,
                          talos_rt_execution_descriptor_v1 &execution,
                          const char *profile = "full",
                          std::string_view protectedStatement = {},
                          DelayCellFixture *delayCells = nullptr) {
  using namespace talos;
  const char *input = std::getenv("TALOS_TEST_INPUT");
  ASSERT_NE(input, nullptr);
  mlir::DialectRegistry registry;
  registry.insert<mlir::arith::ArithDialect, mlir::cf::ControlFlowDialect,
                  schedule::ScheduleDialect, sim::TalosSimulationDialect>();
  mlir::MLIRContext context(registry);
  auto module = mlir::parseSourceFile<mlir::ModuleOp>(input, &context);
  ASSERT_TRUE(module);
  // The driver's simulation IR dump precedes target layout attachment.
  (*module)->setAttr("llvm.data_layout",
                     mlir::StringAttr::get(&context, "e-p:64:64-i64:64"));
  auto design = *module->getOps<sim::SimDesignOp>().begin();
  if (!protectedStatement.empty()) {
    unsigned marked = 0;
    design->walk([&](sim::SimStatementDeclOp statement) {
      if (auto name = statement.getName();
          name && *name == llvm::StringRef(protectedStatement)) {
        statement.setIsProtected(true);
        ++marked;
      }
    });
    ASSERT_EQ(marked, 1u);
  }
  // The functions that drive each gate site, by symbol, until encoding
  // numbers them.
  std::vector<std::pair<uint64_t, std::string>> gateDrives;
  if (delayCells) {
    auto table = sim::buildVPIDelayCellTable(design);
    ASSERT_TRUE(mlir::succeeded(table));
    auto layout = analysis::NativeStateLayoutAnalysis::compute(*module);
    ASSERT_TRUE(mlir::succeeded(layout));
    auto gates = sim::buildVPIGateSiteTable(design);
    ASSERT_TRUE(mlir::succeeded(gates));
    for (const auto &site : gates->sites) {
      auto driver =
          llvm::find_if(layout->driverLayouts, [&](const auto &entry) {
            return entry.id == site.driver;
          });
      ASSERT_NE(driver, layout->driverLayouts.end());
      llvm::append_range(
          delayCells->gateSites,
          std::array<uint64_t, TALOS_RT_VPI_GATE_SITE_WORDS>{
              driver->offset, driver->width, site.codeUnit, site.component, 0});
    }
    for (auto [site, function] : gates->drives)
      gateDrives.emplace_back(gates->sites[site].codeUnit,
                              function.getSymName().str());
    llvm::DenseMap<uint64_t, sim::SimStorageDeclOp> storages;
    for (auto storage : design.getOps<sim::SimStorageDeclOp>())
      storages[storage.getId()] = storage;
    for (uint64_t cell : table->cells) {
      auto offset = layout->storageOffsets.find(cell);
      auto initial = sim::get<sim::metadata::InitialValue>(storages[cell]);
      ASSERT_TRUE(offset != layout->storageOffsets.end() && initial);
      delayCells->cellBits.push_back(offset->second);
      delayCells->initial.push_back(initial.getValue().getZExtValue());
    }
    delayCells->owners.assign(table->owners.begin(), table->owners.end());
    delayCells->objects.resize(table->owners.size() /
                               TALOS_RT_VPI_DELAY_CELL_OWNER_WORDS);
    for (auto anchor : design.getOps<sim::SimVPIObjectAnchorOp>()) {
      if (!sim::get<sim::metadata::VpiDelayCells>(anchor))
        continue;
      auto owner = sim::getVPIDelayCellOwner(anchor);
      ASSERT_TRUE(owner);
      size_t record = 0;
      while (record != delayCells->objects.size() &&
             (table->owners[record * TALOS_RT_VPI_DELAY_CELL_OWNER_WORDS] !=
                  owner->kind ||
              table->owners[record * TALOS_RT_VPI_DELAY_CELL_OWNER_WORDS +
                            1] != owner->identity))
        ++record;
      ASSERT_NE(record, delayCells->objects.size());
      DelayCellFixture::Object object{anchor.getHierarchicalName().str(), 0};
      if (owner->kind == TALOS_RT_VPI_DELAY_CELL_TIMING_CHECK) {
        auto module =
            mlir::SymbolTable::lookupNearestSymbolFrom<sim::SimVPIObjectAnchorOp>(
                design, anchor.getParentAttr());
        auto properties =
            anchor->getAttrOfType<sim::VPIPropertySetAttr>("vpi_properties");
        ASSERT_TRUE(module && properties);
        object.first = module.getHierarchicalName().str();
        for (auto property :
             properties.getProperties().getAsRange<sim::VPIPropertyAttr>())
          if (property.getSelector().getInt() == vpiTchkType)
            object.second = mlir::cast<mlir::IntegerAttr>(property.getValue())
                                .getInt();
      }
      delayCells->objects[record] = std::move(object);
    }
  }
  SimulationBytecodeOptions options;
  options.vpi = profile;
  auto encoded = encodeSimulationDesign(design, options);
  ASSERT_TRUE(mlir::succeeded(encoded));
  result = std::move(*encoded);
  if (delayCells) {
    std::vector<std::array<uint64_t, TALOS_RT_VPI_GATE_FUNCTION_WORDS>> rows;
    for (const auto &[gate, symbol] : gateDrives) {
      auto function = llvm::find_if(result.functions,
                                    [&symbol = symbol](const auto &entry) {
        return entry.symbol == symbol;
      });
      ASSERT_NE(function, result.functions.end());
      rows.push_back({gate, function->index});
    }
    llvm::sort(rows);
    rows.erase(std::unique(rows.begin(), rows.end()), rows.end());
    for (const auto &row : rows)
      llvm::append_range(delayCells->gateFunctions, row);
  }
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

TEST(GeneratedDesignDatabase, CompilationUnitAssertionBodies) {
  using namespace talos::reflection;
  talos::EncodedSimulationDesign encoded;
  talos_rt_execution_descriptor_v1 execution{};
  const char *profile = std::getenv("TALOS_TEST_VPI");
  ASSERT_NE(profile, nullptr);
  ASSERT_NO_FATAL_FAILURE(
      encodeSourceTimingFixture(encoded, execution, profile));

  auto image = encoded.designDatabase;
  HeaderView header(image.data());
  SemanticDirectoryView directory(image.data() + header.getReserved());
  auto staticName = [&](uint32_t index) {
    StaticObjectView object(image.data() + directory.getStaticObjectOffset() +
                            uint64_t{index} * StaticObjectLayout.size);
    return std::string_view(reinterpret_cast<const char *>(
        image.data() + header.getStringOffset() + object.getName()));
  };
  std::optional<uint32_t> matchedSpec;
  for (uint64_t i = 0; i != header.getRelationCount(); ++i) {
    RelationView relation(image.data() + header.getRelationOffset() +
                          i * RelationLayout.size);
    auto source = relation.getSourceKindAndTable();
    if (relation.getSelector() == vpiPropertySpec &&
        unpackRelationSourceTable(source) == TableKind::StaticObject &&
        unpackRelationSourceKind(source) == vpiPropertyDecl &&
        staticName(relation.getSourceIndex()) == "$unit::property_match") {
      matchedSpec = relation.getTargetIndexAndTable();
      break;
    }
  }
  ASSERT_TRUE(matchedSpec);
  std::vector<uint64_t> directBindings;
  std::optional<uint64_t> untypedBinding, projectedBinding, matchedSpecBody;
  for (uint64_t i = 0; i != directory.getExpressionRootBindingCount(); ++i) {
    uint64_t offset = directory.getExpressionRootBindingOffset() +
                      i * ExpressionRootBindingLayout.size;
    ExpressionRootBindingView root(image.data() + offset);
    uint32_t packed = root.getOwnerIndexAndTable();
    if (packed == *matchedSpec && root.getSelector() == vpiPropertyExpr)
      matchedSpecBody = offset;
    if (root.getSelector() != vpiExpr ||
        unpackTableIndexKind(packed) != TableKind::StaticObject)
      continue;
    StaticObjectView owner(image.data() + directory.getStaticObjectOffset() +
                           unpackTableIndex(packed) * StaticObjectLayout.size);
    if (owner.getVPIKind() != vpiSequenceDecl)
      continue;
    std::string_view name = staticName(unpackTableIndex(packed));
    uint64_t firstLeaf = directory.getExpressionLeafOffset() +
                         root.getFirstLeaf() * ExpressionLeafLayout.size;
    if (name == "$unit::direct") {
      EXPECT_EQ(root.getTemplateIndex(), UINT32_MAX);
      directBindings.push_back(firstLeaf);
    } else if (name == "$unit::untyped_body") {
      EXPECT_EQ(root.getTemplateIndex(), UINT32_MAX);
      untypedBinding = firstLeaf;
    } else if (name == "$unit::root_match") {
      EXPECT_NE(root.getTemplateIndex(), UINT32_MAX);
      projectedBinding = firstLeaf;
    }
  }
  auto rejectsImage = [&] {
    HeaderWriter(image.data())
        .setChecksum(talos_stable_image_checksum(image.data(), image.size(),
                                                 field::HeaderChecksum));
    auto corrupt = execution;
    corrupt.design_database = image.data();
    EXPECT_EQ(talos_rt_v1_design_validate(&corrupt), TALOS_RT_INVALID_DESIGN);
  };
  auto rejectsWrongFormal = [&](uint64_t leaf, uint64_t replacement) {
    auto *record = image.data() + leaf;
    uint32_t original = ExpressionLeafView(record).getTarget();
    uint32_t foreign =
        ExpressionLeafView(image.data() + replacement).getTarget();
    ASSERT_NE(original, foreign);
    ExpressionLeafWriter(record).setTarget(foreign);
    rejectsImage();
    ExpressionLeafWriter(record).setTarget(original);
  };
  ASSERT_EQ(directBindings.size(), 2u);
  ASSERT_TRUE(untypedBinding);
  ASSERT_TRUE(projectedBinding);
  // Preserve the leaf shape and change only the declaration identity.
  rejectsWrongFormal(directBindings[0], directBindings[1]);
  rejectsWrongFormal(*projectedBinding, *untypedBinding);
  ASSERT_TRUE(matchedSpecBody);
  // The property expression can carry match items. Its disable condition
  // cannot, even when the subject is a formal of the same declaration.
  ExpressionRootBindingWriter(image.data() + *matchedSpecBody)
      .setSelector(vpiDisableCondition);
  rejectsImage();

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
  auto scan = [&](vpiHandle owner, int selector) {
    std::vector<vpiHandle> result;
    if (auto iterator = vpi_iterate(selector, owner))
      while (auto item = vpi_scan(iterator))
        result.push_back(keep(item));
    return result;
  };
  auto member = [&](vpiHandle owner, int selector, std::string_view name) {
    for (auto object : scan(owner, selector))
      if (auto *local = vpi_get_str(vpiName, object); local && local == name)
        return object;
    return vpiHandle{};
  };
  auto integer = [](vpiHandle value) {
    s_vpi_value data{};
    data.format = vpiIntVal;
    vpi_get_value(value, &data);
    EXPECT_EQ(vpi_chk_error(nullptr), 0);
    return data.value.integer;
  };
  std::vector<int> defaults;
  std::vector<vpiHandle> directFormals;
  vpiHandle owner = nullptr;
  for (auto unit : scan(nullptr, vpiInstance)) {
    if (vpi_get(vpiType, unit) != vpiPackage || !vpi_get(vpiUnit, unit))
      continue;
    auto direct = member(unit, vpiSequenceDecl, "direct");
    ASSERT_NE(direct, nullptr);
    EXPECT_STREQ(vpi_get_str(vpiFullName, direct), "$unit::direct");
    auto formals = scan(direct, vpiSeqFormalDecl);
    ASSERT_EQ(formals.size(), 1u);
    directFormals.push_back(formals.front());
    auto body = keep(vpi_handle(vpiExpr, direct));
    ASSERT_NE(body, nullptr);
    EXPECT_EQ(vpi_compare_objects(body, formals.front()), 1);
    auto defaultExpr = keep(vpi_handle(vpiExpr, formals.front()));
    ASSERT_NE(defaultExpr, nullptr);
    defaults.push_back(integer(defaultExpr));
    if (member(unit, vpiSequenceDecl, "delayed"))
      owner = unit;
  }
  std::sort(defaults.begin(), defaults.end());
  ASSERT_EQ(defaults, (std::vector<int>{0, 1}));
  EXPECT_EQ(vpi_compare_objects(directFormals[0], directFormals[1]), 0);
  ASSERT_NE(owner, nullptr);
  char hidden[] = "$unit::direct";
  EXPECT_EQ(vpi_handle_by_name(hidden, nullptr), nullptr);

  auto delayed = member(owner, vpiSequenceDecl, "delayed");
  ASSERT_NE(delayed, nullptr);
  auto concat = keep(vpi_handle(vpiExpr, delayed));
  ASSERT_NE(concat, nullptr);
  EXPECT_EQ(vpi_get(vpiOpType, concat), vpiCycleDelayOp);
  auto delayFormals = scan(delayed, vpiSeqFormalDecl);
  auto delayOperands = scan(concat, vpiOperand);
  ASSERT_EQ(delayFormals.size(), 2u);
  ASSERT_EQ(delayOperands.size(), 3u);
  EXPECT_EQ(vpi_compare_objects(delayOperands[0], delayFormals[0]), 1);
  EXPECT_EQ(vpi_compare_objects(delayOperands[1], delayFormals[1]), 1);
  EXPECT_EQ(integer(delayOperands[2]), 1);
  auto symbolic = member(owner, vpiSequenceDecl, "symbolic");
  ASSERT_NE(symbolic, nullptr);
  auto symbolicBound = member(symbolic, vpiSeqFormalDecl, "wait_count");
  ASSERT_NE(symbolicBound, nullptr);
  auto symbolicDelay = keep(vpi_handle(vpiExpr, symbolic));
  ASSERT_NE(symbolicDelay, nullptr);
  EXPECT_EQ(vpi_get(vpiOpType, symbolicDelay), vpiCycleDelayOp);
  auto symbolicOperands = scan(symbolicDelay, vpiOperand);
  ASSERT_EQ(symbolicOperands.size(), 3u);
  EXPECT_EQ(vpi_compare_objects(symbolicOperands.back(), symbolicBound), 1);

  for (std::string_view name : {"untyped_body", "sequence_body"}) {
    SCOPED_TRACE(name);
    auto sequence = member(owner, vpiSequenceDecl, name);
    ASSERT_NE(sequence, nullptr);
    auto formals = scan(sequence, vpiSeqFormalDecl);
    ASSERT_EQ(formals.size(), 1u);
    auto body = keep(vpi_handle(vpiExpr, sequence));
    ASSERT_NE(body, nullptr);
    EXPECT_EQ(vpi_compare_objects(body, formals.front()), 1);
    if (name == "untyped_body")
      EXPECT_EQ(vpi_handle(vpiTypespec, body), nullptr);
  }
  auto repeated = member(owner, vpiSequenceDecl, "sequence_repeat");
  ASSERT_NE(repeated, nullptr);
  auto repeatedFormal = member(repeated, vpiSeqFormalDecl, "s");
  ASSERT_NE(repeatedFormal, nullptr);
  auto repetition = keep(vpi_handle(vpiExpr, repeated));
  ASSERT_NE(repetition, nullptr);
  EXPECT_EQ(vpi_get(vpiOpType, repetition), vpiConsecutiveRepeatOp);
  auto repetitionOperands = scan(repetition, vpiOperand);
  ASSERT_EQ(repetitionOperands.size(), 2u);
  EXPECT_EQ(vpi_compare_objects(repetitionOperands.front(), repeatedFormal), 1);
  EXPECT_EQ(integer(repetitionOperands.back()), 2);

  auto propertyBody = member(owner, vpiPropertyDecl, "property_body");
  ASSERT_NE(propertyBody, nullptr);
  auto bodySpec = keep(vpi_handle(vpiPropertySpec, propertyBody));
  ASSERT_NE(bodySpec, nullptr);
  auto propertyFormal = member(propertyBody, vpiPropFormalDecl, "p");
  ASSERT_NE(propertyFormal, nullptr);
  auto predicate = keep(vpi_handle(vpiPropertyExpr, bodySpec));
  ASSERT_NE(predicate, nullptr);
  EXPECT_EQ(vpi_compare_objects(predicate, propertyFormal), 1);

  auto implicationBody = member(owner, vpiPropertyDecl, "implication_body");
  ASSERT_NE(implicationBody, nullptr);
  auto consequent = member(implicationBody, vpiPropFormalDecl, "p");
  ASSERT_NE(consequent, nullptr);
  auto implicationSpec = keep(vpi_handle(vpiPropertySpec, implicationBody));
  ASSERT_NE(implicationSpec, nullptr);
  auto implicationExpr = keep(vpi_handle(vpiPropertyExpr, implicationSpec));
  ASSERT_NE(implicationExpr, nullptr);
  EXPECT_EQ(vpi_get(vpiOpType, implicationExpr), vpiOverlapImplyOp);
  auto implicationOperands = scan(implicationExpr, vpiOperand);
  ASSERT_EQ(implicationOperands.size(), 2u);
  EXPECT_EQ(vpi_compare_objects(implicationOperands.back(), consequent), 1);

  auto matchedProperty = member(owner, vpiPropertyDecl, "property_match");
  ASSERT_NE(matchedProperty, nullptr);
  auto matchedPropertySpec = keep(vpi_handle(vpiPropertySpec, matchedProperty));
  ASSERT_NE(matchedPropertySpec, nullptr);
  auto matchedPredicate =
      keep(vpi_handle(vpiPropertyExpr, matchedPropertySpec));
  ASSERT_NE(matchedPredicate, nullptr);
  auto matchedFormal = member(matchedProperty, vpiPropFormalDecl, "x");
  ASSERT_NE(matchedFormal, nullptr);
  EXPECT_EQ(vpi_compare_objects(matchedPredicate, matchedFormal), 1);
  EXPECT_EQ(scan(matchedPredicate, vpiMatchItem).size(), 1u);

  for (std::string_view name : {"untyped_match", "root_match"}) {
    SCOPED_TRACE(name);
    auto sequence = member(owner, vpiSequenceDecl, name);
    ASSERT_NE(sequence, nullptr);
    auto formals = scan(sequence, vpiSeqFormalDecl);
    auto locals = scan(sequence, vpiVariables);
    ASSERT_EQ(locals.size(), 1u);
    auto body = keep(vpi_handle(vpiExpr, sequence));
    ASSERT_NE(body, nullptr);
    bool delayedMatch = name == "untyped_match";
    vpiHandle subject = body;
    if (delayedMatch) {
      ASSERT_EQ(vpi_get(vpiOpType, body), vpiCycleDelayOp);
      auto operands = scan(body, vpiOperand);
      ASSERT_EQ(operands.size(), 3u);
      subject = operands.front();
    }
    ASSERT_EQ(formals.size(), delayedMatch ? 3u : 2u);
    EXPECT_EQ(vpi_compare_objects(subject, formals.front()), 1);
    EXPECT_EQ(vpi_handle(vpiTypespec, subject), nullptr);
    EXPECT_TRUE(scan(formals.front(), vpiMatchItem).empty());
    auto items = scan(subject, vpiMatchItem);
    ASSERT_EQ(items.size(), 1u);
    EXPECT_EQ(vpi_get(vpiType, items.front()), vpiAssignment);
    auto lhs = keep(vpi_handle(vpiLhs, items.front()));
    ASSERT_NE(lhs, nullptr);
    EXPECT_EQ(vpi_compare_objects(lhs, locals.front()), 1);
    auto rhs = keep(vpi_handle(vpiRhs, items.front()));
    ASSERT_NE(rhs, nullptr);
    if (delayedMatch) {
      EXPECT_EQ(vpi_get(vpiOpType, rhs), vpiAddOp);
      auto operands = scan(rhs, vpiOperand);
      ASSERT_EQ(operands.size(), 2u);
      EXPECT_EQ(vpi_compare_objects(operands[0], formals[1]), 1);
      EXPECT_EQ(vpi_compare_objects(operands[1], formals[2]), 1);
    } else {
      EXPECT_EQ(vpi_compare_objects(rhs, formals[1]), 1);
    }
  }
  auto calculation = member(owner, vpiSequenceDecl, "untyped_computation");
  ASSERT_NE(calculation, nullptr);
  EXPECT_EQ(vpi_handle(vpiExpr, calculation), nullptr);

  auto property = member(owner, vpiPropertyDecl, "checked");
  ASSERT_NE(property, nullptr);
  auto propertyFormals = scan(property, vpiPropFormalDecl);
  ASSERT_EQ(propertyFormals.size(), 2u);
  auto spec = keep(vpi_handle(vpiPropertySpec, property));
  ASSERT_NE(spec, nullptr);
  auto clock = keep(vpi_handle(vpiClockingEvent, spec));
  ASSERT_NE(clock, nullptr);
  EXPECT_EQ(vpi_get(vpiOpType, clock), vpiPosedgeOp);
  auto disable = keep(vpi_handle(vpiDisableCondition, spec));
  ASSERT_NE(disable, nullptr);
  EXPECT_STREQ(vpi_get_str(vpiFullName, disable), "$unit::reset");
  auto implication = keep(vpi_handle(vpiPropertyExpr, spec));
  ASSERT_NE(implication, nullptr);
  EXPECT_EQ(vpi_get(vpiOpType, implication), vpiNonOverlapImplyOp);
  auto propertyOperands = scan(implication, vpiOperand);
  ASSERT_EQ(propertyOperands.size(), 2u);
  EXPECT_EQ(vpi_compare_objects(propertyOperands[0], propertyFormals[0]), 1);
  EXPECT_EQ(vpi_compare_objects(propertyOperands[1], propertyFormals[1]), 1);

  auto fixed = member(owner, vpiPropertyDecl, "fixed_value");
  ASSERT_NE(fixed, nullptr);
  auto fixedSpec = keep(vpi_handle(vpiPropertySpec, fixed));
  ASSERT_NE(fixedSpec, nullptr);
  auto fixedBody = keep(vpi_handle(vpiPropertyExpr, fixedSpec));
  ASSERT_NE(fixedBody, nullptr);
  EXPECT_STREQ(vpi_get_str(vpiFullName, fixedBody), "$unit::hold_value");

  auto formalGuard = member(owner, vpiPropertyDecl, "formal_guard");
  ASSERT_NE(formalGuard, nullptr);
  auto guardSpec = keep(vpi_handle(vpiPropertySpec, formalGuard));
  ASSERT_NE(guardSpec, nullptr);
  auto guardFormals = scan(formalGuard, vpiPropFormalDecl);
  ASSERT_EQ(guardFormals.size(), 2u);
  for (auto [index, selector] :
       llvm::enumerate(std::array{vpiDisableCondition, vpiPropertyExpr})) {
    auto expression = keep(vpi_handle(selector, guardSpec));
    ASSERT_NE(expression, nullptr);
    EXPECT_EQ(vpi_compare_objects(expression, guardFormals[index]), 1);
  }
  for (auto handle : retained)
    vpi_release_handle(handle);
}

TEST(GeneratedDesignDatabase, CompilationUnitEnumeratorBounds) {
  using namespace talos::reflection;
  talos::EncodedSimulationDesign encoded;
  talos_rt_execution_descriptor_v1 execution{};
  ASSERT_NO_FATAL_FAILURE(
      encodeSourceTimingFixture(encoded, execution, "read"));

  auto image = encoded.designDatabase;
  HeaderView header(image.data());
  SemanticDirectoryView directory(image.data() + header.getReserved());
  std::vector<uint64_t> enumTypes;
  for (uint64_t i = 0; i != directory.getSemanticTypeCount(); ++i) {
    uint64_t offset =
        directory.getSemanticTypeOffset() + i * SemanticTypeLayout.size;
    SemanticTypeView type(image.data() + offset);
    if ((type.getKindAndFlags() & 0xff) == TALOS_RT_DESIGN_SEMANTIC_ENUM &&
        type.getIdentityTargetIndexAndTable() != UINT32_MAX)
      enumTypes.push_back(offset);
  }
  ASSERT_EQ(enumTypes.size(), 4u);
  std::optional<uint32_t> enumeratorIdentity;
  for (uint64_t i = 0; i != header.getRelationCount(); ++i) {
    RelationView row(image.data() + header.getRelationOffset() +
                     i * RelationLayout.size);
    if (row.getSelector() == vpiEnumConst) {
      enumeratorIdentity = row.getTargetIndexAndTable();
      break;
    }
  }
  ASSERT_TRUE(enumeratorIdentity);
  // The expression type's identity must be a typespec, not its member.
  SemanticTypeWriter(image.data() + enumTypes.front())
      .setIdentityTargetIndexAndTable(*enumeratorIdentity);
  HeaderWriter(image.data())
      .setChecksum(talos_stable_image_checksum(image.data(), image.size(),
                                               field::HeaderChecksum));
  auto corrupt = execution;
  corrupt.design_database = image.data();
  EXPECT_EQ(talos_rt_v1_design_validate(&corrupt), TALOS_RT_INVALID_DESIGN);

  talos_rt_context *raw = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&execution, &raw),
            TALOS_RT_OK);
  std::unique_ptr<talos_rt_context, decltype(&talos_rt_v1_context_destroy)>
      runtime(raw, talos_rt_v1_context_destroy);
  ASSERT_EQ(talos_rt_v1_vpi_startup(raw, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(raw), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(raw), TALOS_RT_OK);
  std::vector<vpiHandle> retained;
  auto keep = [&](vpiHandle item) {
    if (item)
      retained.push_back(item);
    return item;
  };
  auto member = [&](vpiHandle owner, int selector, std::string_view name) {
    if (auto iterator = vpi_iterate(selector, owner))
      while (auto item = vpi_scan(iterator)) {
        auto *local = vpi_get_str(vpiName, keep(item));
        if (local && local == name) {
          vpi_release_handle(iterator);
          return item;
        }
      }
    return vpiHandle{};
  };
  auto tail = [&](vpiHandle owner) {
    vpiHandle last = nullptr;
    if (auto iterator = vpi_iterate(vpiOperand, owner))
      while (auto item = vpi_scan(iterator))
        last = keep(item);
    return last;
  };
  auto number = [](vpiHandle value) {
    s_vpi_value data{};
    data.format = vpiIntVal;
    vpi_get_value(value, &data);
    EXPECT_EQ(vpi_chk_error(nullptr), 0);
    return data.value.integer;
  };
  auto check = [&](vpiHandle unit, const char *name, vpiHandle expectedType,
                   const char *enumerator, int value, int width,
                   bool signedType) {
    SCOPED_TRACE(name);
    auto declaration = member(unit, vpiSequenceDecl, name);
    ASSERT_NE(declaration, nullptr);
    auto body = keep(vpi_handle(vpiExpr, declaration));
    ASSERT_NE(body, nullptr);
    EXPECT_EQ(vpi_get(vpiOpType, body), vpiCycleDelayOp);
    auto bound = tail(body);
    ASSERT_NE(bound, nullptr);
    EXPECT_EQ(vpi_get(vpiOpType, bound), vpiAddOp);
    auto occurrence = tail(bound);
    ASSERT_NE(occurrence, nullptr);
    EXPECT_EQ(vpi_get(vpiType, occurrence), vpiConstant);
    EXPECT_EQ(vpi_get(vpiSize, occurrence), width);
    EXPECT_EQ(vpi_get(vpiSigned, occurrence), signedType ? 1 : 0);
    EXPECT_EQ(number(occurrence), value);
    ASSERT_NE(vpi_get_str(vpiDecompile, bound), nullptr);

    auto typespec = keep(vpi_handle(vpiTypespec, occurrence));
    ASSERT_NE(typespec, nullptr);
    EXPECT_EQ(vpi_compare_objects(typespec, expectedType), 1);
    auto original = member(typespec, vpiEnumConst, enumerator);
    ASSERT_NE(original, nullptr);
    EXPECT_EQ(vpi_get(vpiType, original), vpiEnumConst);
    EXPECT_EQ(number(original), value);
    EXPECT_EQ(vpi_compare_objects(occurrence, original), 0);
  };
  std::vector<vpiHandle> namedTypes, anonymousTypes;
  auto units = vpi_iterate(vpiInstance, nullptr);
  ASSERT_NE(units, nullptr);
  while (auto unit = keep(vpi_scan(units))) {
    if (vpi_get(vpiType, unit) != vpiPackage || !vpi_get(vpiUnit, unit))
      continue;
    auto named = member(unit, vpiTypedef, "delay_kind");
    auto alias = member(unit, vpiTypedef, "delay_alias");
    ASSERT_NE(named, nullptr);
    ASSERT_NE(alias, nullptr);
    auto aliased = keep(vpi_handle(vpiTypedefAlias, alias));
    ASSERT_NE(aliased, nullptr);
    EXPECT_EQ(vpi_compare_objects(aliased, named), 1);
    auto variable = member(unit, vpiVariables, "anonymous_delay");
    ASSERT_NE(variable, nullptr);
    auto anonymous = keep(vpi_handle(vpiTypespec, variable));
    ASSERT_NE(anonymous, nullptr);
    EXPECT_EQ(vpi_get_str(vpiName, anonymous), nullptr);
    namedTypes.push_back(named);
    anonymousTypes.push_back(anonymous);
    check(unit, "named_bound", named, "COUNT", 2, 8, true);
    check(unit, "anonymous_bound", anonymous, "ANON_COUNT", 3, 4, false);
  }
  ASSERT_EQ(namedTypes.size(), 2u);
  ASSERT_EQ(anonymousTypes.size(), 2u);
  EXPECT_EQ(vpi_compare_objects(namedTypes[0], namedTypes[1]), 0);
  EXPECT_EQ(vpi_compare_objects(anonymousTypes[0], anonymousTypes[1]), 0);
  for (auto handle : retained)
    vpi_release_handle(handle);
}

TEST(GeneratedDesignDatabase, CompilationUnitConstantCallBounds) {
  using namespace talos::reflection;
  talos::EncodedSimulationDesign encoded;
  talos_rt_execution_descriptor_v1 execution{};
  ASSERT_NO_FATAL_FAILURE(
      encodeSourceTimingFixture(encoded, execution, "read"));

  talos_rt_context *raw = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&execution, &raw),
            TALOS_RT_OK);
  std::unique_ptr<talos_rt_context, decltype(&talos_rt_v1_context_destroy)>
      runtime(raw, talos_rt_v1_context_destroy);
  ASSERT_EQ(talos_rt_v1_vpi_startup(raw, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(raw), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(raw), TALOS_RT_OK);

  std::vector<vpiHandle> retained;
  auto keep = [&](vpiHandle item) {
    if (item)
      retained.push_back(item);
    return item;
  };
  auto scan = [&](int selector, vpiHandle owner) {
    std::vector<vpiHandle> result;
    if (auto iterator = vpi_iterate(selector, owner))
      while (auto value = keep(vpi_scan(iterator)))
        result.push_back(value);
    return result;
  };
  auto member = [&](vpiHandle owner, int selector, std::string_view name) {
    for (auto item : scan(selector, owner))
      if (auto *local = vpi_get_str(vpiName, item); local && local == name)
        return item;
    ADD_FAILURE() << "missing member " << name;
    return static_cast<vpiHandle>(nullptr);
  };
  auto integer = [](vpiHandle item) {
    s_vpi_value value{};
    value.format = vpiIntVal;
    vpi_get_value(item, &value);
    EXPECT_EQ(vpi_chk_error(nullptr), 0);
    return value.value.integer;
  };

  vpiHandle unit = nullptr, otherUnit = nullptr, package = nullptr;
  for (auto instance : scan(vpiInstance, nullptr)) {
    if (vpi_get(vpiType, instance) != vpiPackage)
      continue;
    if (vpi_get(vpiUnit, instance)) {
      for (auto declaration : scan(vpiSequenceDecl, instance)) {
        auto *name = vpi_get_str(vpiName, declaration);
        ASSERT_NE(name, nullptr);
        if (std::string_view(name) == "named_call")
          unit = instance;
        if (std::string_view(name) == "sibling_call")
          otherUnit = instance;
      }
    } else if (auto *name = vpi_get_str(vpiName, instance);
               name && std::string_view(name) == "timing_functions") {
      package = instance;
    }
  }
  ASSERT_NE(unit, nullptr);
  ASSERT_NE(otherUnit, nullptr);
  ASSERT_NE(package, nullptr);
  EXPECT_EQ(vpi_compare_objects(unit, otherUnit), 0);
  auto count = member(unit, vpiInternalScope, "count");
  auto add = member(package, vpiInternalScope, "add");
  ASSERT_NE(count, nullptr);
  ASSERT_NE(add, nullptr);

  vpiHandle closed = nullptr, noFormals = nullptr;
  for (auto [name, spelling, countOperands, expectedCallee, value] :
       {std::tuple{"named_call", "timing_functions::add(.rhs(2) , .lhs(n))", 3u,
                   add, -1},
        std::tuple{"defaulted_call", "timing_functions::add(n)", 3u, add, -1},
        std::tuple{"closed_call", "count(1 + 1)", 3u, count, 3},
        std::tuple{"no_formals", "count(2)", 3u, count, 3},
        std::tuple{"ranged_call", "count(2)", 4u, count, 3},
        std::tuple{"equal_calls", "count(n)", 3u, count, -1}}) {
    SCOPED_TRACE(name);
    auto declaration = member(unit, vpiSequenceDecl, name);
    ASSERT_NE(declaration, nullptr);
    auto body = keep(vpi_handle(vpiExpr, declaration));
    ASSERT_NE(body, nullptr);
    auto operands = scan(vpiOperand, body);
    ASSERT_EQ(operands.size(), countOperands);
    auto call = operands.back();
    EXPECT_EQ(vpi_get(vpiType, call), vpiFuncCall);
    EXPECT_EQ(vpi_get(vpiFuncType, call), vpiIntFunc);
    EXPECT_EQ(vpi_get(vpiSigned, call), 1);
    EXPECT_EQ(vpi_get(vpiSize, call), 32);
    auto scope = keep(vpi_handle(vpiScope, call));
    ASSERT_NE(scope, nullptr);
    EXPECT_EQ(vpi_compare_objects(scope, unit), 1);
    EXPECT_NE(vpi_get(vpiLineNo, call), vpiUndefined);
    EXPECT_STREQ(vpi_get_str(vpiName, call),
                 expectedCallee == add ? "add" : "count");
    EXPECT_STREQ(vpi_get_str(vpiDecompile, call), spelling);
    auto callee = keep(vpi_handle(vpiFunction, call));
    ASSERT_NE(callee, nullptr);
    EXPECT_EQ(vpi_compare_objects(callee, expectedCallee), 1);
    auto arguments = scan(vpiArgument, call);
    ASSERT_EQ(arguments.size(), expectedCallee == add ? 2u : 1u);
    if (value < 0) {
      auto formal = member(declaration, vpiSeqFormalDecl, "n");
      ASSERT_NE(formal, nullptr);
      EXPECT_EQ(vpi_compare_objects(arguments.front(), formal), 1);
      s_vpi_value unresolved{};
      unresolved.format = vpiIntVal;
      vpi_get_value(call, &unresolved);
      EXPECT_GT(vpi_chk_error(nullptr), 0);
    } else {
      EXPECT_EQ(integer(call), value);
      if (std::string_view(name) == "ranged_call") {
        auto formal = member(declaration, vpiSeqFormalDecl, "n");
        ASSERT_NE(formal, nullptr);
        EXPECT_EQ(vpi_compare_objects(operands[2], formal), 1);
      }
    }
    if (expectedCallee == add)
      EXPECT_EQ(integer(arguments[1]), 2);
    if (std::string_view(name) == "closed_call") {
      EXPECT_EQ(vpi_get(vpiOpType, arguments.front()), vpiAddOp);
      closed = call;
    }
    if (std::string_view(name) == "no_formals")
      noFormals = call;
  }
  auto sequenceCall = [&](vpiHandle scope, std::string_view name) {
    auto declaration = member(scope, vpiSequenceDecl, name);
    if (!declaration)
      return static_cast<vpiHandle>(nullptr);
    auto body = keep(vpi_handle(vpiExpr, declaration));
    auto operands = body ? scan(vpiOperand, body) : std::vector<vpiHandle>{};
    EXPECT_EQ(operands.size(), 3u);
    return operands.size() == 3 ? operands.back() : nullptr;
  };
  for (auto [sequence, system, spelling, result] :
       {std::tuple{"builtin_closed", "$clog2", "$clog2(9)", 4},
        std::tuple{"builtin_dependent", "$clog2", "$clog2(n)", -1},
        std::tuple{"builtin_same", "$clog2", "$clog2(n)", -1},
        std::tuple{"builtin_bits_formal", "$bits", "$bits(n)", 16},
        std::tuple{"builtin_bits_variable", "$bits", "$bits(query_value)",
                   4}}) {
    SCOPED_TRACE(sequence);
    auto call = sequenceCall(unit, sequence);
    ASSERT_NE(call, nullptr);
    EXPECT_EQ(vpi_get(vpiType, call), vpiSysFuncCall);
    EXPECT_EQ(vpi_get(vpiUserDefn, call), 0);
    EXPECT_EQ(vpi_get(vpiFuncType, call), vpiIntFunc);
    EXPECT_EQ(vpi_get(vpiSize, call), 32);
    EXPECT_STREQ(vpi_get_str(vpiName, call), system);
    EXPECT_STREQ(vpi_get_str(vpiDecompile, call), spelling);
    EXPECT_EQ(vpi_handle(vpiFunction, call), nullptr);
    EXPECT_EQ(vpi_handle(vpiUserSystf, call), nullptr);
    auto scope = keep(vpi_handle(vpiScope, call));
    ASSERT_NE(scope, nullptr);
    EXPECT_EQ(vpi_compare_objects(scope, unit), 1);
    auto arguments = scan(vpiArgument, call);
    ASSERT_EQ(arguments.size(), 1u);
    if (std::string_view(sequence) == "builtin_closed") {
      EXPECT_EQ(integer(arguments.front()), 9);
    } else if (std::string_view(sequence) == "builtin_bits_variable") {
      auto variable = member(unit, vpiVariables, "query_value");
      ASSERT_NE(variable, nullptr);
      EXPECT_EQ(vpi_compare_objects(arguments.front(), variable), 1);
    } else {
      auto declaration = member(unit, vpiSequenceDecl, sequence);
      ASSERT_NE(declaration, nullptr);
      auto formal = member(declaration, vpiSeqFormalDecl, "n");
      ASSERT_NE(formal, nullptr);
      EXPECT_EQ(vpi_compare_objects(arguments.front(), formal), 1);
    }
    if (result >= 0) {
      EXPECT_EQ(integer(call), result);
    } else {
      s_vpi_value unresolved{};
      unresolved.format = vpiIntVal;
      vpi_get_value(call, &unresolved);
      EXPECT_GT(vpi_chk_error(nullptr), 0);
    }
  }

  auto selectedQuery = sequenceCall(unit, "builtin_bits_select");
  ASSERT_NE(selectedQuery, nullptr);
  EXPECT_EQ(vpi_get(vpiType, selectedQuery), vpiConstant);
  EXPECT_EQ(integer(selectedQuery), 2);

  auto queryVariable = member(unit, vpiVariables, "query_value");
  ASSERT_NE(queryVariable, nullptr);
  auto uses = scan(vpiUse, queryVariable);
  EXPECT_TRUE(llvm::any_of(uses, [](vpiHandle use) {
    return vpi_get(vpiType, use) == vpiContAssign;
  }));

  auto sibling = sequenceCall(otherUnit, "sibling_call");
  ASSERT_NE(sibling, nullptr);
  auto siblingScope = keep(vpi_handle(vpiScope, sibling));
  auto siblingCallee = keep(vpi_handle(vpiFunction, sibling));
  auto otherCount = member(otherUnit, vpiInternalScope, "count");
  ASSERT_NE(siblingScope, nullptr);
  ASSERT_NE(siblingCallee, nullptr);
  ASSERT_NE(otherCount, nullptr);
  EXPECT_EQ(vpi_compare_objects(siblingScope, otherUnit), 1);
  EXPECT_EQ(vpi_compare_objects(siblingCallee, otherCount), 1);
  EXPECT_EQ(vpi_compare_objects(siblingCallee, count), 0);
  EXPECT_EQ(integer(sibling), 10);

  auto forward = sequenceCall(unit, "forward_call");
  ASSERT_NE(forward, nullptr);
  auto forwardCallee = keep(vpi_handle(vpiFunction, forward));
  auto later = member(unit, vpiInternalScope, "later");
  ASSERT_NE(forwardCallee, nullptr);
  ASSERT_NE(later, nullptr);
  EXPECT_EQ(vpi_compare_objects(forwardCallee, later), 1);
  EXPECT_EQ(integer(forward), 3);

  auto wide = sequenceCall(unit, "wide_call");
  ASSERT_NE(wide, nullptr);
  EXPECT_EQ(vpi_get(vpiType, wide), vpiFuncCall);
  EXPECT_EQ(vpi_get(vpiFuncType, wide), vpiSizedFunc);
  EXPECT_EQ(vpi_get(vpiSize, wide), 96);
  EXPECT_TRUE(scan(vpiArgument, wide).empty());
  EXPECT_EQ(integer(wide), 3);
  auto enumCall = sequenceCall(unit, "enum_call");
  ASSERT_NE(enumCall, nullptr);
  auto enumArgs = scan(vpiArgument, enumCall);
  ASSERT_EQ(enumArgs.size(), 1u);
  EXPECT_EQ(vpi_get(vpiType, enumArgs.front()), vpiConstant);
  auto enumType = keep(vpi_handle(vpiTypespec, enumArgs.front()));
  auto cycleType = member(unit, vpiTypedef, "cycle_count");
  ASSERT_NE(enumType, nullptr);
  ASSERT_NE(cycleType, nullptr);
  EXPECT_EQ(vpi_compare_objects(enumType, cycleType), 1);
  EXPECT_EQ(integer(enumCall), 3);

  auto property = member(unit, vpiPropertyDecl, "next_call");
  ASSERT_NE(property, nullptr);
  auto spec = keep(vpi_handle(vpiPropertySpec, property));
  ASSERT_NE(spec, nullptr);
  auto propertyBody = keep(vpi_handle(vpiPropertyExpr, spec));
  ASSERT_NE(propertyBody, nullptr);
  auto propertyOperands = scan(vpiOperand, propertyBody);
  ASSERT_EQ(propertyOperands.size(), 2u);
  auto propertyScope = keep(vpi_handle(vpiScope, propertyOperands.back()));
  ASSERT_NE(propertyScope, nullptr);
  EXPECT_EQ(vpi_compare_objects(propertyScope, unit), 1);

  auto packageCall = sequenceCall(package, "package_call");
  ASSERT_NE(packageCall, nullptr);
  auto packageScope = keep(vpi_handle(vpiScope, packageCall));
  ASSERT_NE(packageScope, nullptr);
  EXPECT_EQ(vpi_compare_objects(packageScope, package), 1);
  EXPECT_EQ(integer(packageCall), 3);

  auto top = keep(vpi_handle_by_name(const_cast<char *>("top"), nullptr));
  ASSERT_NE(top, nullptr);
  auto moduleCall = sequenceCall(top, "module_call");
  ASSERT_NE(moduleCall, nullptr);
  auto moduleScope = keep(vpi_handle(vpiScope, moduleCall));
  ASSERT_NE(moduleScope, nullptr);
  EXPECT_EQ(vpi_compare_objects(moduleScope, top), 1);
  EXPECT_EQ(integer(moduleCall), 3);

  ASSERT_NE(closed, nullptr);
  ASSERT_NE(noFormals, nullptr);
  EXPECT_EQ(vpi_compare_objects(closed, noFormals), 0);
  for (auto handle : retained)
    vpi_release_handle(handle);

  auto image = encoded.designDatabase;
  HeaderView header(image.data());
  SemanticDirectoryView directory(image.data() + header.getReserved());
  std::optional<uint64_t> firstShape, otherShape;
  for (uint64_t index = 0; index != directory.getExpressionLeafShapeCount();
       ++index) {
    uint64_t offset = directory.getExpressionLeafShapeOffset() +
                      index * ExpressionLeafShapeLayout.size;
    ExpressionLeafShapeView shape(image.data() + offset);
    if (shape.getKind() != vpiFunction ||
        unpackTableIndexKind(shape.getSemanticTypeIndex()) !=
            TableKind::StaticObject)
      continue;
    if (!firstShape)
      firstShape = offset;
    else if (ExpressionLeafShapeView(image.data() + *firstShape)
                 .getSemanticTypeIndex() != shape.getSemanticTypeIndex()) {
      otherShape = offset;
      break;
    }
  }
  ASSERT_TRUE(firstShape);
  ASSERT_TRUE(otherShape);
  ExpressionLeafShapeWriter(image.data() + *firstShape)
      .setSemanticTypeIndex(ExpressionLeafShapeView(image.data() + *otherShape)
                                .getSemanticTypeIndex());
  HeaderWriter(image.data())
      .setChecksum(talos_stable_image_checksum(image.data(), image.size(),
                                               field::HeaderChecksum));
  auto corrupt = execution;
  corrupt.design_database = image.data();
  EXPECT_EQ(talos_rt_v1_design_validate(&corrupt), TALOS_RT_INVALID_DESIGN);
}

TEST(GeneratedDesignDatabase, CompilationUnitSymbolicTiming) {
  using namespace talos::reflection;
  talos::EncodedSimulationDesign encoded;
  talos_rt_execution_descriptor_v1 execution{};
  const char *profile = std::getenv("TALOS_TEST_VPI");
  ASSERT_NE(profile, nullptr);
  ASSERT_NO_FATAL_FAILURE(
      encodeSourceTimingFixture(encoded, execution, profile));

  auto image = encoded.designDatabase;
  HeaderView header(image.data());
  SemanticDirectoryView directory(image.data() + header.getReserved());
  std::optional<uint64_t> lagBound, leadingBound, compoundFormal;
  std::optional<uint64_t> compoundOperand, compoundCondition;
  std::optional<uint64_t> lowerFormal, upperFormal;
  for (uint64_t i = 0; i != directory.getExpressionRootBindingCount(); ++i) {
    ExpressionRootBindingView root(image.data() +
                                   directory.getExpressionRootBindingOffset() +
                                   i * ExpressionRootBindingLayout.size);
    uint32_t packed = root.getOwnerIndexAndTable();
    if (root.getSelector() != vpiExpr ||
        unpackTableIndexKind(packed) != TableKind::StaticObject ||
        root.getTemplateIndex() == UINT32_MAX)
      continue;
    StaticObjectView owner(image.data() + directory.getStaticObjectOffset() +
                           unpackTableIndex(packed) * StaticObjectLayout.size);
    if (owner.getVPIKind() != vpiSequenceDecl)
      continue;
    std::string_view name(reinterpret_cast<const char *>(
        image.data() + header.getStringOffset() + owner.getName()));
    if (name != "$unit::lag" && name != "$unit::leading" &&
        name != "$unit::computed_bound" && name != "$unit::expression_range")
      continue;
    ExpressionTemplateView recipe(
        image.data() + directory.getExpressionTemplateOffset() +
        root.getTemplateIndex() * ExpressionTemplateLayout.size);
    ExpressionNodeView node(image.data() + directory.getExpressionNodeOffset() +
                            recipe.getFirstNode() * ExpressionNodeLayout.size);
    EXPECT_GT(node.getLine(), 0u);
    uint32_t first = recipe.getFirstOperand() + node.getFirstOperand();
    ASSERT_GT(node.getOperandCount(), 0u);
    auto operandOffset = [&](uint32_t slot) {
      return directory.getExpressionOperandOffset() +
             uint64_t{slot} * ExpressionOperandLayout.size;
    };
    uint64_t boundOffset = operandOffset(first + node.getOperandCount() - 1);
    uint32_t target =
        ExpressionOperandView(image.data() + boundOffset).getTarget();
    constexpr uint32_t leaf = uint32_t{1} << 31;
    auto leafOffset = [&](uint32_t value) -> std::optional<uint64_t> {
      if (!(value & leaf)) {
        ExpressionNodeView operation(
            image.data() + directory.getExpressionNodeOffset() +
            (recipe.getFirstNode() + value) * ExpressionNodeLayout.size);
        if (operation.getCode() != vpiAddOp)
          return std::nullopt;
        value = ExpressionOperandView(
                    image.data() + operandOffset(recipe.getFirstOperand() +
                                                 operation.getFirstOperand()))
                    .getTarget();
      }
      if (!(value & leaf))
        return std::nullopt;
      return directory.getExpressionLeafOffset() +
             (root.getFirstLeaf() + (value & ~leaf)) *
                 ExpressionLeafLayout.size;
    };
    if (name == "$unit::computed_bound") {
      ASSERT_EQ(target & leaf, 0u);
      compoundOperand = boundOffset;
      compoundCondition = operandOffset(first);
    }
    auto offset = leafOffset(target);
    ASSERT_TRUE(offset);
    if (name == "$unit::expression_range") {
      ASSERT_EQ(node.getOperandCount(), 4u);
      uint32_t lower =
          ExpressionOperandView(image.data() + operandOffset(first + 2))
              .getTarget();
      lowerFormal = leafOffset(lower);
      upperFormal = offset;
      continue;
    }
    if (name == "$unit::lag")
      lagBound = offset;
    else if (name == "$unit::leading")
      leadingBound = offset;
    else
      compoundFormal = offset;
  }
  ASSERT_TRUE(lagBound);
  ASSERT_TRUE(leadingBound);
  ASSERT_TRUE(compoundFormal);
  ASSERT_TRUE(compoundOperand);
  ASSERT_TRUE(compoundCondition);
  ASSERT_TRUE(lowerFormal);
  ASSERT_TRUE(upperFormal);
  auto foreign = ExpressionLeafView(image.data() + *leadingBound).getTarget();
  auto rejectsImage = [&] {
    HeaderWriter(image.data())
        .setChecksum(talos_stable_image_checksum(image.data(), image.size(),
                                                 field::HeaderChecksum));
    auto corrupt = execution;
    corrupt.design_database = image.data();
    EXPECT_EQ(talos_rt_v1_design_validate(&corrupt), TALOS_RT_INVALID_DESIGN);
  };
  for (uint64_t offset : {*lagBound, *compoundFormal}) {
    auto *record = image.data() + offset;
    auto original = ExpressionLeafView(record).getTarget();
    ASSERT_NE(foreign, original);
    // Both formals have the same declared type and name. Their owners differ.
    ExpressionLeafWriter(record).setTarget(foreign);
    rejectsImage();
    ExpressionLeafWriter(record).setTarget(original);
  }
  // Changing m to n makes the two compound endpoints identical.
  auto *upperRecord = image.data() + *upperFormal;
  uint32_t originalUpper = ExpressionLeafView(upperRecord).getTarget();
  uint32_t duplicate =
      ExpressionLeafView(image.data() + *lowerFormal).getTarget();
  ASSERT_NE(originalUpper, duplicate);
  ExpressionLeafWriter(upperRecord).setTarget(duplicate);
  rejectsImage();
  ExpressionLeafWriter(upperRecord).setTarget(originalUpper);

  // An ordinary condition can be a formal, but cannot be a bound recipe.
  auto *boundRecord = image.data() + *compoundOperand;
  auto *conditionRecord = image.data() + *compoundCondition;
  auto bound = ExpressionOperandView(boundRecord).getTarget();
  auto condition = ExpressionOperandView(conditionRecord).getTarget();
  ExpressionOperandWriter(boundRecord).setTarget(condition);
  ExpressionOperandWriter(conditionRecord).setTarget(bound);
  rejectsImage();

  talos_rt_context *raw = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&execution, &raw),
            TALOS_RT_OK);
  std::unique_ptr<talos_rt_context, decltype(&talos_rt_v1_context_destroy)>
      runtime(raw, talos_rt_v1_context_destroy);
  ASSERT_EQ(talos_rt_v1_vpi_startup(raw, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(raw), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(raw), TALOS_RT_OK);
  std::vector<vpiHandle> retained;
  auto keep = [&](vpiHandle value) {
    if (value)
      retained.push_back(value);
    return value;
  };
  auto member = [&](vpiHandle owner, int selector, std::string_view name) {
    if (auto iterator = vpi_iterate(selector, owner))
      while (auto item = vpi_scan(iterator)) {
        auto *local = vpi_get_str(vpiName, keep(item));
        if (local && local == name) {
          vpi_release_handle(iterator);
          return item;
        }
      }
    return vpiHandle{};
  };
  auto units = vpi_iterate(vpiInstance, nullptr);
  ASSERT_NE(units, nullptr);
  vpiHandle unit = nullptr;
  while (auto item = vpi_scan(units))
    if (vpi_get(vpiType, keep(item)) == vpiPackage && vpi_get(vpiUnit, item))
      unit = item;
  ASSERT_NE(unit, nullptr);
  struct Bound {
    const char *formal = nullptr;
    std::optional<int> number = std::nullopt;
    bool plusOne = false;
  };
  auto check = [&](const char *name, int operation, unsigned boundOffset,
                   std::initializer_list<Bound> bounds, bool property = false,
                   vpiHandle container = nullptr) {
    SCOPED_TRACE(name);
    auto declaration =
        member(container ? container : unit,
               property ? vpiPropertyDecl : vpiSequenceDecl, name);
    ASSERT_NE(declaration, nullptr);
    auto source =
        property ? keep(vpi_handle(vpiPropertySpec, declaration)) : declaration;
    ASSERT_NE(source, nullptr);
    auto body = keep(vpi_handle(property ? vpiPropertyExpr : vpiExpr, source));
    ASSERT_NE(body, nullptr);
    EXPECT_EQ(vpi_get(vpiOpType, body), operation);
    auto iterator = vpi_iterate(vpiOperand, body);
    ASSERT_NE(iterator, nullptr);
    for (unsigned i = 0; i != boundOffset; ++i)
      ASSERT_NE(keep(vpi_scan(iterator)), nullptr);
    auto expectInteger = [](vpiHandle operand, int expected) {
      s_vpi_value value{};
      value.format = vpiIntVal;
      vpi_get_value(operand, &value);
      EXPECT_EQ(vpi_chk_error(nullptr), 0);
      EXPECT_EQ(value.value.integer, expected);
    };
    for (const auto &expected : bounds) {
      auto operand = keep(vpi_scan(iterator));
      ASSERT_NE(operand, nullptr);
      if (expected.plusOne) {
        EXPECT_EQ(vpi_get(vpiOpType, operand), vpiAddOp);
        EXPECT_EQ(vpi_handle(vpiTypespec, operand), nullptr);
        auto terms = vpi_iterate(vpiOperand, operand);
        ASSERT_NE(terms, nullptr);
        operand = keep(vpi_scan(terms));
        auto one = keep(vpi_scan(terms));
        ASSERT_NE(operand, nullptr);
        ASSERT_NE(one, nullptr);
        expectInteger(one, 1);
        EXPECT_EQ(vpi_scan(terms), nullptr);
      }
      if (expected.formal) {
        auto formal =
            member(declaration, property ? vpiPropFormalDecl : vpiSeqFormalDecl,
                   expected.formal);
        ASSERT_NE(formal, nullptr);
        EXPECT_EQ(vpi_compare_objects(operand, formal), 1);
      } else if (expected.number) {
        expectInteger(operand, *expected.number);
      } else {
        EXPECT_EQ(vpi_get(vpiConstType, operand), vpiUnboundedConst);
      }
    }
    EXPECT_EQ(vpi_scan(iterator), nullptr);
  };
  check("lag", vpiCycleDelayOp, 2, {{"n"}});
  check("leading", vpiUnaryCycleDelayOp, 1, {{"n"}});
  check("same_bounds", vpiCycleDelayOp, 2, {{"n"}});
  check("range_bounds", vpiCycleDelayOp, 2, {{"n"}, {"m"}});
  check("mixed_bounds", vpiCycleDelayOp, 2, {{nullptr, 0}, {"n"}});
  check("open_bounds", vpiCycleDelayOp, 2, {{"n"}, {}});
  check("untyped_upper", vpiCycleDelayOp, 2, {{"n"}, {"m"}});
  check("repeat_count", vpiConsecutiveRepeatOp, 1, {{"n"}});
  check("matched_count", vpiConsecutiveRepeatOp, 1, {{"n"}});
  check("goto_count", vpiGotoRepeatOp, 1, {{"n"}});
  check("repeat_range", vpiRepeatOp, 1, {{"n"}, {"m"}});
  check("next_bound", vpiNexttimeOp, 1, {{"n"}}, true);
  check("always_bounds", vpiAlwaysOp, 1, {{"n"}, {"n"}}, true);
  check("eventually_bounds", vpiEventuallyOp, 1, {{"n"}, {"m"}}, true);
  check("star_delay", vpiCycleDelayOp, 2, {{nullptr, 0}, {}});
  check("plus_delay", vpiCycleDelayOp, 2, {{nullptr, 1}, {}});
  check("star_repeat", vpiConsecutiveRepeatOp, 1, {{nullptr, 0}, {}});
  check("plus_repeat", vpiConsecutiveRepeatOp, 1, {{nullptr, 1}, {}});
  check("same_clock", vpiCycleDelayOp, 2, {{"n"}});
  char topName[] = "top";
  auto top = keep(vpi_handle_by_name(topName, nullptr));
  ASSERT_NE(top, nullptr);
  check("module_delay", vpiCycleDelayOp, 2, {{"n"}}, false, top);
  check("module_next", vpiNexttimeOp, 1, {{"n"}}, true, top);
  const Bound nPlusOne{"n", std::nullopt, true};
  const Bound mPlusOne{"m", std::nullopt, true};
  check("computed_bound", vpiCycleDelayOp, 2, {nPlusOne});
  check("equal_expression", vpiCycleDelayOp, 2, {nPlusOne});
  check("expression_range", vpiCycleDelayOp, 2, {nPlusOne, mPlusOne});
  check("expression_open", vpiCycleDelayOp, 2, {nPlusOne, {}});
  check("qualified_limit", vpiCycleDelayOp, 2, {nPlusOne, {nullptr, 20}});
  check("computed_untyped", vpiCycleDelayOp, 2, {nPlusOne});
  check("computed_always", vpiAlwaysOp, 1, {nPlusOne, nPlusOne}, true);

  auto compound = [&](const char *name) {
    auto declaration = member(unit, vpiSequenceDecl, name);
    EXPECT_NE(declaration, nullptr);
    return declaration ? keep(vpi_handle(vpiExpr, declaration)) : nullptr;
  };
  auto lastOperand = [&](vpiHandle owner) {
    vpiHandle result = nullptr;
    if (auto iterator = vpi_iterate(vpiOperand, owner))
      while (auto operand = vpi_scan(iterator))
        result = keep(operand);
    return result;
  };
  for (auto [sequence, name] :
       {std::pair{"computed_parameter", "EXTRA_DELAY"},
        std::pair{"enum_parameter", "ENUM_DELAY"},
        std::pair{"packed_parameter", "PACKED_DELAY"}}) {
    SCOPED_TRACE(sequence);
    auto parameterBody = compound(sequence);
    ASSERT_NE(parameterBody, nullptr);
    auto parameterAddition = lastOperand(parameterBody);
    ASSERT_NE(parameterAddition, nullptr);
    auto parameter = member(unit, vpiParameter, name);
    auto parameterUse = lastOperand(parameterAddition);
    ASSERT_NE(parameter, nullptr);
    ASSERT_NE(parameterUse, nullptr);
    EXPECT_EQ(vpi_compare_objects(parameterUse, parameter), 1);
  }

  for (std::string_view name : {"repeat_literal", "repeat_formal"}) {
    SCOPED_TRACE(name);
    auto declaration = member(unit, vpiSequenceDecl, name);
    ASSERT_NE(declaration, nullptr);
    auto formal = member(declaration, vpiSeqFormalDecl, "n");
    ASSERT_NE(formal, nullptr);
    auto delay = keep(vpi_handle(vpiExpr, declaration));
    ASSERT_NE(delay, nullptr);
    auto replication = lastOperand(delay);
    ASSERT_NE(replication, nullptr);
    EXPECT_EQ(vpi_get(vpiOpType, replication), vpiMultiConcatOp);
    auto operands = vpi_iterate(vpiOperand, replication);
    ASSERT_NE(operands, nullptr);
    auto count = keep(vpi_scan(operands));
    auto value = keep(vpi_scan(operands));
    ASSERT_NE(count, nullptr);
    ASSERT_NE(value, nullptr);
    EXPECT_EQ(vpi_scan(operands), nullptr);
    if (name == "repeat_literal") {
      s_vpi_value number{};
      number.format = vpiIntVal;
      vpi_get_value(count, &number);
      EXPECT_EQ(vpi_chk_error(nullptr), 0);
      EXPECT_EQ(number.value.integer, 2);
      EXPECT_EQ(vpi_compare_objects(value, formal), 1);
    } else {
      EXPECT_EQ(vpi_compare_objects(count, formal), 1);
    }
  }

  auto moduleEnum = member(top, vpiSequenceDecl, "module_enum");
  ASSERT_NE(moduleEnum, nullptr);
  auto moduleParameter = member(top, vpiParameter, "MODULE_ENUM");
  ASSERT_NE(moduleParameter, nullptr);
  auto moduleBody = keep(vpi_handle(vpiExpr, moduleEnum));
  ASSERT_NE(moduleBody, nullptr);
  auto moduleAddition = lastOperand(moduleBody);
  ASSERT_NE(moduleAddition, nullptr);
  auto moduleParameterUse = lastOperand(moduleAddition);
  ASSERT_NE(moduleParameterUse, nullptr);
  EXPECT_EQ(vpi_compare_objects(moduleParameterUse, moduleParameter), 1);

  auto contextualSequence = member(top, vpiSequenceDecl, "instance_bounds");
  ASSERT_NE(contextualSequence, nullptr);
  auto contextualBody = keep(vpi_handle(vpiExpr, contextualSequence));
  ASSERT_NE(contextualBody, nullptr);
  auto contextualOperands = vpi_iterate(vpiOperand, contextualBody);
  ASSERT_NE(contextualOperands, nullptr);
  ASSERT_NE(keep(vpi_scan(contextualOperands)), nullptr);
  ASSERT_NE(keep(vpi_scan(contextualOperands)), nullptr);
  for (char *path :
       {const_cast<char *>("top.left_i"), const_cast<char *>("top.right_i")}) {
    auto instance = keep(vpi_handle_by_name(path, nullptr));
    ASSERT_NE(instance, nullptr);
    auto effective = member(instance, vpiParameter, "K");
    ASSERT_NE(effective, nullptr);
    auto addition = keep(vpi_scan(contextualOperands));
    ASSERT_NE(addition, nullptr);
    auto occurrence = lastOperand(addition);
    ASSERT_NE(occurrence, nullptr);
    EXPECT_EQ(vpi_compare_objects(occurrence, effective), 1);
  }
  EXPECT_EQ(vpi_scan(contextualOperands), nullptr);

  auto widthBody = compound("source_width");
  ASSERT_NE(widthBody, nullptr);
  auto outerAddition = lastOperand(widthBody);
  ASSERT_NE(outerAddition, nullptr);
  auto innerAddition = lastOperand(outerAddition);
  ASSERT_NE(innerAddition, nullptr);
  EXPECT_EQ(vpi_get(vpiOpType, innerAddition), vpiAddOp);
  auto literals = vpi_iterate(vpiOperand, innerAddition);
  ASSERT_NE(literals, nullptr);
  auto fixedWidth = keep(vpi_scan(literals));
  ASSERT_NE(fixedWidth, nullptr);
  EXPECT_EQ(vpi_get(vpiSize, fixedWidth), 32);
  EXPECT_EQ(vpi_get(vpiSigned, fixedWidth), 0);
  ASSERT_NE(keep(vpi_scan(literals)), nullptr);
  EXPECT_EQ(vpi_scan(literals), nullptr);

  for (const char *name : {"selected_member", "symbolic_handoff"}) {
    SCOPED_TRACE(name);
    auto declaration = member(unit, vpiSequenceDecl, name);
    ASSERT_NE(declaration, nullptr);
    EXPECT_EQ(vpi_handle(vpiExpr, declaration), nullptr);
  }
  for (auto handle : retained)
    vpi_release_handle(handle);
}

TEST(GeneratedDesignDatabase, StatementScopes) {
  using namespace talos::reflection;
  talos::EncodedSimulationDesign encoded;
  talos_rt_execution_descriptor_v1 execution{};
  const char *profile = std::getenv("TALOS_TEST_VPI");
  ASSERT_NE(profile, nullptr);
  ASSERT_NO_FATAL_FAILURE(
      encodeSourceTimingFixture(encoded, execution, profile));
  const auto &image = encoded.designDatabase;
  HeaderView header(image.data());
  unsigned scoped = 0;
  llvm::SmallVector<uint64_t, 2> generated;
  for (uint64_t i = 0; i != header.getRelationCount(); ++i) {
    uint64_t offset = header.getRelationOffset() + i * RelationLayout.size;
    RelationView row(image.data() + offset);
    uint32_t packed = row.getTargetIndexAndTable();
    if (row.getSelector() != vpiInternalScope ||
        unpackTableIndexKind(packed) != TableKind::Statement)
      continue;
    ++scoped;
    StatementView stmt(image.data() + header.getStatementOffset() +
                       unpackTableIndex(packed) * StatementLayout.size);
    EXPECT_NE(stmt.getFlags() & TALOS_RT_DESIGN_STATEMENT_SCOPE, 0u);
    if (stmt.getFlags() & statementGeneratedScope)
      generated.push_back(offset);
  }
  EXPECT_EQ(scoped, 14u);
  ASSERT_EQ(generated.size(), 2u);
  auto rejects = [&](llvm::MutableArrayRef<uint8_t> malformed) {
    HeaderWriter(malformed.data())
        .setChecksum(talos_stable_image_checksum(
            malformed.data(), malformed.size(), field::HeaderChecksum));
    auto corrupt = execution;
    corrupt.design_database = malformed.data();
    EXPECT_EQ(talos_rt_v1_design_validate(&corrupt), TALOS_RT_INVALID_DESIGN);
  };
  std::array<RelationView, 2> edges{RelationView(image.data() + generated[0]),
                                    RelationView(image.data() + generated[1])};
  auto malformed = image;
  RelationWriter(malformed.data() + generated[0])
      .setTargetIndexAndTable(edges[1].getTargetIndexAndTable());
  rejects(malformed);

  // Swap both directions. Reciprocal rows alone cannot prove the process owner.
  std::array<uint32_t, 2> owners{};
  for (auto [i, row] : llvm::enumerate(edges))
    ASSERT_TRUE(tryPackTableIndex(
        unpackRelationSourceTable(row.getSourceKindAndTable()),
        row.getSourceIndex(), owners[i]));
  RelationWriter(malformed.data() + generated[1])
      .setTargetIndexAndTable(edges[0].getTargetIndexAndTable());
  unsigned swapped = 0;
  for (uint64_t i = 0; i != header.getRelationCount(); ++i) {
    uint64_t offset = header.getRelationOffset() + i * RelationLayout.size;
    RelationView relation(image.data() + offset);
    if (relation.getSelector() != vpiScope ||
        unpackRelationSourceTable(relation.getSourceKindAndTable()) !=
            TableKind::Statement)
      continue;
    for (unsigned side = 0; side != edges.size(); ++side)
      if (relation.getSourceIndex() ==
          unpackTableIndex(edges[side].getTargetIndexAndTable())) {
        ASSERT_EQ(relation.getTargetIndexAndTable(), owners[side]);
        RelationWriter(malformed.data() + offset)
            .setTargetIndexAndTable(owners[1 - side]);
        ++swapped;
      }
  }
  ASSERT_EQ(swapped, 2u);
  rejects(malformed);

  talos_rt_context *raw = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&execution, &raw),
            TALOS_RT_OK);
  std::unique_ptr<talos_rt_context, decltype(&talos_rt_v1_context_destroy)>
      runtime(raw, talos_rt_v1_context_destroy);
  ASSERT_EQ(talos_rt_v1_vpi_startup(raw, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(raw), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(raw), TALOS_RT_OK);
  std::vector<vpiHandle> handles;
  auto keep = [&](vpiHandle handle) {
    if (handle)
      handles.push_back(handle);
    return handle;
  };
  auto named = [&](const char *name) {
    return keep(vpi_handle_by_name(const_cast<char *>(name), nullptr));
  };
  auto checkName = [&](const char *path, vpiHandle expected,
                       vpiHandle scope = nullptr) {
    SCOPED_TRACE(path);
    auto found = keep(vpi_handle_by_name(const_cast<char *>(path), scope));
    ASSERT_NE(found, nullptr);
    EXPECT_EQ(vpi_compare_objects(found, expected), 1);
  };
  auto scan = [&](vpiHandle owner, int selector) {
    std::vector<vpiHandle> result;
    if (auto iterator = vpi_iterate(selector, owner)) {
      if (owner) {
        auto use = keep(vpi_handle(vpiUse, iterator));
        EXPECT_EQ(vpi_compare_objects(use, owner), 1);
      }
      while (auto item = vpi_scan(iterator))
        result.push_back(keep(item));
    }
    return result;
  };
  auto member = [&](llvm::ArrayRef<vpiHandle> objects, const char *name) {
    auto found = llvm::find_if(objects, [&](auto object) {
      auto local = vpi_get_str(vpiName, object);
      return local && std::string_view(local) == name;
    });
    return found == objects.end() ? nullptr : *found;
  };
  auto checkOwner = [&](vpiHandle child, vpiHandle expected) {
    auto owner = keep(vpi_handle(vpiScope, child));
    ASSERT_NE(owner, nullptr);
    EXPECT_EQ(vpi_compare_objects(owner, expected), 1);
  };
  auto top = named("top");
  ASSERT_NE(top, nullptr);
  auto scopes = scan(top, vpiInternalScope);
  auto outer = member(scopes, "outer");
  auto fork = member(scopes, "named_fork");
  ASSERT_NE(outer, nullptr);
  ASSERT_NE(fork, nullptr);
  EXPECT_EQ(vpi_get(vpiType, outer), vpiNamedBegin);
  EXPECT_EQ(vpi_get(vpiType, fork), vpiNamedFork);
  EXPECT_EQ(vpi_get(vpiJoinType, fork), vpiJoinAny);
  checkOwner(outer, top);
  checkOwner(fork, top);
  checkName("top.outer", outer);
  checkName("named_fork", fork, top);
  EXPECT_EQ(named("top.outer."), nullptr);
  EXPECT_EQ(llvm::count_if(scopes,
                           [](auto object) {
                             return vpi_get(vpiType, object) == vpiFork;
                           }),
            0);

  auto nested = scan(outer, vpiInternalScope);
  ASSERT_EQ(nested.size(), 3u);
  auto namedNested = member(nested, "nested");
  ASSERT_NE(namedNested, nullptr);
  checkOwner(namedNested, outer);
  EXPECT_STREQ(vpi_get_str(vpiFullName, namedNested), "top.outer.nested");
  checkName("top.outer.nested", namedNested);
  checkName("nested", namedNested, outer);
  auto accessible = scan(namedNested, vpiVariables);
  ASSERT_EQ(accessible.size(), 1u);
  checkName("top.outer.nested.accessible", accessible.front());
  checkName("accessible", accessible.front(), namedNested);
  auto unnamedScope = llvm::find_if(
      nested, [](auto child) { return vpi_get(vpiType, child) == vpiBegin; });
  ASSERT_NE(unnamedScope, nested.end());
  auto unnamed = *unnamedScope;
  auto action = member(nested, "action");
  ASSERT_NE(action, nullptr);
  checkOwner(action, outer);
  EXPECT_STREQ(vpi_get_str(vpiFullName, action), "top.outer.labeled.action");
  checkName("top.outer.labeled.action", action);
  checkName("labeled.action", action, outer);
  EXPECT_EQ(named("top.outer.action"), nullptr);
  EXPECT_EQ(vpi_get_str(vpiFullName, unnamed), nullptr);
  auto hidden = scan(unnamed, vpiInternalScope);
  ASSERT_EQ(hidden.size(), 1u);
  EXPECT_STREQ(vpi_get_str(vpiName, hidden.front()), "in_unnamed");
  EXPECT_EQ(vpi_get_str(vpiFullName, hidden.front()), nullptr);
  checkOwner(hidden.front(), unnamed);
  EXPECT_EQ(named("top.outer.in_unnamed"), nullptr);
  checkName("in_unnamed", hidden.front(), unnamed);

  auto worker = named("top.worker");
  ASSERT_NE(worker, nullptr);
  auto taskScopes = scan(worker, vpiInternalScope);
  ASSERT_EQ(taskScopes.size(), 1u);
  checkOwner(taskScopes.front(), worker);
  EXPECT_STREQ(vpi_get_str(vpiFullName, taskScopes.front()),
               "top.worker.in_task");
  checkName("top.worker.in_task", taskScopes.front());
  checkName("in_task", taskScopes.front(), worker);
  auto package = named("top::");
  ASSERT_NE(package, nullptr);
  auto packageWorker = member(scan(package, vpiInternalScope), "package_work");
  ASSERT_NE(packageWorker, nullptr);
  auto packageScopes = scan(packageWorker, vpiInternalScope);
  ASSERT_EQ(packageScopes.size(), 1u);
  checkName("top::package_work.package_block", packageScopes.front());
  checkName("package_work.package_block", packageScopes.front(), package);

  auto left = named("top.left");
  auto right = named("top.right");
  ASSERT_NE(left, nullptr);
  ASSERT_NE(right, nullptr);
  auto leftScopes = scan(left, vpiInternalScope);
  auto rightScopes = scan(right, vpiInternalScope);
  ASSERT_EQ(leftScopes.size(), 1u);
  ASSERT_EQ(rightScopes.size(), 1u);
  EXPECT_EQ(vpi_compare_objects(leftScopes.front(), rightScopes.front()), 0);
  for (auto [owner, scope, fullName, nestedName] :
       {std::tuple{left, leftScopes.front(), "top.left.\\same.dot ", "\\end "},
        std::tuple{right, rightScopes.front(), "top.right.\\same.dot ",
                   "nested_right"}}) {
    EXPECT_STREQ(vpi_get_str(vpiName, scope), "same.dot");
    EXPECT_STREQ(vpi_get_str(vpiFullName, scope), fullName);
    checkOwner(scope, owner);
    auto children = scan(scope, vpiInternalScope);
    ASSERT_EQ(children.size(), 1u);
    EXPECT_STREQ(vpi_get_str(vpiName, children.front()),
                 owner == left ? "end" : "nested_right");
    auto composed = std::string(fullName) + "." + nestedName;
    EXPECT_STREQ(vpi_get_str(vpiFullName, children.front()), composed.c_str());
    checkOwner(children.front(), scope);
    checkName(fullName, scope);
    checkName(composed.c_str(), children.front());
    checkName(nestedName, children.front(), scope);
    checkName((std::string("$root.") + composed).c_str(), children.front());
  }

  vpiHandle unit = nullptr;
  for (auto root : scan(nullptr, vpiInstance))
    if (vpi_get(vpiType, root) == vpiPackage && vpi_get(vpiUnit, root))
      unit = root;
  ASSERT_NE(unit, nullptr);
  auto unitWorker = member(scan(unit, vpiInternalScope), "unit_work");
  ASSERT_NE(unitWorker, nullptr);
  auto unitScopes = scan(unitWorker, vpiInternalScope);
  ASSERT_EQ(unitScopes.size(), 1u);
  EXPECT_STREQ(vpi_get_str(vpiFullName, unitScopes.front()),
               "$unit::unit_work.unit_block");
  checkOwner(unitScopes.front(), unitWorker);
  auto unitChildren = scan(unitScopes.front(), vpiInternalScope);
  ASSERT_EQ(unitChildren.size(), 1u);
  EXPECT_EQ(named("$unit::unit_work.unit_block"), nullptr);
  char unitBlock[] = "unit_block";
  char unitInner[] = "unit_inner";
  EXPECT_EQ(vpi_handle_by_name(unitBlock, unitWorker), nullptr);
  EXPECT_EQ(vpi_handle_by_name(unitInner, unitScopes.front()), nullptr);
  for (auto handle : handles)
    vpi_release_handle(handle);
  runtime.reset();

  for (std::string_view protectedName : {"outer", "labeled", "in_unnamed"}) {
    SCOPED_TRACE(protectedName);
    talos::EncodedSimulationDesign protectedImage;
    talos_rt_execution_descriptor_v1 protectedDesign{};
    ASSERT_NO_FATAL_FAILURE(encodeSourceTimingFixture(
        protectedImage, protectedDesign, profile, protectedName));
    ASSERT_EQ(talos_rt_v1_context_create_for_design(&protectedDesign, &raw),
              TALOS_RT_OK);
    std::unique_ptr<talos_rt_context, decltype(&talos_rt_v1_context_destroy)>
        protectedRuntime(raw, talos_rt_v1_context_destroy);
    ASSERT_EQ(talos_rt_v1_vpi_startup(raw, nullptr, 0), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_end_compile(raw), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_start_simulation(raw), TALOS_RT_OK);
    handles.clear();
    auto protectedBase = named("top.outer");
    ASSERT_NE(protectedBase, nullptr);
    if (protectedName == "in_unnamed") {
      auto children = scan(protectedBase, vpiInternalScope);
      auto foundUnnamed = llvm::find_if(children, [](auto child) {
        return vpi_get(vpiType, child) == vpiBegin;
      });
      ASSERT_NE(foundUnnamed, children.end());
      char missing[] = "in_unnamed.missing";
      EXPECT_EQ(vpi_handle_by_name(missing, *foundUnnamed), nullptr);
      EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
    } else {
      EXPECT_EQ(named("top.outer.labeled.action"), nullptr);
      EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
      char relative[] = "labeled.action";
      EXPECT_EQ(vpi_handle_by_name(relative, protectedBase), nullptr);
      EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
      char missing[] = "labeled.missing";
      EXPECT_EQ(vpi_handle_by_name(missing, protectedBase), nullptr);
      EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
      if (protectedName == "labeled") {
        char unaffected[] = "nested";
        EXPECT_NE(keep(vpi_handle_by_name(unaffected, protectedBase)), nullptr);
        EXPECT_EQ(vpi_chk_error(nullptr), 0);
      }
    }
    for (auto handle : handles)
      vpi_release_handle(handle);
  }
}

TEST(GeneratedDesignDatabase, ForkJoinTypes) {
  using namespace talos::reflection;
  talos::EncodedSimulationDesign encoded;
  talos_rt_execution_descriptor_v1 execution{};
  const char *profile = std::getenv("TALOS_TEST_VPI");
  ASSERT_NE(profile, nullptr);
  ASSERT_NO_FATAL_FAILURE(
      encodeSourceTimingFixture(encoded, execution, profile));
  const auto &image = encoded.designDatabase;
  HeaderView header(image.data());
  SemanticDirectoryView directory(image.data() + header.getReserved());
  for (uint64_t i = 0; i != directory.getFixedPropertyCount(); ++i) {
    FixedPropertyView property(image.data() +
                               directory.getFixedPropertyOffset() +
                               i * FixedPropertyLayout.size);
    EXPECT_NE(property.getSelector(), vpiJoinType);
  }
  std::array<unsigned, 4> packedCounts{};
  uint64_t beginOffset = 0;
  auto legacyImage = image;
  for (uint64_t i = 0; i != header.getStatementCount(); ++i) {
    uint64_t offset = header.getStatementOffset() + i * StatementLayout.size;
    StatementView stmt(image.data() + offset);
    uint16_t code = statementJoinTypeCode(stmt.getFlags());
    if (stmt.getVPIKind() == vpiFork || stmt.getVPIKind() == vpiNamedFork) {
      ++packedCounts[code];
      StatementWriter(legacyImage.data() + offset)
          .setFlags(stmt.getFlags() & ~statementJoinTypeMask);
    } else {
      EXPECT_EQ(code, 0u);
      if (stmt.getVPIKind() == vpiBegin)
        beginOffset = offset;
    }
  }
  EXPECT_EQ(packedCounts, (std::array<unsigned, 4>{0, 2, 2, 2}));
  ASSERT_NE(beginOffset, 0u);
  auto descriptorFor = [&](llvm::MutableArrayRef<uint8_t> bytes) {
    HeaderWriter(bytes.data())
        .setChecksum(talos_stable_image_checksum(bytes.data(), bytes.size(),
                                                 field::HeaderChecksum));
    auto descriptor = execution;
    descriptor.design_database = bytes.data();
    return descriptor;
  };
  auto malformed = image;
  StatementWriter(malformed.data() + beginOffset)
      .setFlags(StatementView(image.data() + beginOffset).getFlags() |
                encodeStatementJoinType(vpiJoinNone));
  auto invalid = descriptorFor(malformed);
  EXPECT_EQ(talos_rt_v1_design_validate(&invalid), TALOS_RT_INVALID_DESIGN);

  auto check = [](const talos_rt_execution_descriptor_v1 &descriptor,
                  bool legacy) {
    talos_rt_context *raw = nullptr;
    ASSERT_EQ(talos_rt_v1_context_create_for_design(&descriptor, &raw),
              TALOS_RT_OK);
    std::unique_ptr<talos_rt_context, decltype(&talos_rt_v1_context_destroy)>
        runtime(raw, talos_rt_v1_context_destroy);
    ASSERT_EQ(talos_rt_v1_vpi_startup(raw, nullptr, 0), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_end_compile(raw), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_start_simulation(raw), TALOS_RT_OK);
    char name[] = "top.run";
    auto task = vpi_handle_by_name(name, nullptr);
    ASSERT_NE(task, nullptr);
    auto body = vpi_handle(vpiStmt, task);
    ASSERT_NE(body, nullptr);
    auto statements = vpi_iterate(vpiStmt, body);
    ASSERT_NE(statements, nullptr);
    for (auto [kind, join] :
         {std::pair{vpiNamedFork, vpiJoin}, std::pair{vpiFork, vpiJoinAny},
          std::pair{vpiNamedFork, vpiJoinNone}, std::pair{vpiFork, vpiJoin},
          std::pair{vpiNamedFork, vpiJoinAny},
          std::pair{vpiFork, vpiJoinNone}}) {
      auto fork = vpi_scan(statements);
      ASSERT_NE(fork, nullptr);
      EXPECT_EQ(vpi_get(vpiType, fork), kind);
      EXPECT_EQ(vpi_get(vpiJoinType, fork), legacy ? vpiUndefined : join);
      EXPECT_EQ(vpi_chk_error(nullptr), legacy ? vpiNotice : 0);
      vpi_release_handle(fork);
    }
    auto sequential = vpi_scan(statements);
    ASSERT_NE(sequential, nullptr);
    EXPECT_EQ(vpi_get(vpiType, sequential), vpiBegin);
    EXPECT_EQ(vpi_scan(statements), nullptr);
    for (auto handle : {sequential, body, task})
      vpi_release_handle(handle);
  };
  ASSERT_NO_FATAL_FAILURE(check(execution, false));
  auto legacy = descriptorFor(legacyImage);
  ASSERT_NO_FATAL_FAILURE(check(legacy, true));
}

TEST(GeneratedDesignDatabase, ProceduralImports) {
  using namespace talos::reflection;
  talos::EncodedSimulationDesign encoded;
  talos_rt_execution_descriptor_v1 execution{};
  const char *profile = std::getenv("TALOS_TEST_VPI");
  ASSERT_NE(profile, nullptr);
  ASSERT_NO_FATAL_FAILURE(
      encodeSourceTimingFixture(encoded, execution, profile));
  const auto &image = encoded.designDatabase;
  HeaderView header(image.data());
  unsigned imports = 0;
  uint64_t statementOffset = 0;
  for (uint64_t i = 0; i != header.getRelationCount(); ++i) {
    RelationView row(image.data() + header.getRelationOffset() +
                     i * RelationLayout.size);
    if (row.getSelector() != vpiImport)
      continue;
    ++imports;
    ASSERT_EQ(unpackRelationSourceTable(row.getSourceKindAndTable()),
              TableKind::Statement);
    ASSERT_LT(row.getSourceIndex(), header.getStatementCount());
    uint64_t offset = header.getStatementOffset() +
                      row.getSourceIndex() * StatementLayout.size;
    StatementView statement(image.data() + offset);
    EXPECT_NE(statement.getFlags() & TALOS_RT_DESIGN_STATEMENT_SCOPE, 0u);
    if (statement.getVPIKind() == vpiBegin && !statementOffset)
      statementOffset = offset;
  }
  EXPECT_EQ(imports, 6u);
  ASSERT_NE(statementOffset, 0u);
  auto malformed = image;
  StatementView statement(malformed.data() + statementOffset);
  StatementWriter(malformed.data() + statementOffset)
      .setFlags(statement.getFlags() & ~TALOS_RT_DESIGN_STATEMENT_SCOPE);
  HeaderWriter(malformed.data())
      .setChecksum(talos_stable_image_checksum(
          malformed.data(), malformed.size(), field::HeaderChecksum));
  auto corrupt = execution;
  corrupt.design_database = malformed.data();
  EXPECT_EQ(talos_rt_v1_design_validate(&corrupt), TALOS_RT_INVALID_DESIGN);

  talos_rt_context *raw = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&execution, &raw),
            TALOS_RT_OK);
  std::unique_ptr<talos_rt_context, decltype(&talos_rt_v1_context_destroy)>
      runtime(raw, talos_rt_v1_context_destroy);
  ASSERT_EQ(talos_rt_v1_vpi_startup(raw, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(raw), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(raw), TALOS_RT_OK);
  std::vector<vpiHandle> handles;
  auto keep = [&](vpiHandle handle) {
    if (handle)
      handles.push_back(handle);
    return handle;
  };
  auto named = [&](const char *name) {
    return keep(vpi_handle_by_name(const_cast<char *>(name), nullptr));
  };
  auto scan = [&](vpiHandle owner, int selector) {
    std::vector<vpiHandle> result;
    if (auto iterator = vpi_iterate(selector, owner)) {
      auto use = keep(vpi_handle(vpiUse, iterator));
      EXPECT_EQ(vpi_compare_objects(use, owner), 1);
      while (auto item = vpi_scan(iterator))
        result.push_back(keep(item));
    }
    return result;
  };
  auto firstPackage = named("first_origin::");
  ASSERT_NE(firstPackage, nullptr);
  auto aliases = scan(firstPackage, vpiTypedef);
  ASSERT_EQ(aliases.size(), 1u);
  auto enumValues = scan(aliases.front(), vpiEnumConst);
  ASSERT_EQ(enumValues.size(), 1u);
  EXPECT_STREQ(vpi_get_str(vpiName, enumValues.front()), "READY");
  auto checkImports = [&](vpiHandle owner, llvm::ArrayRef<vpiHandle> expected) {
    auto retained = scan(owner, vpiImport);
    ASSERT_EQ(retained.size(), expected.size());
    for (auto [actual, original] : llvm::zip_equal(retained, expected)) {
      ASSERT_NE(original, nullptr);
      EXPECT_EQ(vpi_compare_objects(actual, original), 1);
      auto local = vpi_get_str(vpiName, actual);
      ASSERT_NE(local, nullptr);
      std::string localName(local);
      EXPECT_EQ(vpi_handle_by_name(localName.data(), owner), nullptr);
    }
  };
  auto top = named("top");
  ASSERT_NE(top, nullptr);
  auto processes = scan(top, vpiProcess);
  ASSERT_EQ(processes.size(), 1u);
  auto outer = keep(vpi_handle(vpiStmt, processes.front()));
  ASSERT_NE(outer, nullptr);
  EXPECT_EQ(vpi_get(vpiType, outer), vpiNamedBegin);
  EXPECT_STREQ(vpi_get_str(vpiName, outer), "outer");
  auto blocks = scan(outer, vpiStmt);
  ASSERT_EQ(blocks.size(), 5u);
  EXPECT_EQ(vpi_get(vpiType, blocks[0]), vpiBegin);
  EXPECT_EQ(vpi_get(vpiType, blocks[1]), vpiBegin);
  EXPECT_EQ(vpi_get(vpiType, blocks[2]), vpiNamedFork);
  EXPECT_EQ(vpi_get(vpiType, blocks[3]), vpiFork);
  EXPECT_EQ(vpi_get(vpiType, blocks[4]), vpiBegin);
  EXPECT_EQ(vpi_compare_objects(blocks[0], blocks[1]), 0);
  checkImports(top, {});
  checkImports(outer, {named("ancestor::inherited_value")});
  checkImports(blocks[0], {enumValues.front(), named("first_origin::same")});
  checkImports(blocks[1], {named("second_origin::same")});
  checkImports(blocks[2], {named("fork_origin::named_value")});
  checkImports(blocks[3], {named("fork_origin::unnamed_value")});
  checkImports(blocks[4], {});
  for (auto [index, block] : llvm::enumerate(blocks)) {
    auto statements = scan(block, vpiStmt);
    ASSERT_EQ(statements.size(), 1u);
    auto scope = keep(vpi_handle(vpiScope, statements.front()));
    ASSERT_NE(scope, nullptr);
    // The final begin has no declaration. Its child belongs to outer.
    EXPECT_EQ(vpi_compare_objects(scope, index == 4 ? outer : block), 1);
  }
  for (auto handle : handles)
    vpi_release_handle(handle);
}

TEST(GeneratedDesignDatabase, CompilationUnitDirectives) {
  using namespace talos::reflection;
  talos::EncodedSimulationDesign encoded;
  talos_rt_execution_descriptor_v1 execution{};
  const char *profile = std::getenv("TALOS_TEST_VPI");
  ASSERT_NE(profile, nullptr);
  bool joined = std::string_view(profile) == "full";
  ASSERT_NO_FATAL_FAILURE(
      encodeSourceTimingFixture(encoded, execution, profile));

  const auto &image = encoded.designDatabase;
  HeaderView header(image.data());
  SemanticDirectoryView directory(image.data() + header.getReserved());
  uint64_t pullUp = 0;
  for (uint64_t i = 0; i != directory.getDefinitionCount(); ++i) {
    uint64_t offset =
        directory.getDefinitionOffset() + i * DefinitionLayout.size;
    DefinitionView definition(image.data() + offset);
    const char *name = reinterpret_cast<const char *>(
        image.data() + header.getStringOffset() + definition.getName());
    if (std::string_view(name) != "pull_up")
      continue;
    EXPECT_EQ(pullUp, 0u);
    pullUp = offset;
    EXPECT_EQ(definitionDefaultNetType(definition.getFlags()), vpiTri0);
    EXPECT_EQ(definitionUnconnectedDrive(definition.getFlags()), vpiPull1);
  }
  ASSERT_NE(pullUp, 0u);
  for (uint64_t i = 0; i != directory.getFixedPropertyCount(); ++i) {
    FixedPropertyView property(image.data() +
                               directory.getFixedPropertyOffset() +
                               i * FixedPropertyLayout.size);
    EXPECT_NE(property.getSelector(), vpiUnconnDrive);
    if (property.getSelector() == vpiDefNetType)
      EXPECT_EQ(unpackTableIndexKind(property.getSourceIndexAndTable()),
                TableKind::StaticObject);
  }
  for (auto [flags, expected] :
       {std::pair{uint16_t(0), TALOS_RT_OK},
        std::pair{encodeDefinitionDirectives(vpiSupply1, vpiPull1),
                  TALOS_RT_INVALID_DESIGN},
        std::pair{uint16_t(0x40), TALOS_RT_INVALID_DESIGN}}) {
    auto mutated = image;
    DefinitionWriter(mutated.data() + pullUp).setFlags(flags);
    HeaderWriter(mutated.data())
        .setChecksum(talos_stable_image_checksum(mutated.data(), mutated.size(),
                                                 field::HeaderChecksum));
    auto descriptor = execution;
    descriptor.design_database = mutated.data();
    EXPECT_EQ(talos_rt_v1_design_validate(&descriptor), expected);
    if (expected != TALOS_RT_OK)
      continue;
    talos_rt_context *legacy = nullptr;
    ASSERT_EQ(talos_rt_v1_context_create_for_design(&descriptor, &legacy),
              TALOS_RT_OK);
    std::unique_ptr<talos_rt_context, decltype(&talos_rt_v1_context_destroy)>
        guard(legacy, talos_rt_v1_context_destroy);
    ASSERT_EQ(talos_rt_v1_vpi_startup(legacy, nullptr, 0), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_end_compile(legacy), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_vpi_start_simulation(legacy), TALOS_RT_OK);
    char name[] = "top.up_a";
    auto instance = vpi_handle_by_name(name, nullptr);
    ASSERT_NE(instance, nullptr);
    EXPECT_EQ(vpi_get(vpiDefNetType, instance), vpiUndefined);
    EXPECT_EQ(vpi_get(vpiUnconnDrive, instance), vpiUndefined);
    vpi_release_handle(instance);
  }

  talos_rt_context *raw = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&execution, &raw),
            TALOS_RT_OK);
  std::unique_ptr<talos_rt_context, decltype(&talos_rt_v1_context_destroy)>
      guard(raw, talos_rt_v1_context_destroy);
  ASSERT_EQ(talos_rt_v1_vpi_startup(raw, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(raw), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(raw), TALOS_RT_OK);
  auto check = [](const char *name, int netType, int drive) {
    SCOPED_TRACE(name);
    vpiHandle object = vpi_handle_by_name(const_cast<char *>(name), nullptr);
    ASSERT_NE(object, nullptr);
    EXPECT_EQ(vpi_get(vpiDefNetType, object), netType);
    EXPECT_EQ(vpi_chk_error(nullptr), 0);
    EXPECT_EQ(vpi_get(vpiUnconnDrive, object), drive);
    EXPECT_EQ(vpi_chk_error(nullptr), 0);
    vpi_release_handle(object);
  };
  check("first_package::", vpiTri1, vpiHighZ);
  check("file_start::", joined ? vpiTri1 : vpiWire, vpiHighZ);
  check("explicit_only::", vpiNone, vpiHighZ);
  check("top", vpiWire, vpiHighZ);
  check("top.first", vpiTri1, vpiPull0);
  check("top.up_a", vpiTri0, vpiPull1);
  check("top.up_b", vpiTri0, vpiPull1);
  check("top.io", vpiNone, vpiPull0);
  check("top.p", vpiNone, vpiPull0);
  check("top.no", vpiNone, vpiHighZ);

  vpiHandle instances = vpi_iterate(vpiInstance, nullptr);
  ASSERT_NE(instances, nullptr);
  unsigned units = 0;
  while (vpiHandle instance = vpi_scan(instances)) {
    if (vpi_get(vpiType, instance) == vpiPackage &&
        vpi_get(vpiUnit, instance)) {
      ++units;
      EXPECT_EQ(vpi_get(vpiDefNetType, instance), vpiUndefined);
      EXPECT_EQ(vpi_get(vpiUnconnDrive, instance), vpiHighZ);
      EXPECT_EQ(vpi_chk_error(nullptr), 0);
    }
    vpi_release_handle(instance);
  }
  EXPECT_EQ(units, joined ? 1u : 2u);
}

TEST(GeneratedDesignDatabase, CompilationUnitTimeScale) {
  talos::EncodedSimulationDesign encoded;
  talos_rt_execution_descriptor_v1 execution{};
  ASSERT_NO_FATAL_FAILURE(encodeSourceTimingFixture(encoded, execution, "read"));
  const bool explicitUnit = std::getenv("TALOS_TEST_EXPLICIT_UNIT_TIME");
  const int32_t designPrecision = explicitUnit ? -15 : -12;
  const talos_rt_dpi_scope_v1 scopes[] = {
      {0, UINT64_MAX, "$root", 5, designPrecision, designPrecision, 0},
      {1, 0, "top", 3, -8, -10, 0},
      {2, 1, "top.child", 9, -8, -11, 0},
      {3, 1, "top.finer_interface", 19, -9, -12, 0},
  };
  execution.dpi_scopes = scopes;
  execution.dpi_scope_count = std::size(scopes);
  execution.dpi_time_precision = designPrecision;
  talos_rt_context *raw = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&execution, &raw), TALOS_RT_OK);
  std::unique_ptr<talos_rt_context, decltype(&talos_rt_v1_context_destroy)>
      runtime(raw, talos_rt_v1_context_destroy);
  ASSERT_EQ(talos_rt_v1_vpi_startup(raw, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(raw), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(raw), TALOS_RT_OK);

  unsigned unitCount = 0;
  vpiHandle instances = vpi_iterate(vpiInstance, nullptr);
  ASSERT_NE(instances, nullptr);
  while (vpiHandle instance = vpi_scan(instances)) {
    if (vpi_get(vpiType, instance) == vpiPackage && vpi_get(vpiUnit, instance)) {
      ++unitCount;
      EXPECT_EQ(vpi_get(vpiTimeUnit, instance), explicitUnit ? -7 : -9);
      EXPECT_EQ(vpi_get(vpiTimePrecision, instance), explicitUnit ? -15 : -9);
    }
    vpi_release_handle(instance);
  }
  EXPECT_EQ(unitCount, 1u);
  // The child module determines both properties (37.10 detail 7).
  EXPECT_EQ(vpi_get(vpiTimeUnit, nullptr), -11);
  EXPECT_EQ(vpi_get(vpiTimePrecision, nullptr), -11);
}

TEST(GeneratedDesignDatabase, TimingCheckRelations) {
  using namespace talos::reflection;
  talos::EncodedSimulationDesign encoded;
  talos_rt_execution_descriptor_v1 execution{};
  const char *profile = std::getenv("TALOS_TEST_VPI");
  ASSERT_NE(profile, nullptr);
  const bool maximum = std::string_view(profile) == "full";
  const bool annotated = std::getenv("TALOS_TEST_ANNOTATED") != nullptr;
  const bool repair = std::getenv("TALOS_TEST_REPAIRED") != nullptr;
  ASSERT_NO_FATAL_FAILURE(
      encodeSourceTimingFixture(encoded, execution, profile));
  const talos_rt_dpi_scope_v1 scopes[] = {
      {0, UINT64_MAX, "$root", 5, -12, -12, 0},
      {1, 0, "top", 3, -9, -12, 0},
  };
  execution.dpi_scopes = scopes;
  execution.dpi_scope_count = std::size(scopes);
  execution.dpi_time_precision = -12;

  const auto &image = encoded.designDatabase;
  HeaderView header(image.data());
  SemanticDirectoryView directory(image.data() + header.getReserved());
  unsigned checks = 0, terms = 0, distinctBanks = 0;
  uint64_t wrongRole = 0;
  uint32_t dataRole = UINT32_MAX;
  for (uint64_t index = 0; index != directory.getStaticObjectCount(); ++index) {
    StaticObjectView object(image.data() + directory.getStaticObjectOffset() +
                            index * StaticObjectLayout.size);
    if (object.getVPIKind() == vpiTchk || object.getVPIKind() == vpiTchkTerm) {
      EXPECT_EQ(object.getName(), 0u);
      checks += object.getVPIKind() == vpiTchk;
      terms += object.getVPIKind() == vpiTchkTerm;
    }
  }
  for (uint64_t i = 0; i != directory.getFrozenValueCount(); ++i) {
    FrozenValueView value(image.data() + directory.getFrozenValueOffset() +
                          i * FrozenValueLayout.size);
    if (isVPITimingCheckLimits(value.getKindAndFlags()) &&
        (value.getKindAndFlags() & timingCheckActiveMask)) {
      EXPECT_EQ(value.getPayloadSize(), 3u * value.getBitWidth() / 8);
      ++distinctBanks;
    }
  }
  EXPECT_EQ(checks, repair ? 9u : 8u);
  EXPECT_EQ(terms, repair ? 15u : 13u);
  EXPECT_EQ(distinctBanks, 2u);
  for (uint64_t i = 0; i != header.getRelationCount(); ++i) {
    uint64_t offset = header.getRelationOffset() + i * RelationLayout.size;
    RelationView relation(image.data() + offset);
    if (!wrongRole && relation.getSelector() == vpiTchkRefTerm)
      wrongRole = offset;
    if (dataRole == UINT32_MAX && relation.getSelector() == vpiTchkDataTerm)
      dataRole = relation.getTargetIndexAndTable();
  }
  ASSERT_NE(wrongRole, 0u);
  ASSERT_NE(dataRole, UINT32_MAX);
  auto malformed = image;
  RelationWriter(malformed.data() + wrongRole).setTargetIndexAndTable(dataRole);
  HeaderWriter(malformed.data())
      .setChecksum(talos_stable_image_checksum(
          malformed.data(), malformed.size(), field::HeaderChecksum));
  auto invalid = execution;
  invalid.design_database = malformed.data();
  EXPECT_EQ(talos_rt_v1_design_validate(&invalid), TALOS_RT_INVALID_DESIGN);

  talos_rt_context *raw = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&execution, &raw),
            TALOS_RT_OK);
  std::unique_ptr<talos_rt_context, decltype(&talos_rt_v1_context_destroy)>
      guard(raw, talos_rt_v1_context_destroy);
  ASSERT_EQ(talos_rt_v1_vpi_startup(raw, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(raw), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(raw), TALOS_RT_OK);
  auto members = [](int selector, vpiHandle scope) {
    std::vector<vpiHandle> result;
    if (auto iterator = vpi_iterate(selector, scope))
      while (auto member = vpi_scan(iterator))
        result.push_back(member);
    return result;
  };
  auto equal = [](vpiHandle left, vpiHandle right) {
    ASSERT_NE(left, nullptr);
    ASSERT_NE(right, nullptr);
    EXPECT_EQ(vpi_compare_objects(left, right), 1);
  };
  auto read = [](vpiHandle object, int format, int limitCount, bool mtm,
                 mlir::ArrayRef<int64_t> expected) {
    std::array<s_vpi_time, 7> times{};
    for (auto &time : times)
      time.type = -999;
    s_vpi_delay query{};
    query.da = times.data();
    query.no_of_delays = limitCount;
    query.mtm_flag = mtm;
    query.time_type = format;
    vpi_get_delays(object, &query);
    ASSERT_EQ(vpi_chk_error(nullptr), 0);
    for (size_t i = 0; i != expected.size(); ++i) {
      EXPECT_EQ(times[i].type, format) << i;
      if (format == vpiScaledRealTime)
        EXPECT_DOUBLE_EQ(times[i].real,
                         static_cast<double>(expected[i]) / 1000);
      else {
        uint64_t bits = (uint64_t{times[i].high} << 32) | times[i].low;
        EXPECT_EQ(static_cast<int64_t>(bits), expected[i]) << i;
      }
    }
    for (size_t i = expected.size(); i != times.size(); ++i)
      EXPECT_EQ(times[i].type, -999);
  };
  auto unavailableCorners = [](vpiHandle object) {
    std::array<s_vpi_time, 3> times{};
    s_vpi_delay query{};
    query.da = times.data();
    query.no_of_delays = 1;
    query.time_type = vpiSimTime;
    query.mtm_flag = true;
    vpi_get_delays(object, &query);
    EXPECT_EQ(vpi_chk_error(nullptr), vpiNotice);
    for (auto &time : times)
      EXPECT_EQ(time.type, 0);
  };

  char topName[] = "top";
  auto module = vpi_handle_by_name(topName, nullptr);
  ASSERT_NE(module, nullptr);
  auto objects = members(vpiTchk, module);
  ASSERT_EQ(objects.size(), repair ? 9u : 8u);
  for (auto check : objects) {
    int type = vpi_get(vpiTchkType, check);
    ASSERT_TRUE(vpiTimingCheckLayout(type));
    auto ref = vpi_handle(vpiTchkRefTerm, check);
    auto data = vpi_handle(vpiTchkDataTerm, check);
    auto notifier = vpi_handle(vpiTchkNotifier, check);
    auto owner = vpi_handle(vpiModule, check);
    equal(owner, module);
    vpi_release_handle(owner);
    ASSERT_NE(ref, nullptr);
    int refEdge = vpi_get(vpiEdge, ref);
    EXPECT_EQ(refEdge,
              type == vpiHold ? (vpiEdge01 | vpiEdgex1)
              : type == vpiPeriod || (type == vpiWidth && refEdge == vpiNegedge)
                  ? vpiNegedge
                  : vpiPosedge);
    bool repaired = false;
    for (auto term : {ref, data}) {
      if (!term)
        continue;
      auto parent = vpi_handle(vpiTchk, term);
      equal(parent, check);
      vpi_release_handle(parent);
      auto signal = vpi_handle(vpiExpr, term);
      ASSERT_NE(signal, nullptr);
      if (repair && type == vpiSetupHold && term == ref) {
        const char *name = vpi_get_str(vpiName, signal);
        ASSERT_NE(name, nullptr);
        repaired = std::string_view(name) == "nd";
      }
      auto uses = members(vpiTchkTerm, signal);
      EXPECT_TRUE(std::any_of(uses.begin(), uses.end(), [&](vpiHandle use) {
        return vpi_compare_objects(use, term) == 1;
      }));
      for (auto use : uses)
        vpi_release_handle(use);
      vpi_release_handle(signal);
    }
    auto args = members(vpiExpr, check);
    auto limit = vpi_handle(vpiDelay, check);
    if (type == vpiTimeskew) {
      ASSERT_NE(notifier, nullptr);
      EXPECT_STREQ(vpi_get_str(vpiName, notifier), "ntf");
      EXPECT_EQ(limit, nullptr);
      EXPECT_TRUE(args.empty());
      read(check, vpiSimTime, 1, false, {1000});
    } else {
      ASSERT_NE(limit, nullptr);
      bool checkWidthThreshold = type == vpiWidth && refEdge == vpiPosedge;
      bool twoLimits = type == vpiSetupHold || type == vpiNoChange;
      bool hasData = type == vpiSetup || type == vpiHold ||
                     type == vpiSetupHold || type == vpiNoChange;
      EXPECT_EQ(data != nullptr, hasData);
      EXPECT_EQ(notifier != nullptr, type == vpiSetup || checkWidthThreshold);
      unsigned limitStart = hasData ? 2 : 1;
      ASSERT_EQ(args.size(), limitStart + (twoLimits ? 2 : 1) +
                                 (notifier ? 1 : 0) +
                                 unsigned(checkWidthThreshold) +
                                 (type == vpiSetupHold && !repaired ? 2 : 0));
      equal(args[type == vpiSetup ? 1 : 0], ref);
      if (data)
        equal(args[type == vpiSetup ? 0 : 1], data);
      if (twoLimits) {
        EXPECT_EQ(vpi_get(vpiOpType, limit), vpiListOp);
        auto operands = members(vpiOperand, limit);
        ASSERT_EQ(operands.size(), 2u);
        equal(operands[0], args[limitStart]);
        equal(operands[1], args[limitStart + 1]);
        for (auto operand : operands)
          vpi_release_handle(operand);
      } else {
        equal(limit, args[limitStart]);
      }
      if (notifier)
        equal(notifier, args.back());
      switch (type) {
      case vpiSetup:
        EXPECT_EQ(vpi_get(vpiOpType, limit), vpiMinTypMaxOp);
        if (annotated) {
          read(check, vpiSimTime, 1, false, {10000});
          read(check, vpiSimTime, 1, true, {9000, 10000, 11000});
        } else {
          read(check, vpiSimTime, 1, true, {2000, 3000, 4000});
          read(check, vpiSimTime, 1, false, {maximum ? 4000 : 3000});
        }
        break;
      case vpiHold: {
        auto condition = vpi_handle(vpiCondition, data);
        ASSERT_NE(condition, nullptr);
        EXPECT_STREQ(vpi_get_str(vpiName, condition), "en");
        vpi_release_handle(condition);
        read(check, vpiSimTime, 1, true, {5000, 5000, 5000});
        break;
      }
      case vpiWidth:
        read(check, vpiSimTime, 1, false, {checkWidthThreshold ? 7000 : 8000});
        if (checkWidthThreshold) {
          s_vpi_value threshold{};
          threshold.format = vpiIntVal;
          vpi_get_value(args[2], &threshold);
          EXPECT_EQ(threshold.value.integer, 1);
        }
        break;
      case vpiSetupHold:
        EXPECT_EQ(vpi_handle(vpiCondition, ref), nullptr);
        if (repaired) {
          s_vpi_value authored{};
          authored.format = vpiRealVal;
          vpi_get_value(args[2], &authored);
          EXPECT_DOUBLE_EQ(authored.value.real, -0.5);
          read(check, vpiSimTime, 2, false, {0, 2500});
        } else {
          EXPECT_EQ(vpi_get(vpiType, args[4]), vpiConstant);
          EXPECT_EQ(vpi_get(vpiType, args[5]), vpiConstant);
          read(check, vpiSimTime, 2, false, {maximum ? 0 : -250, 2000});
          read(check, vpiScaledRealTime, 2, false, {maximum ? 0 : -250, 2000});
        }
        break;
      case vpiPeriod:
        read(check, vpiSimTime, 1, false, {6000});
        unavailableCorners(check);
        break;
      case vpiNoChange:
        read(check, vpiScaledRealTime, 2, true,
             {-3000, -2000, -1000, 0, 1000, 2000});
        break;
      }
    }
    for (auto arg : args)
      vpi_release_handle(arg);
    for (auto object : {limit, notifier, data, ref, check})
      if (object)
        vpi_release_handle(object);
  }
  vpi_release_handle(module);
}

TEST(GeneratedDesignDatabase, TimingCheckSDFOrder) {
  using namespace talos::reflection;
  talos::EncodedSimulationDesign encoded;
  talos_rt_execution_descriptor_v1 execution{};
  const char *corner = std::getenv("TALOS_TEST_CORNER");
  ASSERT_NE(corner, nullptr);
  unsigned selected = std::string_view(corner) == "min"   ? 0
                      : std::string_view(corner) == "typ" ? 1
                                                          : 2;
  ASSERT_NO_FATAL_FAILURE(encodeSourceTimingFixture(
      encoded, execution, selected == 0 ? "read" : "full"));

  const auto &image = encoded.designDatabase;
  HeaderView header(image.data());
  SemanticDirectoryView directory(image.data() + header.getReserved());
  unsigned invariant = 0, distinct = 0;
  for (uint64_t index = 0; index != directory.getFrozenValueCount(); ++index) {
    FrozenValueView record(image.data() + directory.getFrozenValueOffset() +
                           index * FrozenValueLayout.size);
    uint32_t flags = record.getKindAndFlags();
    if (!isVPITimingCheckLimits(flags))
      continue;
    if (flags & timingCheckLimitsInvariant) {
      ++invariant;
      EXPECT_EQ(record.getPayloadSize(), 8u);
    }
    if (flags & timingCheckActiveMask) {
      ++distinct;
      EXPECT_EQ(record.getPayloadSize(), 3 * record.getBitWidth() / 8);
    }
  }
  EXPECT_EQ(invariant, 1u);
  EXPECT_EQ(distinct, 3u);

  talos_rt_context *raw = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&execution, &raw),
            TALOS_RT_OK);
  std::unique_ptr<talos_rt_context, decltype(&talos_rt_v1_context_destroy)>
      guard(raw, talos_rt_v1_context_destroy);
  ASSERT_EQ(talos_rt_v1_vpi_startup(raw, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(raw), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(raw), TALOS_RT_OK);

  char dutName[] = "top.dut";
  auto dut = vpi_handle_by_name(dutName, nullptr);
  ASSERT_NE(dut, nullptr);
  auto iterator = vpi_iterate(vpiTchk, dut);
  ASSERT_NE(iterator, nullptr);
  struct Check {
    std::string_view reference;
    int count;
    std::array<uint32_t, 6> corners;
  };
  const Check expected[] = {
      {"c1", 2, {5000, 7000, 9000, 100000, 80000, 300000}},
      {"c2", 2, {21000, 4000, 23001, 6200, 6200, 6200}},
      {"wave", 1, {9000, 11000, 13000}},
      {"pclk", 1, {8001, 8001, 8001}},
  };
  unsigned count = 0;
  while (auto check = vpi_scan(iterator)) {
    ++count;
    auto term = vpi_handle(vpiTchkRefTerm, check);
    ASSERT_NE(term, nullptr);
    auto signal = vpi_handle(vpiExpr, term);
    ASSERT_NE(signal, nullptr);
    const char *name = vpi_get_str(vpiName, signal);
    ASSERT_NE(name, nullptr);
    const auto *match = std::find_if(
        std::begin(expected), std::end(expected),
        [&](const Check &entry) { return entry.reference == name; });
    ASSERT_NE(match, std::end(expected)) << name;
    SCOPED_TRACE(match->reference);
    std::array<s_vpi_time, 6> times{};
    s_vpi_delay query{};
    query.da = times.data();
    query.no_of_delays = match->count;
    query.time_type = vpiSimTime;
    query.mtm_flag = true;
    vpi_get_delays(check, &query);
    ASSERT_EQ(vpi_chk_error(nullptr), 0);
    for (int index = 0; index != match->count * 3; ++index) {
      EXPECT_EQ(times[index].high, 0u);
      EXPECT_EQ(times[index].low, match->corners[index]);
    }
    query.mtm_flag = false;
    vpi_get_delays(check, &query);
    ASSERT_EQ(vpi_chk_error(nullptr), 0);
    for (int limit = 0; limit != match->count; ++limit)
      EXPECT_EQ(times[limit].low, match->corners[limit * 3 + selected]);
    if (match->reference == "wave") {
      auto arguments = vpi_iterate(vpiExpr, check);
      ASSERT_NE(arguments, nullptr);
      auto event = vpi_scan(arguments);
      auto limit = vpi_scan(arguments);
      auto threshold = vpi_scan(arguments);
      ASSERT_NE(threshold, nullptr);
      EXPECT_EQ(vpi_get(vpiType, threshold), vpiSpecParam);
      EXPECT_STREQ(vpi_get_str(vpiName, threshold), "G");
      s_vpi_value value{};
      value.format = vpiIntVal;
      vpi_get_value(threshold, &value);
      EXPECT_EQ(value.value.integer, 2 + selected);
      auto notifier = vpi_scan(arguments);
      EXPECT_EQ(vpi_scan(arguments), nullptr);
      for (auto argument : {event, limit, threshold, notifier})
        if (argument)
          vpi_release_handle(argument);
    }
    for (auto object : {signal, term, check})
      vpi_release_handle(object);
  }
  EXPECT_EQ(count, std::size(expected));
  vpi_release_handle(dut);

  char parameterInstance[] = "top.param_case";
  auto instance = vpi_handle_by_name(parameterInstance, nullptr);
  ASSERT_NE(instance, nullptr);
  auto checks = vpi_iterate(vpiTchk, instance);
  ASSERT_NE(checks, nullptr);
  auto check = vpi_scan(checks);
  ASSERT_NE(check, nullptr);
  EXPECT_EQ(vpi_scan(checks), nullptr);
  s_vpi_time time{};
  s_vpi_delay query{};
  query.da = &time;
  query.no_of_delays = 1;
  query.time_type = vpiSimTime;
  vpi_get_delays(check, &query);
  EXPECT_EQ(vpi_chk_error(nullptr), 0);
  EXPECT_EQ(time.low, 18000u);
  vpi_release_handle(check);
  vpi_release_handle(instance);
}

TEST(GeneratedDesignDatabase, NegativeTimingCheckCorners) {
  talos::EncodedSimulationDesign encoded;
  talos_rt_execution_descriptor_v1 execution{};
  const char *corner = std::getenv("TALOS_TEST_CORNER");
  ASSERT_NE(corner, nullptr);
  unsigned selected = std::string_view(corner) == "min"   ? 0
                      : std::string_view(corner) == "typ" ? 1
                                                          : 2;
  ASSERT_NO_FATAL_FAILURE(encodeSourceTimingFixture(
      encoded, execution, selected == 0 ? "read" : "full"));
  talos_rt_context *raw = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&execution, &raw),
            TALOS_RT_OK);
  std::unique_ptr<talos_rt_context, decltype(&talos_rt_v1_context_destroy)>
      guard(raw, talos_rt_v1_context_destroy);
  ASSERT_EQ(talos_rt_v1_vpi_startup(raw, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(raw), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(raw), TALOS_RT_OK);
  char topName[] = "top";
  auto top = vpi_handle_by_name(topName, nullptr);
  ASSERT_NE(top, nullptr);
  auto checks = vpi_iterate(vpiTchk, top);
  ASSERT_NE(checks, nullptr);

  struct Check {
    int type;
    std::string_view terminal;
    int count;
    std::array<int64_t, 6> banks;
    bool available = true;
  };
  const Check expected[] = {
      {vpiSetupHold, "a", 2, {0, 1, -2, 5, 5, 5}},
      {vpiSetupHold, "b", 2, {-2, 1, 5, 5, 5, -2}},
      {vpiRecrem, "r", 2, {-1, 1, 3, 4, 1, -1}},
      {vpiSkew, "a", 1, {2, 2, 2}},
      {vpiSetupHold, "x", 2, {0, 1, 0, 0, 5, 0}, false},
      {vpiPeriod, "x", 1, {0, 10, 0}, false},
      {vpiSetupHold, "uncertain", 2, {0, 1, 0, 0, 5, 0}, false},
      {vpiPeriod, "uncertain", 1, {0, 11, 0}, false},
  };
  auto ticks = [](const s_vpi_time &time) {
    return static_cast<int64_t>((uint64_t{time.high} << 32) | time.low);
  };
  unsigned count = 0;
  while (auto check = vpi_scan(checks)) {
    ++count;
    auto ref = vpi_handle(vpiTchkRefTerm, check);
    ASSERT_NE(ref, nullptr);
    auto signal = vpi_handle(vpiExpr, ref);
    ASSERT_NE(signal, nullptr);
    const char *name = vpi_get_str(vpiName, signal);
    ASSERT_NE(name, nullptr);
    int type = vpi_get(vpiTchkType, check);
    const auto *match = std::find_if(
        std::begin(expected), std::end(expected), [&](const Check &entry) {
          return entry.type == type && entry.terminal == name;
        });
    ASSERT_NE(match, std::end(expected));
    SCOPED_TRACE(name);
    std::array<s_vpi_time, 6> data{};
    s_vpi_delay query{};
    query.da = data.data();
    query.no_of_delays = match->count;
    query.time_type = vpiSimTime;
    vpi_get_delays(check, &query);
    ASSERT_EQ(vpi_chk_error(nullptr), 0);
    for (int limit = 0; limit != match->count; ++limit)
      EXPECT_EQ(ticks(data[limit]), match->banks[limit * 3 + selected]);
    for (auto &slot : data)
      slot.type = -1;
    query.mtm_flag = true;
    vpi_get_delays(check, &query);
    if (match->available) {
      ASSERT_EQ(vpi_chk_error(nullptr), 0);
      for (int index = 0; index != match->count * 3; ++index)
        EXPECT_EQ(ticks(data[index]), match->banks[index]);
    } else {
      ASSERT_EQ(vpi_chk_error(nullptr), vpiNotice);
      for (auto &slot : data)
        EXPECT_EQ(slot.type, -1);
    }
    for (auto handle : {signal, ref, check})
      vpi_release_handle(handle);
  }
  EXPECT_EQ(count, selected == 1 ? 8u : 4u);
  vpi_release_handle(top);
}

TEST(GeneratedDesignDatabase, PutTimingCheckDelays) {
  talos::EncodedSimulationDesign encoded;
  talos_rt_execution_descriptor_v1 execution{};
  const char *profile = std::getenv("TALOS_TEST_VPI");
  ASSERT_NE(profile, nullptr);
  bool writable = std::string_view(profile) == "full";
  DelayCellFixture delayCells;
  ASSERT_NO_FATAL_FAILURE(
      encodeSourceTimingFixture(encoded, execution, profile, {}, &delayCells));
  const talos_rt_dpi_scope_v1 scopes[] = {
      {0, UINT64_MAX, "$root", 5, -12, -12, 0},
      {1, 0, "top", 3, -9, -12, 0},
      {2, 1, "top.left", 8, -9, -10, 0},
      {3, 1, "top.right", 9, -9, -10, 0},
  };
  execution.dpi_scopes = scopes;
  execution.dpi_scope_count = std::size(scopes);
  execution.dpi_time_precision = -12;
  talos_rt_context *raw = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&execution, &raw),
            TALOS_RT_OK);
  std::unique_ptr<talos_rt_context, decltype(&talos_rt_v1_context_destroy)>
      guard(raw, talos_rt_v1_context_destroy);
  ASSERT_EQ(delayCells.start(raw), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(raw, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(raw), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(raw), TALOS_RT_OK);

  auto findCheck = [](const char *name, int type) {
    auto scope = vpi_handle_by_name(const_cast<char *>(name), nullptr);
    if (!scope)
      return vpiHandle{};
    auto checks = vpi_iterate(vpiTchk, scope);
    vpi_release_handle(scope);
    if (!checks)
      return vpiHandle{};
    while (auto check = vpi_scan(checks)) {
      if (vpi_get(vpiTchkType, check) == type) {
        vpi_release_handle(checks);
        return check;
      }
      vpi_release_handle(check);
    }
    return vpiHandle{};
  };
  auto read = [](vpiHandle check, int count, bool mtm,
                 mlir::ArrayRef<uint32_t> expected) {
    std::array<s_vpi_time, 6> times{};
    s_vpi_delay query{};
    query.da = times.data();
    query.no_of_delays = count;
    query.time_type = vpiSimTime;
    query.mtm_flag = mtm;
    vpi_get_delays(check, &query);
    ASSERT_EQ(vpi_chk_error(nullptr), 0);
    for (auto [index, value] : llvm::enumerate(expected)) {
      EXPECT_EQ(times[index].high, 0u);
      EXPECT_EQ(times[index].low, value);
    }
  };
  auto width = findCheck("top.left", vpiWidth);
  auto otherWidth = findCheck("top.right", vpiWidth);
  auto combined = findCheck("top.left", vpiSetupHold);
  ASSERT_NE(width, nullptr);
  ASSERT_NE(otherWidth, nullptr);
  ASSERT_NE(combined, nullptr);
  // Only --vpi=full gives the writable checks cells, holding their limits.
  EXPECT_EQ(delayCells.holds(width, {2000}), writable);
  EXPECT_EQ(delayCells.holds(otherWidth, {2000}), writable);
  EXPECT_EQ(delayCells.holds(combined, {2000, 3000}), writable);
  read(width, 1, true, {2000, 2000, 2000});
  read(combined, 2, false, {2000, 3000});

  std::array<s_vpi_time, 6> input{};
  input[0].real = 5.03;
  input[1].real = 6.04;
  input[2].real = 7.06;
  s_vpi_delay change{};
  change.da = input.data();
  change.no_of_delays = 1;
  change.time_type = vpiScaledRealTime;
  change.mtm_flag = true;
  if (writable) {
    // Without the cells its coordinator reads, a writable check cannot take
    // new limits.
    ASSERT_EQ(talos_rt_v1_vpi_bind_delay_cells(raw, nullptr, 0, nullptr, 0),
              TALOS_RT_OK);
    vpi_put_delays(width, &change);
    s_vpi_error_info error{};
    EXPECT_EQ(vpi_chk_error(&error), vpiInternal);
    EXPECT_STREQ(error.message,
                 "VPI-writable object has no executable delay cells");
    read(width, 1, true, {2000, 2000, 2000});
    ASSERT_EQ(delayCells.bind(raw), TALOS_RT_OK);
  }
  vpi_put_delays(width, &change);
  if (writable) {
    ASSERT_EQ(vpi_chk_error(nullptr), 0);
    read(width, 1, true, {5000, 6000, 7100});
    read(width, 1, false, {7100});
    read(otherWidth, 1, false, {2000});
    // The executing coordinators compare with the active limits in cells.
    EXPECT_TRUE(delayCells.holds(width, {7100}));
    EXPECT_TRUE(delayCells.holds(otherWidth, {2000}));
    auto authored = vpi_handle(vpiDelay, width);
    ASSERT_NE(authored, nullptr);
    s_vpi_value value{};
    value.format = vpiIntVal;
    vpi_get_value(authored, &value);
    EXPECT_EQ(value.value.integer, 2);
    vpi_release_handle(authored);

    change.time_type = vpiSimTime;
    change.mtm_flag = false;
    change.append_flag = true;
    input[0].low = 1000;
    vpi_put_delays(width, &change);
    ASSERT_EQ(vpi_chk_error(nullptr), 0);
    read(width, 1, true, {5000, 6000, 8100});
    EXPECT_TRUE(delayCells.holds(width, {8100}));

    change.no_of_delays = 2;
    change.append_flag = false;
    input[0].low = 4000;
    input[1].high = UINT32_MAX;
    input[1].low = UINT32_MAX;
    std::vector<uint64_t> published = delayCells.words();
    vpi_put_delays(combined, &change);
    EXPECT_NE(vpi_chk_error(nullptr), 0);
    read(combined, 2, false, {2000, 3000});
    EXPECT_EQ(delayCells.words(), published);
    input[1].high = 0;
    input[1].low = 9000;
    vpi_put_delays(combined, &change);
    ASSERT_EQ(vpi_chk_error(nullptr), 0);
    read(combined, 2, true, {2000, 2000, 4000, 3000, 3000, 9000});
    EXPECT_TRUE(delayCells.holds(combined, {4000, 9000}));

    change.mtm_flag = true;
    for (unsigned index = 0; index != input.size(); ++index)
      input[index].low = 1000 * (index + 1);
    vpi_put_delays(combined, &change);
    ASSERT_EQ(vpi_chk_error(nullptr), 0);
    read(combined, 2, true, {1000, 2000, 3000, 4000, 5000, 6000});
    read(combined, 2, false, {3000, 6000});
    EXPECT_TRUE(delayCells.holds(combined, {3000, 6000}));
  } else {
    EXPECT_NE(vpi_chk_error(nullptr), 0);
    read(width, 1, true, {2000, 2000, 2000});
  }
  for (auto check : {width, otherWidth, combined})
    vpi_release_handle(check);
}

TEST(GeneratedDesignDatabase, PrimitiveDelayBanks) {
  using namespace talos::reflection;
  talos::EncodedSimulationDesign encoded;
  talos_rt_execution_descriptor_v1 execution{};
  const char *profile = std::getenv("TALOS_TEST_VPI");
  ASSERT_NE(profile, nullptr);
  bool writable = std::string_view(profile) == "full";
  DelayCellFixture delayCells;
  ASSERT_NO_FATAL_FAILURE(
      encodeSourceTimingFixture(encoded, execution, profile, {}, &delayCells));
  if (writable) {
    auto invalidActor = encoded.designDatabase;
    HeaderView header(invalidActor.data());
    mlir::SmallVector<uint64_t, 2> mutableGates;
    for (uint64_t index = 0; index != header.getObjectCount(); ++index) {
      uint64_t offset = header.getObjectOffset() + index * ObjectLayout.size;
      ObjectView object(invalidActor.data() + offset);
      if (unpackRecordKindPayload(object.getKindAndVPIKind()) != vpiGate ||
          !object.getStateOffset())
        continue;
      mutableGates.push_back(offset);
      if (mutableGates.size() == 2)
        break;
    }
    ASSERT_EQ(mutableGates.size(), 2u);
    auto reject = [&] {
      HeaderWriter(invalidActor.data())
          .setChecksum(talos_stable_image_checksum(
              invalidActor.data(), invalidActor.size(), field::HeaderChecksum));
      auto invalid = execution;
      invalid.design_database = invalidActor.data();
      EXPECT_EQ(talos_rt_v1_design_validate(&invalid), TALOS_RT_INVALID_DESIGN);
    };
    ObjectWriter(invalidActor.data() + mutableGates[0])
        .setStateOffset(header.getObjectCount() + 1);
    reject();
    invalidActor = encoded.designDatabase;
    uint8_t *first = invalidActor.data() + mutableGates[0];
    uint8_t *second = invalidActor.data() + mutableGates[1];
    uint64_t firstActor = ObjectView(first).getStateOffset();
    ObjectWriter(first).setStateOffset(ObjectView(second).getStateOffset());
    ObjectWriter(second).setStateOffset(firstActor);
    reject();
  }

  talos_rt_context *raw = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&execution, &raw),
            TALOS_RT_OK);
  std::unique_ptr<talos_rt_context, decltype(&talos_rt_v1_context_destroy)>
      guard(raw, talos_rt_v1_context_destroy);
  ASSERT_EQ(delayCells.start(raw), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(raw, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(raw), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(raw), TALOS_RT_OK);

  auto lookup = [](const char *name) {
    return vpi_handle_by_name(const_cast<char *>(name), nullptr);
  };
  auto check = [](vpiHandle handle, int count, bool mtm,
                  mlir::ArrayRef<uint32_t> expected) {
    s_vpi_time times[9]{};
    s_vpi_delay query{};
    query.da = times;
    query.no_of_delays = count;
    query.time_type = vpiSimTime;
    query.mtm_flag = mtm;
    vpi_get_delays(handle, &query);
    ASSERT_EQ(vpi_chk_error(nullptr), 0);
    for (auto [index, value] : llvm::enumerate(expected)) {
      EXPECT_EQ(times[index].high, 0u);
      EXPECT_EQ(times[index].low, value);
    }
  };
  auto gate = lookup("top.g"), sibling = lookup("top.other"),
       net = lookup("top.n");
  auto composed = lookup("top.path_inst.g"), plain = lookup("top.plain");
  auto mixed = lookup("top.mixed");
  for (vpiHandle handle : {gate, sibling, net, composed, plain, mixed})
    ASSERT_NE(handle, nullptr);
  auto array = lookup("top.gates");
  ASSERT_NE(array, nullptr);
  auto firstGate = vpi_handle_by_index(array, 0);
  auto otherGate = vpi_handle_by_index(array, 1);
  ASSERT_NE(firstGate, nullptr);
  ASSERT_NE(otherGate, nullptr);
  vpi_release_handle(array);
  auto top = lookup("top");
  ASSERT_NE(top, nullptr);
  auto primitives = vpi_iterate(vpiPrimitive, top);
  ASSERT_NE(primitives, nullptr);
  vpiHandle unnamed = nullptr;
  while (vpiHandle item = vpi_scan(primitives)) {
    if (vpi_get(vpiType, item) == vpiGate && !vpi_get_str(vpiName, item)) {
      ASSERT_EQ(unnamed, nullptr);
      unnamed = item;
    } else {
      vpi_release_handle(item);
    }
  }
  vpi_release_handle(top);
  ASSERT_NE(unnamed, nullptr);
  EXPECT_EQ(vpi_get(vpiSize, gate), 2);
  check(gate, 3, true, {1, 2, 3, 4, 5, 6, 7, 8, 9});
  check(net, 3, false, {20, 30, 40});
  check(composed, 3, false, {2, 3, 2});
  check(plain, 3, true, {0, 0, 0, 0, 0, 0, 0, 0, 0});

  s_vpi_time times[9]{};
  for (unsigned index = 0; index != std::size(times); ++index)
    times[index].low = 11 + index;
  s_vpi_delay write{};
  write.da = times;
  write.no_of_delays = 3;
  write.time_type = vpiSimTime;
  write.mtm_flag = true;
  vpi_put_delays(gate, &write);
  if (writable) {
    ASSERT_EQ(vpi_chk_error(nullptr), 0);
    check(gate, 3, false, {13, 16, 19});
    // The executing actor reads the active bank from its cells.
    EXPECT_TRUE(delayCells.holds(gate, {13, 16, 19}));
    write.mtm_flag = false;
    write.no_of_delays = 2;
    times[0].low = 4;
    times[1].low = 9;
    vpi_put_delays(gate, &write);
    ASSERT_EQ(vpi_chk_error(nullptr), 0);
    check(gate, 3, true, {11, 12, 4, 14, 15, 9, 17, 18, 4});
    EXPECT_TRUE(delayCells.holds(gate, {4, 9, 4}));
    // A module path leaves the primitive's own delays writable (30.6, 38.32).
    vpi_put_delays(composed, &write);
    ASSERT_EQ(vpi_chk_error(nullptr), 0);
    check(composed, 3, false, {4, 9, 4});
    EXPECT_TRUE(delayCells.holds(composed, {4, 9, 4}));
    vpi_put_delays(mixed, &write);
    EXPECT_EQ(vpi_chk_error(nullptr), vpiNotice);
    check(mixed, 3, false, {2, 3, 2});
    vpi_put_delays(firstGate, &write);
    ASSERT_EQ(vpi_chk_error(nullptr), 0);
    check(firstGate, 3, false, {4, 9, 4});
    EXPECT_TRUE(delayCells.holds(firstGate, {4, 9, 4}));
    vpi_put_delays(unnamed, &write);
    ASSERT_EQ(vpi_chk_error(nullptr), 0);
    check(unnamed, 3, false, {4, 9, 4});

    write.no_of_delays = 3;
    times[0].low = 31;
    times[2].high = UINT32_MAX;
    times[2].low = UINT32_MAX;
    std::vector<uint64_t> published = delayCells.words();
    vpi_put_delays(gate, &write);
    EXPECT_NE(vpi_chk_error(nullptr), 0);
    check(gate, 3, false, {4, 9, 4});
    EXPECT_EQ(delayCells.words(), published);
  } else {
    EXPECT_NE(vpi_chk_error(nullptr), 0);
    check(gate, 3, false, {3, 6, 9});
  }
  check(sibling, 3, false, {3, 6, 9});
  check(net, 3, false, {20, 30, 40});
  check(otherGate, 3, false, {1, 2, 1});
  for (vpiHandle handle : {gate, sibling, net, composed, plain, mixed,
                           firstGate, otherGate, unnamed})
    vpi_release_handle(handle);
}

TEST(GeneratedDesignDatabase, PrimitiveAuthoredDelays) {
  using namespace talos::reflection;
  talos::EncodedSimulationDesign encoded;
  talos_rt_execution_descriptor_v1 execution{};
  const char *profile = std::getenv("TALOS_TEST_VPI");
  ASSERT_NE(profile, nullptr);
  bool writable = std::string_view(profile) == "full";
  DelayCellFixture delayCells;
  ASSERT_NO_FATAL_FAILURE(
      encodeSourceTimingFixture(encoded, execution, profile, {}, &delayCells));

  talos_rt_context *raw = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&execution, &raw),
            TALOS_RT_OK);
  std::unique_ptr<talos_rt_context, decltype(&talos_rt_v1_context_destroy)>
      guard(raw, talos_rt_v1_context_destroy);
  ASSERT_EQ(delayCells.start(raw), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_startup(raw, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(raw), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(raw), TALOS_RT_OK);

  const auto &image = encoded.designDatabase;
  HeaderView header(image.data());
  SemanticDirectoryView directory(image.data() + header.getReserved());
  auto objectIdentity = [&](std::string_view name) {
    talos_rt_design_cursor_v1 cursor{};
    auto status = talos_rt_cached_design_lookup(
        raw, reinterpret_cast<const uint8_t *>(name.data()), name.size(),
        &cursor);
    EXPECT_EQ(status, TALOS_RT_OK);
    uint32_t packed = UINT32_MAX;
    if (status == TALOS_RT_OK) {
      EXPECT_GE(cursor.offset, header.getObjectOffset());
      uint64_t index =
          (cursor.offset - header.getObjectOffset()) / ObjectLayout.size;
      EXPECT_LT(index, header.getObjectCount());
      EXPECT_TRUE(tryPackTableIndex(TableKind::Object, index, packed));
    }
    return packed;
  };
  uint32_t gatesOwner = objectIdentity("top.gates");
  uint32_t spareOwner = objectIdentity("top.gates_spare");
  ASSERT_NE(gatesOwner, UINT32_MAX);
  ASSERT_NE(spareOwner, UINT32_MAX);
  unsigned listBindings = 0;
  uint64_t gatesBinding = 0;
  for (uint64_t index = 0; index != directory.getExpressionRootBindingCount();
       ++index) {
    uint64_t offset = directory.getExpressionRootBindingOffset() +
                      index * ExpressionRootBindingLayout.size;
    ExpressionRootBindingView root(image.data() + offset);
    if (root.getSelector() != vpiDelay || root.getTemplateIndex() == UINT32_MAX)
      continue;
    ExpressionTemplateView recipe(
        image.data() + directory.getExpressionTemplateOffset() +
        root.getTemplateIndex() * ExpressionTemplateLayout.size);
    ExpressionNodeView node(image.data() + directory.getExpressionNodeOffset() +
                            recipe.getFirstNode() * ExpressionNodeLayout.size);
    if (node.getKind() != vpiOperation || node.getCode() != vpiListOp)
      continue;
    ++listBindings;
    if (root.getOwnerIndexAndTable() == gatesOwner) {
      EXPECT_EQ(node.getOperandCount(), 3u);
      gatesBinding = offset;
    }
  }
  // One list per array and one for the gate under delay_mode_zero.
  EXPECT_EQ(listBindings, 4u);
  ASSERT_NE(gatesBinding, 0u);
  auto key = [](ExpressionRootBindingView root) {
    return std::tuple(root.getOwnerIndexAndTable(), root.getSelector(),
                      root.getMode(), root.getOrdinal());
  };
  auto spareKey = std::tuple(spareOwner, uint16_t(vpiDelay), uint16_t(0), 0u);
  uint64_t firstRoot = directory.getExpressionRootBindingOffset();
  uint64_t afterRoot = gatesBinding + ExpressionRootBindingLayout.size;
  if (gatesBinding != firstRoot)
    ASSERT_LT(key(ExpressionRootBindingView(image.data() + gatesBinding -
                                            ExpressionRootBindingLayout.size)),
              spareKey);
  if (afterRoot != firstRoot + directory.getExpressionRootBindingCount() *
                                   ExpressionRootBindingLayout.size)
    ASSERT_LT(spareKey,
              key(ExpressionRootBindingView(image.data() + afterRoot)));
  auto malformed = image;
  // An ordinary buf does not admit a third authored delay operand.
  ExpressionRootBindingWriter(malformed.data() + gatesBinding)
      .setOwnerIndexAndTable(spareOwner);
  HeaderWriter(malformed.data())
      .setChecksum(talos_stable_image_checksum(
          malformed.data(), malformed.size(), field::HeaderChecksum));
  auto invalid = execution;
  invalid.design_database = malformed.data();
  EXPECT_EQ(talos_rt_v1_design_validate(&invalid), TALOS_RT_INVALID_DESIGN);

  auto lookup = [](const char *name) {
    return vpi_handle_by_name(const_cast<char *>(name), nullptr);
  };
  auto operands = [](vpiHandle expression) {
    llvm::SmallVector<vpiHandle, 3> results;
    if (vpiHandle iterator = vpi_iterate(vpiOperand, expression))
      while (vpiHandle operand = vpi_scan(iterator))
        results.push_back(operand);
    return results;
  };
  auto integerValue = [](vpiHandle expression) {
    s_vpi_value value{};
    value.format = vpiIntVal;
    vpi_get_value(expression, &value);
    EXPECT_EQ(vpi_chk_error(nullptr), 0);
    return value.value.integer;
  };
  auto checkList = [&](vpiHandle delay, llvm::ArrayRef<int> values) {
    ASSERT_NE(delay, nullptr);
    EXPECT_EQ(vpi_get(vpiType, delay), vpiOperation);
    EXPECT_EQ(vpi_get(vpiOpType, delay), vpiListOp);
    auto items = operands(delay);
    ASSERT_EQ(items.size(), values.size());
    for (auto [item, value] : llvm::zip_equal(items, values)) {
      EXPECT_EQ(integerValue(item), value);
      vpi_release_handle(item);
    }
  };
  auto compare = [](vpiHandle actual, vpiHandle expected) {
    ASSERT_NE(actual, nullptr);
    EXPECT_EQ(vpi_compare_objects(actual, expected), 1);
    vpi_release_handle(actual);
  };

  auto specparam = lookup("top.D");
  auto single = lookup("top.single");
  auto zero = lookup("top.zero");
  auto absent = lookup("top.absent");
  auto suppressed = lookup("top.suppressed.g");
  auto letGate = lookup("top.let_gate");
  for (vpiHandle handle :
       {specparam, single, zero, absent, suppressed, letGate})
    ASSERT_NE(handle, nullptr);
  EXPECT_EQ(vpi_get(vpiType, specparam), vpiSpecParam);
  compare(vpi_handle(vpiDelay, single), specparam);
  auto explicitZero = vpi_handle(vpiDelay, zero);
  ASSERT_NE(explicitZero, nullptr);
  EXPECT_EQ(vpi_get(vpiType, explicitZero), vpiConstant);
  EXPECT_EQ(integerValue(explicitZero), 0);
  EXPECT_EQ(vpi_handle(vpiDelay, absent), nullptr);
  auto suppressedDelay = vpi_handle(vpiDelay, suppressed);
  checkList(suppressedDelay, {2, 3});
  auto letDelay = vpi_handle(vpiDelay, letGate);
  ASSERT_NE(letDelay, nullptr);
  // IEEE 1800-2023 37.57 makes the call a let expr. Slang expands it in place
  // and keeps no call (Import/let-invocation-arguments-slang-xfail.sv), so the
  // delay is the expanded constant.
  EXPECT_EQ(vpi_get(vpiType, letDelay), vpiConstant);
  EXPECT_EQ(integerValue(letDelay), 10);

  auto gates = lookup("top.gates");
  auto switches = lookup("top.switches");
  auto udps = lookup("top.udps");
  for (vpiHandle array : {gates, switches, udps}) {
    ASSERT_NE(array, nullptr);
    auto delay = vpi_handle(vpiDelay, array);
    ASSERT_NE(delay, nullptr);
    for (int index : {0, 1}) {
      auto member = vpi_handle_by_index(array, index);
      ASSERT_NE(member, nullptr);
      compare(vpi_handle(vpiDelay, member), delay);
      vpi_release_handle(member);
    }
    vpi_release_handle(delay);
  }
  auto switchDelay = vpi_handle(vpiDelay, switches);
  auto udpDelay = vpi_handle(vpiDelay, udps);
  checkList(switchDelay, {2, 3});
  checkList(udpDelay, {8, 9});

  auto gateDelay = vpi_handle(vpiDelay, gates);
  EXPECT_EQ(vpi_get(vpiOpType, gateDelay), vpiListOp);
  auto gateItems = operands(gateDelay);
  ASSERT_EQ(gateItems.size(), 3u);
  EXPECT_EQ(vpi_get(vpiOpType, gateItems[0]), vpiAddOp);
  const char *additionSpelling = vpi_get_str(vpiDecompile, gateItems[0]);
  ASSERT_NE(additionSpelling, nullptr);
  EXPECT_STREQ(additionSpelling, "D + 1");
  auto addition = operands(gateItems[0]);
  ASSERT_EQ(addition.size(), 2u);
  compare(addition[0], specparam);
  EXPECT_EQ(integerValue(addition[1]), 1);
  vpi_release_handle(addition[1]);
  EXPECT_EQ(integerValue(gateItems[0]), 3);
  EXPECT_EQ(vpi_get(vpiOpType, gateItems[1]), vpiMinTypMaxOp);
  auto corners = operands(gateItems[1]);
  ASSERT_EQ(corners.size(), 3u);
  for (auto [index, corner] : llvm::enumerate(corners)) {
    EXPECT_EQ(integerValue(corner), 4 + int(index));
    vpi_release_handle(corner);
  }
  EXPECT_EQ(integerValue(gateItems[1]), writable ? 6 : 5);
  EXPECT_EQ(vpi_get(vpiConstType, gateItems[2]), vpiTimeConst);
  EXPECT_STREQ(vpi_get_str(vpiDecompile, gateItems[2]), "7ns");

  auto checkTicks = [](vpiHandle primitive, llvm::ArrayRef<uint32_t> ticks) {
    s_vpi_time times[3]{};
    s_vpi_delay query{};
    query.da = times;
    query.no_of_delays = ticks.size();
    query.time_type = vpiSimTime;
    vpi_get_delays(primitive, &query);
    ASSERT_EQ(vpi_chk_error(nullptr), 0);
    for (auto [index, value] : llvm::enumerate(ticks)) {
      EXPECT_EQ(times[index].high, 0u);
      EXPECT_EQ(times[index].low, value);
    }
  };
  checkTicks(suppressed, {0, 0});
  auto first = vpi_handle_by_index(gates, 0);
  auto other = vpi_handle_by_index(gates, 1);
  ASSERT_NE(first, nullptr);
  ASSERT_NE(other, nullptr);
  uint32_t fall = writable ? 6000 : 5000;
  checkTicks(first, {3000, fall, 7000});
  if (writable) {
    s_vpi_time times[2]{};
    times[0].low = 11;
    times[1].low = 19;
    s_vpi_delay write{};
    write.da = times;
    write.no_of_delays = 2;
    write.time_type = vpiSimTime;
    vpi_put_delays(first, &write);
    ASSERT_EQ(vpi_chk_error(nullptr), 0);
    checkTicks(first, {11, 19, 11});
    EXPECT_TRUE(delayCells.holds(first, {11, 19, 11}));
    EXPECT_TRUE(delayCells.holds(other, {3000, fall, 7000}));
    checkTicks(other, {3000, fall, 7000});
    compare(vpi_handle(vpiDelay, first), gateDelay);
    EXPECT_EQ(integerValue(gateItems[0]), 3);
    EXPECT_EQ(integerValue(gateItems[1]), 6);
  }

  for (auto item : gateItems)
    vpi_release_handle(item);
  for (vpiHandle handle :
       {specparam, single, zero, absent, explicitZero, suppressed,
        suppressedDelay, gates, gateDelay, switches, switchDelay, udps,
        udpDelay, first, other, letGate, letDelay})
    vpi_release_handle(handle);
}

TEST(GeneratedDesignDatabase, ModulePathRelations) {
  using namespace talos;
  using namespace talos::reflection;
  EncodedSimulationDesign encoded;
  talos_rt_execution_descriptor_v1 execution{};
  const char *profile = std::getenv("TALOS_TEST_VPI");
  ASSERT_NO_FATAL_FAILURE(encodeSourceTimingFixture(
      encoded, execution, profile ? profile : "full"));
  const auto &image = encoded.designDatabase;
  HeaderView header(image.data());
  SemanticDirectoryView directory(image.data() + header.getReserved());
  unsigned paths = 0, terms = 0;
  uint64_t firstTerm = 0, firstPathRecord = 0;
  for (uint64_t i = 0; i != directory.getStaticObjectCount(); ++i) {
    uint64_t offset =
        directory.getStaticObjectOffset() + i * StaticObjectLayout.size;
    StaticObjectView object(image.data() + offset);
    if (object.getVPIKind() == vpiModPath) {
      if (!firstPathRecord)
        firstPathRecord = offset;
      ++paths;
    }
    if (object.getVPIKind() == vpiPathTerm) {
      if (!firstTerm)
        firstTerm = offset;
      ++terms;
    }
  }
  EXPECT_EQ(paths, 8u);
  EXPECT_EQ(terms, 22u);
  ASSERT_NE(firstTerm, 0u);
  auto rejects = [&](auto malformed) {
    HeaderWriter(malformed.data())
        .setChecksum(talos_stable_image_checksum(
            malformed.data(), malformed.size(), field::HeaderChecksum));
    auto invalid = execution;
    invalid.design_database = malformed.data();
    EXPECT_EQ(talos_rt_v1_design_validate(&invalid), TALOS_RT_INVALID_DESIGN);
  };
  auto malformed = image;
  StaticObjectWriter(malformed.data() + firstTerm)
      .setFlags(StaticObjectView(image.data() + firstTerm).getFlags() ^ 1);
  rejects(std::move(malformed));
  // Swap two distinct nets' inverse targets without changing relation ranges.
  // Both targets are still valid path terms in the image.
  malformed = image;
  uint8_t *firstInverse = nullptr;
  bool swapped = false;
  for (uint64_t i = 0; i != header.getRelationCount(); ++i) {
    uint8_t *row =
        malformed.data() + header.getRelationOffset() + i * RelationLayout.size;
    RelationView relation(row);
    if (relation.getSelector() != vpiPathTerm)
      continue;
    if (!firstInverse) {
      firstInverse = row;
      continue;
    }
    RelationView first(firstInverse);
    if (first.getSourceIndex() == relation.getSourceIndex())
      continue;
    const uint32_t firstTarget = first.getTargetIndexAndTable();
    RelationWriter(firstInverse)
        .setTargetIndexAndTable(relation.getTargetIndexAndTable());
    RelationWriter(row).setTargetIndexAndTable(firstTarget);
    swapped = true;
    break;
  }
  ASSERT_TRUE(swapped);
  rejects(std::move(malformed));

  uint64_t firstTimingPayload = UINT64_MAX;
  unsigned timingValues = 0;
  for (uint64_t i = 0; i != directory.getFrozenValueCount(); ++i) {
    FrozenValueView frozen(image.data() + directory.getFrozenValueOffset() +
                           i * FrozenValueLayout.size);
    if (!isVPIPathTiming(frozen.getKindAndFlags()))
      continue;
    if (firstTimingPayload == UINT64_MAX)
      firstTimingPayload = frozen.getPayloadOffset();
    ++timingValues;
  }
  EXPECT_EQ(timingValues, 4u);
  unsigned delayLists = 0;
  for (uint64_t i = 0; i != directory.getExpressionNodeCount(); ++i) {
    ExpressionNodeView node(image.data() + directory.getExpressionNodeOffset() +
                            i * ExpressionNodeLayout.size);
    delayLists += node.getKind() == vpiOperation && node.getCode() == vpiListOp;
  }
  EXPECT_EQ(delayLists, 2u);
  // A list recipe cannot be transplanted to the condition of the same path.
  // The expression kind itself would be legal for that edge.
  malformed = image;
  bool relocated = false;
  for (uint64_t i = 0; i != directory.getExpressionRootBindingCount(); ++i) {
    uint64_t offset = directory.getExpressionRootBindingOffset() +
                      i * ExpressionRootBindingLayout.size;
    ExpressionRootBindingView root(image.data() + offset);
    if (root.getSelector() != vpiDelay || root.getTemplateIndex() == UINT32_MAX)
      continue;
    ExpressionTemplateView recipe(
        image.data() + directory.getExpressionTemplateOffset() +
        root.getTemplateIndex() * ExpressionTemplateLayout.size);
    ExpressionNodeView node(image.data() + directory.getExpressionNodeOffset() +
                            recipe.getFirstNode() * ExpressionNodeLayout.size);
    if (node.getKind() != vpiOperation || node.getCode() != vpiListOp)
      continue;
    ExpressionRootBindingWriter(malformed.data() + offset)
        .setSelector(vpiCondition);
    relocated = true;
    break;
  }
  ASSERT_TRUE(relocated);
  rejects(std::move(malformed));
  ASSERT_NE(firstTimingPayload, UINT64_MAX);
  malformed = image;
  malformed[directory.getFrozenValuePayloadOffset() + firstTimingPayload + 7] |=
      0x80; // A delay bank cannot contain a negative tick count.
  rejects(std::move(malformed));

  talos_rt_context *raw = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&execution, &raw),
            TALOS_RT_OK);
  std::unique_ptr<talos_rt_context, decltype(&talos_rt_v1_context_destroy)>
      runtime(raw, talos_rt_v1_context_destroy);
  ASSERT_NE(firstPathRecord, 0u);
  talos_rt_design_info_v1 pathInfo{};
  ASSERT_EQ(talos_rt_cached_design_info(raw, {firstPathRecord}, &pathInfo),
            TALOS_RT_OK);
  EXPECT_EQ(pathInfo.bit_width, 0u);
  ASSERT_EQ(talos_rt_v1_vpi_startup(raw, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(raw), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(raw), TALOS_RT_OK);
  auto lookup = [](const std::string &name) {
    return vpi_handle_by_name(const_cast<char *>(name.c_str()), nullptr);
  };
  auto scan = [](int selector, vpiHandle owner) {
    std::vector<vpiHandle> result;
    if (auto iterator = vpi_iterate(selector, owner))
      while (auto item = vpi_scan(iterator))
        result.push_back(item);
    return result;
  };
  auto compare = [](vpiHandle actual, vpiHandle expected) {
    ASSERT_NE(actual, nullptr);
    EXPECT_EQ(vpi_compare_objects(actual, expected), 1);
  };
  auto integerValue = [](vpiHandle handle) {
    s_vpi_value value{};
    value.format = vpiIntVal;
    vpi_get_value(handle, &value);
    EXPECT_EQ(vpi_chk_error(nullptr), 0);
    return value.value.integer;
  };
  auto checkTerm = [&](vpiHandle path, vpiHandle term, int direction,
                       int edge) {
    EXPECT_EQ(vpi_get(vpiType, term), vpiPathTerm);
    EXPECT_EQ(vpi_get(vpiDirection, term), direction);
    EXPECT_EQ(vpi_get(vpiEdge, term), edge);
    compare(vpi_handle(vpiModPath, term), path);
    auto expression = vpi_handle(vpiExpr, term);
    EXPECT_NE(expression, nullptr);
    return expression;
  };
  auto checkDelays = [](vpiHandle path, int count, bool pulse, bool mtm,
                        mlir::ArrayRef<uint32_t> expected) {
    std::array<s_vpi_time, 108> values{};
    for (auto &value : values) {
      value.type = vpiSuppressTime;
      value.low = UINT32_MAX;
    }
    s_vpi_delay request{};
    request.da = values.data();
    request.no_of_delays = count;
    request.time_type = vpiSimTime;
    request.append_flag = 1;
    request.pulsere_flag = pulse;
    request.mtm_flag = mtm;
    vpi_get_delays(path, &request);
    if (expected.empty()) {
      EXPECT_NE(vpi_chk_error(nullptr), 0);
    } else {
      EXPECT_EQ(vpi_chk_error(nullptr), 0);
      ASSERT_EQ(expected.size(), count * (pulse ? 3u : 1u) * (mtm ? 3u : 1u));
      for (size_t i = 0; i != expected.size(); ++i) {
        EXPECT_EQ(values[i].type, vpiSimTime);
        EXPECT_EQ(values[i].high, 0u);
        EXPECT_EQ(values[i].low, expected[i]) << i;
      }
    }
    for (size_t i = expected.size(); i != values.size(); ++i) {
      EXPECT_EQ(values[i].type, vpiSuppressTime);
      EXPECT_EQ(values[i].low, UINT32_MAX);
    }
  };
  vpiHandle firstPath = nullptr;
  for (std::string prefix : {"top.first", "top.second"}) {
    auto instance = lookup(prefix);
    ASSERT_NE(instance, nullptr);
    auto text = lookup(prefix + ".TXT");
    ASSERT_NE(text, nullptr);
    s_vpi_value textValue{};
    textValue.format = vpiStringVal;
    vpi_get_value(text, &textValue);
    EXPECT_EQ(vpi_chk_error(nullptr), 0);
    EXPECT_STREQ(textValue.value.str, "speed");
    auto modulePaths = scan(vpiModPath, instance);
    ASSERT_EQ(modulePaths.size(), 4u);
    if (firstPath)
      EXPECT_EQ(vpi_compare_objects(firstPath, modulePaths.front()), 0);
    firstPath = modulePaths.front();
    for (auto path : modulePaths) {
      EXPECT_EQ(vpi_get(vpiType, path), vpiModPath);
      compare(vpi_handle(vpiInstance, path), instance);
      compare(vpi_handle(vpiModule, path), instance);
    }
    auto parallel = modulePaths[0];
    EXPECT_EQ(vpi_get(vpiPathType, parallel), vpiPathParallel);
    EXPECT_EQ(vpi_get(vpiPolarity, parallel), vpiPositive);
    EXPECT_EQ(vpi_get(vpiDataPolarity, parallel), vpiUnknown);
    EXPECT_EQ(vpi_handle(vpiCondition, parallel), nullptr);
    EXPECT_EQ(vpi_iterate(vpiModDataPathIn, parallel), nullptr);
    auto authoredPair = vpi_handle(vpiDelay, parallel);
    ASSERT_NE(authoredPair, nullptr);
    EXPECT_EQ(vpi_get(vpiOpType, authoredPair), vpiListOp);
    auto pair = scan(vpiOperand, authoredPair);
    ASSERT_EQ(pair.size(), 2u);
    EXPECT_EQ(integerValue(pair[0]), 3);
    EXPECT_EQ(vpi_get(vpiConstType, pair[1]), vpiRealConst);
    EXPECT_STREQ(vpi_get_str(vpiDecompile, pair[1]), "4.0");
    s_vpi_value realDelay{};
    realDelay.format = vpiRealVal;
    vpi_get_value(pair[1], &realDelay);
    EXPECT_EQ(vpi_chk_error(nullptr), 0);
    EXPECT_DOUBLE_EQ(realDelay.value.real, 4.0);
    checkDelays(parallel, 2, true, true,
                {3000, 3000, 3000, 3000, 3000, 3000, 3000, 3000, 3000, 4000,
                 4000, 4000, 4000, 4000, 4000, 4000, 4000, 4000});
    // Every legal count reports the first transitions in Table 30-2 order
    // (01, 10, 0z, z1, 1z, z0, then the x transitions of Table 30-3).
    checkDelays(parallel, 1, false, false, {3000});
    checkDelays(parallel, 3, false, false, {3000, 4000, 3000});
    checkDelays(parallel, 4, false, false, {});
    checkDelays(parallel, 6, false, false,
                {3000, 4000, 3000, 3000, 4000, 4000});
    checkDelays(parallel, 12, false, false,
                {3000, 4000, 3000, 3000, 4000, 4000, 3000, 3000, 4000, 4000,
                 4000, 3000});
    // vpi_get_delays checks the time format and the array before the path.
    std::array<s_vpi_time, 2> untouched{};
    untouched.fill({vpiSuppressTime, 0, UINT32_MAX, 0});
    s_vpi_delay invalid{};
    invalid.da = untouched.data();
    invalid.no_of_delays = 2;
    invalid.time_type = vpiSuppressTime + 1; // Not in Figure 38-3.
    vpi_get_delays(parallel, &invalid);
    EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
    for (const auto &time : untouched)
      EXPECT_EQ(time.low, UINT32_MAX);
    invalid.time_type = vpiSimTime;
    invalid.da = nullptr;
    vpi_get_delays(parallel, &invalid);
    EXPECT_EQ(vpi_chk_error(nullptr), vpiError);
    auto selectedInput = scan(vpiModPathIn, parallel);
    auto selectedOutput = scan(vpiModPathOut, parallel);
    ASSERT_EQ(selectedInput.size(), 1u);
    ASSERT_EQ(selectedOutput.size(), 1u);
    auto inputSelect =
        checkTerm(parallel, selectedInput[0], vpiInput, vpiNoEdge);
    auto outputSelect =
        checkTerm(parallel, selectedOutput[0], vpiOutput, vpiNoEdge);
    EXPECT_EQ(vpi_get(vpiType, inputSelect), vpiPartSelect);
    EXPECT_EQ(vpi_get(vpiType, outputSelect), vpiPartSelect);
    auto bus = lookup(prefix + ".bus");
    ASSERT_NE(bus, nullptr);
    auto busTerms = scan(vpiPathTerm, bus);
    ASSERT_EQ(busTerms.size(), 1u);
    compare(busTerms[0], selectedInput[0]);

    for (unsigned i : {1u, 2u}) {
      auto path = modulePaths[i];
      EXPECT_EQ(vpi_get(vpiPathType, path), vpiPathFull);
      EXPECT_EQ(vpi_get(vpiModPathHasIfNone, path), i == 2);
      auto inputs = scan(vpiModPathIn, path);
      auto outputs = scan(vpiModPathOut, path);
      ASSERT_EQ(inputs.size(), 2u);
      ASSERT_EQ(outputs.size(), 1u);
      compare(checkTerm(path, inputs[0], vpiInput, vpiNoEdge),
              lookup(prefix + ".a"));
      compare(checkTerm(path, inputs[1], vpiInput, vpiNoEdge),
              lookup(prefix + ".b"));
      compare(checkTerm(path, outputs[0], vpiOutput, vpiNoEdge),
              lookup(prefix + ".z"));
      auto condition = vpi_handle(vpiCondition, path);
      if (i == 1) {
        ASSERT_NE(condition, nullptr);
        EXPECT_EQ(vpi_get(vpiType, condition), vpiOperation);
        EXPECT_EQ(vpi_get(vpiOpType, condition), vpiLogAndOp);
        auto specparam = lookup(prefix + ".TC");
        ASSERT_NE(specparam, nullptr);
        EXPECT_EQ(vpi_get(vpiType, specparam), vpiSpecParam);
        compare(vpi_handle(vpiDelay, path), specparam);
        compare(vpi_handle(vpiInstance, specparam), instance);
        auto specparams = scan(vpiSpecParam, instance);
        EXPECT_TRUE(
            std::any_of(specparams.begin(), specparams.end(), [&](auto member) {
              return vpi_compare_objects(member, specparam);
            }));
        EXPECT_EQ(integerValue(specparam), 2);
        checkDelays(path, 3, false, false, {2000, 2000, 2000});
      } else {
        EXPECT_EQ(condition, nullptr);
        auto delay = vpi_handle(vpiDelay, path);
        ASSERT_NE(delay, nullptr);
        EXPECT_EQ(vpi_get(vpiOpType, delay), vpiMinTypMaxOp);
        EXPECT_EQ(integerValue(delay), 2);
        auto alternatives = scan(vpiOperand, delay);
        ASSERT_EQ(alternatives.size(), 3u);
        EXPECT_EQ(integerValue(alternatives[0]), 1);
        EXPECT_EQ(integerValue(alternatives[1]), 2);
        EXPECT_EQ(integerValue(alternatives[2]), 3);
        checkDelays(path, 1, false, false, {2000});
        checkDelays(path, 1, false, true, {1000, 2000, 3000});
      }
    }
    auto edgePath = modulePaths.back();
    EXPECT_EQ(vpi_get(vpiPolarity, edgePath), vpiUnknown);
    EXPECT_EQ(vpi_get(vpiDataPolarity, edgePath), vpiNegative);
    auto list = vpi_handle(vpiDelay, edgePath);
    ASSERT_NE(list, nullptr);
    EXPECT_EQ(vpi_get(vpiOpType, list), vpiListOp);
    auto authored = scan(vpiOperand, list);
    ASSERT_EQ(authored.size(), 6u);
    compare(authored[0], lookup(prefix + ".TR"));
    compare(authored[1], lookup(prefix + ".TF"));
    s_vpi_value real{};
    real.format = vpiRealVal;
    vpi_get_value(authored[1], &real);
    EXPECT_EQ(vpi_chk_error(nullptr), 0);
    EXPECT_DOUBLE_EQ(real.value.real, 7.0);
    EXPECT_EQ(vpi_get(vpiOpType, authored[2]), vpiMinTypMaxOp);
    auto alternatives = scan(vpiOperand, authored[2]);
    ASSERT_EQ(alternatives.size(), 3u);
    EXPECT_EQ(integerValue(alternatives[0]), 7);
    EXPECT_EQ(integerValue(alternatives[1]), 8);
    EXPECT_EQ(integerValue(alternatives[2]), 9);
    checkDelays(edgePath, 12, false, false,
                {6000, 7000, 8000, 9000, 10000, 11000, 6000, 9000, 7000, 11000,
                 10000, 9000});
    checkDelays(edgePath, 6, true, false,
                {6000, 1000, 2000, 7000, 1000, 2000, 8000, 1000, 2000, 9000,
                 1000, 2000, 10000, 1000, 2000, 11000, 1000, 2000});
    checkDelays(edgePath, 1, false, false, {6000});
    checkDelays(edgePath, 2, false, false, {6000, 7000});
    checkDelays(edgePath, 3, false, false, {6000, 7000, 8000});
    constexpr std::array<std::array<uint32_t, 3>, 6> delayCorners{
        {{6000, 6000, 6000},
         {7000, 7000, 7000},
         {7000, 8000, 9000},
         {9000, 9000, 9000},
         {10000, 10000, 10000},
         {11000, 11000, 11000}}};
    llvm::SmallVector<uint32_t, 54> timing;
    for (auto delays : delayCorners) {
      llvm::append_range(timing, delays);
      timing.append(3, 1000);
      timing.append(3, 2000);
    }
    checkDelays(edgePath, 6, true, true, timing);
    auto inputs = scan(vpiModPathIn, edgePath);
    auto outputs = scan(vpiModPathOut, edgePath);
    auto data = scan(vpiModDataPathIn, edgePath);
    ASSERT_EQ(inputs.size(), 1u);
    ASSERT_EQ(outputs.size(), 1u);
    ASSERT_EQ(data.size(), 1u);
    compare(checkTerm(edgePath, inputs[0], vpiInput, vpiPosedge),
            lookup(prefix + ".clk"));
    compare(checkTerm(edgePath, outputs[0], vpiOutput, vpiNoEdge),
            lookup(prefix + ".q"));
    compare(checkTerm(edgePath, data[0], vpiInput, vpiNoEdge),
            lookup(prefix + ".d"));
  }
}

TEST(GeneratedDesignDatabase, ModulePathDelayCorners) {
  using namespace talos::reflection;
  talos::EncodedSimulationDesign encoded;
  talos_rt_execution_descriptor_v1 execution{};
  const char *corner = std::getenv("TALOS_TEST_CORNER");
  ASSERT_NE(corner, nullptr);
  unsigned selected = std::string_view(corner) == "min"   ? 0
                      : std::string_view(corner) == "typ" ? 1
                                                          : 2;
  ASSERT_NO_FATAL_FAILURE(encodeSourceTimingFixture(
      encoded, execution, selected == 0 ? "read" : "full"));

  const auto &image = encoded.designDatabase;
  HeaderView header(image.data());
  SemanticDirectoryView directory(image.data() + header.getReserved());
  uint64_t cornerMap = 0;
  unsigned phaseRecords = 0;
  for (uint64_t i = 0; i != directory.getFrozenValueCount(); ++i) {
    FrozenValueView frozen(image.data() + directory.getFrozenValueOffset() +
                           i * FrozenValueLayout.size);
    if (!isVPIPathTiming(frozen.getKindAndFlags()) ||
        !(frozen.getKindAndFlags() & pathTimingCornerMap))
      continue;
    ++phaseRecords;
    if (frozen.getBitWidth() == 128) {
      // The active delay/reject/error are already present among the nine
      // corner banks. Store those banks once and one 8-byte map.
      EXPECT_EQ(frozen.getPayloadSize(), 9 * 16 + 8);
      cornerMap = directory.getFrozenValuePayloadOffset() +
                  frozen.getPayloadOffset() + frozen.getPayloadSize() - 8;
    }
  }
  EXPECT_EQ(phaseRecords, 2u);
  ASSERT_NE(cornerMap, 0u);
  auto rejects = [&](auto malformed) {
    HeaderWriter(malformed.data())
        .setChecksum(talos_stable_image_checksum(
            malformed.data(), malformed.size(), field::HeaderChecksum));
    auto invalid = execution;
    invalid.design_database = malformed.data();
    EXPECT_EQ(talos_rt_v1_design_validate(&invalid), TALOS_RT_INVALID_DESIGN);
  };
  auto malformed = image;
  malformed[cornerMap] = (malformed[cornerMap] & 0xf0) | 14;
  rejects(std::move(malformed));
  // Rotate only the delay indices. All banks are valid and still referenced,
  // but the active delays and pulse limits differ in their selected corner.
  malformed = image;
  uint64_t map = detail::readU64LE(malformed.data() + cornerMap);
  uint64_t rotated = ((map & 0xf) << 8) | ((map >> 4) & 0xff);
  detail::writeU64LE(malformed.data() + cornerMap,
                     (map & ~UINT64_C(0xfff)) | rotated);
  rejects(std::move(malformed));

  talos_rt_context *raw = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&execution, &raw),
            TALOS_RT_OK);
  std::unique_ptr<talos_rt_context, decltype(&talos_rt_v1_context_destroy)>
      runtime(raw, talos_rt_v1_context_destroy);
  ASSERT_EQ(talos_rt_v1_vpi_startup(raw, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(raw), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(raw), TALOS_RT_OK);
  char top[] = "top";
  auto instance = vpi_handle_by_name(top, nullptr);
  ASSERT_NE(instance, nullptr);
  auto paths = vpi_iterate(vpiModPath, instance);
  ASSERT_NE(paths, nullptr);
  auto pair = vpi_scan(paths), clamped = vpi_scan(paths),
       mixed = vpi_scan(paths);
  ASSERT_NE(pair, nullptr);
  ASSERT_NE(clamped, nullptr);
  ASSERT_NE(mixed, nullptr);
  EXPECT_EQ(vpi_scan(paths), nullptr);
  auto check = [](vpiHandle path, int count, bool mtm, bool pulse,
                  mlir::ArrayRef<uint32_t> expected) {
    std::array<s_vpi_time, 18> output{};
    for (auto &time : output)
      time.low = UINT32_MAX;
    s_vpi_delay query{};
    query.da = output.data();
    query.no_of_delays = count;
    query.mtm_flag = mtm;
    query.pulsere_flag = pulse;
    query.time_type = vpiSimTime;
    vpi_get_delays(path, &query);
    ASSERT_EQ(vpi_chk_error(nullptr), 0);
    for (size_t i = 0; i != expected.size(); ++i) {
      EXPECT_EQ(output[i].type, vpiSimTime);
      EXPECT_EQ(output[i].high, 0u);
      EXPECT_EQ(output[i].low, expected[i]) << i;
    }
    for (size_t i = expected.size(); i != output.size(); ++i)
      EXPECT_EQ(output[i].low, UINT32_MAX);
  };
  check(pair, 2, true, true,
        {3000, 5000, 7000, 1500, 2500, 3500, 2250, 3750, 5250, 10000, 10000,
         10000, 5000, 5000, 5000, 7500, 7500, 7500});
  check(pair, 2, false, false, {3000u + 2000u * selected, 10000});
  check(clamped, 1, true, false, {0, 0, 2000});
  check(clamped, 1, false, false, {selected == 2 ? 2000u : 0u});
  constexpr std::array<uint32_t, 3> mixedActive{22000, 150000, 200000};
  check(mixed, 1, false, false, {mixedActive[selected]});

  // The active minimum arm's explicit 8-bit cast does not narrow the other
  // arms. Those alternatives need independently rebound enclosing arithmetic.
  std::array<s_vpi_time, 3> unknown{};
  for (auto &time : unknown)
    time.low = UINT32_MAX;
  s_vpi_delay query{};
  query.da = unknown.data();
  query.no_of_delays = 1;
  query.time_type = vpiSimTime;
  query.mtm_flag = 1;
  vpi_get_delays(mixed, &query);
  EXPECT_EQ(vpi_chk_error(nullptr), vpiNotice);
  for (const auto &time : unknown)
    EXPECT_EQ(time.low, UINT32_MAX);
}

TEST(GeneratedDesignDatabase, ModulePathSDFDelayCorners) {
  talos::EncodedSimulationDesign encoded;
  talos_rt_execution_descriptor_v1 execution{};
  const char *corner = std::getenv("TALOS_TEST_CORNER");
  ASSERT_NE(corner, nullptr);
  unsigned selected = std::string_view(corner) == "min"   ? 0
                      : std::string_view(corner) == "typ" ? 1
                                                          : 2;
  ASSERT_NO_FATAL_FAILURE(encodeSourceTimingFixture(
      encoded, execution, selected == 0 ? "read" : "full"));
  talos_rt_context *raw = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&execution, &raw),
            TALOS_RT_OK);
  std::unique_ptr<talos_rt_context, decltype(&talos_rt_v1_context_destroy)>
      runtime(raw, talos_rt_v1_context_destroy);
  ASSERT_EQ(talos_rt_v1_vpi_startup(raw, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(raw), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(raw), TALOS_RT_OK);

  using Corners = std::array<uint32_t, 6>;
  auto check = [&](vpiHandle path, Corners expected,
                   std::optional<Corners> reject = {},
                   std::optional<Corners> error = {}) {
    ASSERT_NE(path, nullptr);
    std::array<s_vpi_time, 18> output{};
    s_vpi_delay query{};
    query.da = output.data();
    query.no_of_delays = 2;
    query.time_type = vpiSimTime;
    query.mtm_flag = 1;
    query.pulsere_flag = 1;
    vpi_get_delays(path, &query);
    ASSERT_EQ(vpi_chk_error(nullptr), 0);
    std::array banks{expected, reject.value_or(expected),
                     error.value_or(expected)};
    for (unsigned delay = 0; delay != 2; ++delay)
      for (unsigned bank = 0; bank != banks.size(); ++bank)
        for (unsigned phase = 0; phase != 3; ++phase) {
          auto &value = output[(delay * banks.size() + bank) * 3 + phase];
          EXPECT_EQ(value.type, vpiSimTime);
          EXPECT_EQ(value.high, 0u);
          EXPECT_EQ(value.low, banks[bank][delay * 3 + phase]);
        }
    query.mtm_flag = 0;
    vpi_get_delays(path, &query);
    ASSERT_EQ(vpi_chk_error(nullptr), 0);
    for (unsigned delay = 0; delay != 2; ++delay)
      for (unsigned bank = 0; bank != banks.size(); ++bank)
        EXPECT_EQ(output[delay * banks.size() + bank].low,
                  banks[bank][delay * 3 + selected]);
  };
  auto checkInstance = [&](const char *name, Corners first, Corners second,
                           Corners cast, std::optional<Corners> reject = {},
                           std::optional<Corners> error = {}) {
    auto instance = vpi_handle_by_name(const_cast<char *>(name), nullptr);
    ASSERT_NE(instance, nullptr);
    auto paths = vpi_iterate(vpiModPath, instance);
    ASSERT_NE(paths, nullptr);
    check(vpi_scan(paths), first);
    auto sparse = vpi_scan(paths);
    check(sparse, second);
    if (std::string_view(name) == "top.follow") {
      // A hole can leave a derived transition unchanged. The effective
      // typical x-to-z value is the source's 30 ns, rather than 5 or 6 ns.
      std::array<s_vpi_time, 36> output{};
      s_vpi_delay query{};
      query.da = output.data();
      query.time_type = vpiSimTime;
      query.no_of_delays = 12;
      query.mtm_flag = 1;
      vpi_get_delays(sparse, &query);
      ASSERT_EQ(vpi_chk_error(nullptr), 0);
      constexpr std::array<uint32_t, 12> typical{5000, 6000, 5000,  5000,
                                                 6000, 6000, 5000,  5000,
                                                 6000, 6000, 30000, 5000};
      for (size_t i = 0; i != typical.size(); ++i)
        EXPECT_EQ(output[i * 3 + 1].low, typical[i]);
    }
    check(vpi_scan(paths), {2000, 3000, 4000, 2000, 3000, 4000}, reject, error);
    auto castPath = vpi_scan(paths);
    check(castPath, cast);
    auto authored = vpi_handle(vpiDelay, castPath);
    ASSERT_NE(authored, nullptr);
    s_vpi_value value{};
    value.format = vpiIntVal;
    vpi_get_value(authored, &value);
    EXPECT_EQ(vpi_chk_error(nullptr), 0);
    EXPECT_EQ(value.value.integer, static_cast<int32_t>(cast[selected] / 1000));
    EXPECT_EQ(vpi_scan(paths), nullptr);
  };
  // PATHPULSE caps the error limit at each corner's delay (32.7).
  // A pinned annotation selects the same SDF value at every corner,
  // while the path itself still has the three delays 2, 3 and 4.
  checkInstance("top.follow", {9500, 5000, 14500, 41000, 51000, 61000},
                {1000, 5000, 2000, 4000, 6000, 8000},
                {41000, 101000, 45000, 41000, 101000, 45000},
                Corners{1000, 3000, 3000, 1000, 3000, 3000},
                Corners{2000, 3000, 4000, 2000, 3000, 4000});
  checkInstance("top.pinned_min", {9500, 9500, 9500, 41000, 41000, 41000},
                {1000, 1000, 1000, 4000, 4000, 4000},
                {41000, 41000, 41000, 41000, 41000, 41000},
                Corners{1000, 1000, 1000, 1000, 1000, 1000},
                Corners{2000, 3000, 4000, 2000, 3000, 4000});
  checkInstance("top.pinned_typ", {3000, 5000, 7000, 51000, 51000, 51000},
                {3000, 5000, 7000, 6000, 6000, 6000},
                {101000, 101000, 101000, 101000, 101000, 101000});
}

TEST(GeneratedDesignDatabase, ModulePathSDFDelays) {
  talos::EncodedSimulationDesign encoded;
  talos_rt_execution_descriptor_v1 execution{};
  ASSERT_NO_FATAL_FAILURE(encodeSourceTimingFixture(encoded, execution));
  const talos_rt_dpi_scope_v1 scopes[] = {
      {0, UINT64_MAX, "$root", 5, -9, -12, 0},
      {1, 0, "top", 3, -8, -12, 0},
      {2, 1, "top.dut", 7, -9, -12, 0}};
  execution.dpi_scopes = scopes;
  execution.dpi_scope_count = std::size(scopes);
  execution.dpi_time_precision = -12;
  talos_rt_context *raw = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&execution, &raw),
            TALOS_RT_OK);
  std::unique_ptr<talos_rt_context, decltype(&talos_rt_v1_context_destroy)>
      runtime(raw, talos_rt_v1_context_destroy);
  ASSERT_EQ(talos_rt_v1_vpi_startup(raw, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(raw), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(raw), TALOS_RT_OK);
  char name[] = "top.dut";
  auto instance = vpi_handle_by_name(name, nullptr);
  ASSERT_NE(instance, nullptr);
  auto paths = vpi_iterate(vpiModPath, instance);
  ASSERT_NE(paths, nullptr);
  auto path = vpi_scan(paths);
  ASSERT_NE(path, nullptr);
  EXPECT_EQ(vpi_scan(paths), nullptr);
  auto authored = vpi_handle(vpiDelay, path);
  ASSERT_NE(authored, nullptr);
  EXPECT_EQ(vpi_get(vpiOpType, authored), vpiListOp);
  auto operands = vpi_iterate(vpiOperand, authored);
  ASSERT_NE(operands, nullptr);
  auto first = vpi_scan(operands), second = vpi_scan(operands);
  ASSERT_NE(first, nullptr);
  ASSERT_NE(second, nullptr);
  EXPECT_EQ(vpi_scan(operands), nullptr);
  auto params = vpi_iterate(vpiSpecParam, instance);
  ASSERT_NE(params, nullptr);
  auto specparam = vpi_scan(params);
  ASSERT_NE(specparam, nullptr);
  EXPECT_EQ(vpi_compare_objects(first, specparam), 1);
  EXPECT_EQ(vpi_scan(params), nullptr);
  s_vpi_value value{};
  value.format = vpiIntVal;
  vpi_get_value(first, &value);
  EXPECT_EQ(value.value.integer, 3);
  vpi_get_value(second, &value);
  EXPECT_EQ(value.value.integer, 4);
  const char *decompiled = vpi_get_str(vpiDecompile, authored);
  ASSERT_NE(decompiled, nullptr);
  EXPECT_STREQ(decompiled, "T , T + 1");
  std::array<s_vpi_time, 6> values{};
  s_vpi_delay request{};
  request.da = values.data();
  request.no_of_delays = 2;
  request.time_type = vpiSimTime;
  request.pulsere_flag = 1;
  vpi_get_delays(path, &request);
  EXPECT_EQ(vpi_chk_error(nullptr), 0);
  constexpr std::array<uint32_t, 6> ticks{3000, 1500, 3000, 4000, 2200, 4000};
  for (size_t i = 0; i != values.size(); ++i) {
    EXPECT_EQ(values[i].type, vpiSimTime);
    EXPECT_EQ(values[i].high, 0u);
    EXPECT_EQ(values[i].low, ticks[i]);
  }
  request.time_type = vpiScaledRealTime;
  vpi_get_delays(path, &request);
  EXPECT_EQ(vpi_chk_error(nullptr), 0);
  const std::array<double, 6> scaled{3, 1.5, 3, 4, 2.2, 4};
  for (size_t i = 0; i != values.size(); ++i) {
    EXPECT_EQ(values[i].type, vpiScaledRealTime);
    EXPECT_DOUBLE_EQ(values[i].real, scaled[i]);
  }
  request.mtm_flag = 1;
  std::array<s_vpi_time, 18> corners{};
  request.da = corners.data();
  vpi_get_delays(path, &request);
  ASSERT_EQ(vpi_chk_error(nullptr), 0);
  for (unsigned index = 0; index != scaled.size(); ++index)
    for (unsigned phase = 0; phase != 3; ++phase)
      EXPECT_DOUBLE_EQ(corners[index * 3 + phase].real, scaled[index]);
}

TEST(GeneratedDesignDatabase, ModulePathSDFPulseOrder) {
  using namespace talos::reflection;
  talos::EncodedSimulationDesign encoded;
  talos_rt_execution_descriptor_v1 execution{};
  ASSERT_NO_FATAL_FAILURE(encodeSourceTimingFixture(encoded, execution));
  const auto &image = encoded.designDatabase;
  HeaderView header(image.data());
  SemanticDirectoryView directory(image.data() + header.getReserved());
  std::vector<uint32_t> widths;
  for (uint64_t i = 0; i != directory.getFrozenValueCount(); ++i) {
    FrozenValueView frozen(image.data() + directory.getFrozenValueOffset() +
                           i * FrozenValueLayout.size);
    if (isVPIPathTiming(frozen.getKindAndFlags()))
      widths.push_back(frozen.getBitWidth());
  }
  llvm::sort(widths);
  EXPECT_EQ(widths, (std::vector<uint32_t>{64, 64, 64, 64, 64, 64, 768}));

  talos_rt_context *raw = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&execution, &raw),
            TALOS_RT_OK);
  std::unique_ptr<talos_rt_context, decltype(&talos_rt_v1_context_destroy)>
      runtime(raw, talos_rt_v1_context_destroy);
  ASSERT_EQ(talos_rt_v1_vpi_startup(raw, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(raw), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(raw), TALOS_RT_OK);
  char instanceName[] = "top.dut";
  auto dut = vpi_handle_by_name(instanceName, nullptr);
  ASSERT_NE(dut, nullptr);
  auto paths = vpi_iterate(vpiModPath, dut);
  ASSERT_NE(paths, nullptr);
  auto check = [&](llvm::ArrayRef<uint32_t> delays,
                   llvm::ArrayRef<uint32_t> reject,
                   llvm::ArrayRef<uint32_t> error) {
    vpiHandle path = vpi_scan(paths);
    ASSERT_NE(path, nullptr);
    std::array<s_vpi_time, 108> output{};
    s_vpi_delay query{};
    query.da = output.data();
    query.no_of_delays = delays.size();
    query.time_type = vpiSimTime;
    query.mtm_flag = 1;
    query.pulsere_flag = 1;
    vpi_get_delays(path, &query);
    ASSERT_EQ(vpi_chk_error(nullptr), 0);
    for (size_t transition = 0; transition != delays.size(); ++transition) {
      uint32_t values[] = {delays[transition], reject[transition],
                           error[transition]};
      for (size_t bank = 0; bank != 3; ++bank)
        for (size_t phase = 0; phase != 3; ++phase) {
          auto &time = output[transition * 9 + bank * 3 + phase];
          EXPECT_EQ(time.type, vpiSimTime);
          EXPECT_EQ(time.high, 0u);
          EXPECT_EQ(time.low, values[bank] * 1000)
              << "transition " << transition << ", bank " << bank;
        }
    }
    vpi_release_handle(path);
  };
  check({20}, {5}, {10});
  check({20}, {3}, {5});
  check({8}, {0}, {0});
  check({10, 24, 12, 10, 12, 24, 8, 10, 12, 24, 12, 10},
        {3, 4, 3, 3, 3, 4, 2, 3, 3, 4, 3, 3},
        {5, 6, 6, 5, 6, 6, 4, 5, 4, 6, 6, 5});
  check({2000000}, {500001}, {1000000});
  check({7}, {2}, {2});
  // An empty update and an unannotated path share the same local-precision
  // defaults, including the reject limit's half-nanosecond tie.
  check({2}, {1}, {1});
  check({2}, {1}, {1});
  EXPECT_EQ(vpi_scan(paths), nullptr);
  vpi_release_handle(dut);
}

TEST(GeneratedDesignDatabase, ModulePathSDFLabelOrder) {
  talos::EncodedSimulationDesign encoded;
  talos_rt_execution_descriptor_v1 execution{};
  const char *phase = std::getenv("TALOS_TEST_CORNER");
  ASSERT_NE(phase, nullptr);
  unsigned selected = std::string_view(phase) == "min"   ? 0
                      : std::string_view(phase) == "typ" ? 1
                                                         : 2;
  ASSERT_NO_FATAL_FAILURE(encodeSourceTimingFixture(
      encoded, execution, selected == 0 ? "read" : "full"));
  talos_rt_context *raw = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&execution, &raw),
            TALOS_RT_OK);
  std::unique_ptr<talos_rt_context, decltype(&talos_rt_v1_context_destroy)>
      runtime(raw, talos_rt_v1_context_destroy);
  ASSERT_EQ(talos_rt_v1_vpi_startup(raw, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(raw), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(raw), TALOS_RT_OK);
  char name[] = "top.dut";
  auto instance = vpi_handle_by_name(name, nullptr);
  ASSERT_NE(instance, nullptr);
  auto paths = vpi_iterate(vpiModPath, instance);
  ASSERT_NE(paths, nullptr);
  using Bank = std::array<uint32_t, 3>;
  auto check = [&](llvm::ArrayRef<Bank> delays, llvm::ArrayRef<Bank> reject,
                   llvm::ArrayRef<Bank> error) {
    auto path = vpi_scan(paths);
    ASSERT_NE(path, nullptr);
    std::array<s_vpi_time, 108> output{};
    s_vpi_delay query{};
    query.da = output.data();
    query.no_of_delays = delays.size();
    query.time_type = vpiSimTime;
    query.mtm_flag = query.pulsere_flag = 1;
    vpi_get_delays(path, &query);
    ASSERT_EQ(vpi_chk_error(nullptr), 0);
    const std::array banks{delays, reject, error};
    for (size_t transition = 0; transition != delays.size(); ++transition)
      for (unsigned bank = 0; bank != banks.size(); ++bank)
        for (unsigned i = 0; i != 3; ++i) {
          auto &time = output[transition * 9 + bank * 3 + i];
          EXPECT_EQ(time.type, vpiSimTime);
          EXPECT_EQ(time.high, 0u);
          EXPECT_EQ(time.low, banks[bank][transition][i])
              << "transition " << transition << ", bank " << bank << ", corner "
              << i;
        }
    query.mtm_flag = 0;
    vpi_get_delays(path, &query);
    ASSERT_EQ(vpi_chk_error(nullptr), 0);
    for (size_t transition = 0; transition != delays.size(); ++transition)
      for (unsigned bank = 0; bank != banks.size(); ++bank)
        EXPECT_EQ(output[transition * 3 + bank].low,
                  banks[bank][transition][selected]);
    vpi_release_handle(path);
  };
  auto same = [](uint32_t ns) -> Bank {
    return {ns * 1000, ns * 1000, ns * 1000};
  };
  const std::array<Bank, 12> prior{same(5), same(8), same(1), same(7),
                                   same(8), same(8), same(1), same(7),
                                   same(8), same(8), same(8), same(7)};
  check({same(9), same(8), same(1), same(9), same(8), same(8), same(9), same(9),
         same(8), same(8), same(8), same(9)},
        prior, prior);
  check({Bank{9000, 12000, 13000}}, {Bank{11000, 12000, 13000}},
        {Bank{11000, 12000, 13000}});
  check({same(12)}, {same(12)}, {same(12)});
  check({same(10)}, {same(4)}, {same(7)});
  check({same(10)}, {Bank{1500, 1500, 1500}}, {same(7)});
  check({same(4)}, {same(21)}, {same(21)});
  // A LABEL that changes only an inactive pulse field still contributes
  // to the min/typ/max bank when the selected path has no SDF updates.
  check({same(12)}, {Bank{6000, 3000, 4000}}, {same(8)});
  auto independent = vpi_scan(paths);
  ASSERT_NE(independent, nullptr);
  std::array<s_vpi_time, 6> independentTimes{};
  s_vpi_delay query{};
  query.da = independentTimes.data();
  query.no_of_delays = 2;
  query.time_type = vpiSimTime;
  query.pulsere_flag = 1;
  vpi_get_delays(independent, &query);
  ASSERT_EQ(vpi_chk_error(nullptr), 0);
  // LABEL A affects the rise expression. The unrelated fall expression
  // must still increment its original value of M from 5ns to 7ns.
  const std::array<uint32_t, 6> expected{9000, 9000, 9000, 7000, 7000, 7000};
  for (auto [time, ticks] : llvm::zip_equal(independentTimes, expected))
    EXPECT_EQ(time.low, ticks);
  vpi_release_handle(independent);
  EXPECT_EQ(vpi_scan(paths), nullptr);
  vpi_release_handle(instance);

  for (auto [path, expected] :
       {std::pair{"top.dut.B", 12}, std::pair{"top.dut.M", 7}}) {
    auto specparam = vpi_handle_by_name(const_cast<char *>(path), nullptr);
    ASSERT_NE(specparam, nullptr);
    EXPECT_EQ(vpi_get(vpiType, specparam), vpiSpecParam);
    s_vpi_value value{};
    value.format = vpiIntVal;
    vpi_get_value(specparam, &value);
    EXPECT_EQ(vpi_chk_error(nullptr), 0);
    EXPECT_EQ(value.value.integer, expected);
    vpi_release_handle(specparam);
  }
}

TEST(GeneratedDesignDatabase, AuthoredPathPulseCorners) {
  using namespace talos::reflection;
  talos::EncodedSimulationDesign encoded;
  talos_rt_execution_descriptor_v1 execution{};
  const char *corner = std::getenv("TALOS_TEST_CORNER");
  ASSERT_NE(corner, nullptr);
  unsigned active = std::string_view(corner) == "min"   ? 0
                    : std::string_view(corner) == "typ" ? 1
                                                        : 2;
  ASSERT_NO_FATAL_FAILURE(encodeSourceTimingFixture(
      encoded, execution, active == 0 ? "read" : "full"));
  const auto &image = encoded.designDatabase;
  HeaderView header(image.data());
  SemanticDirectoryView directory(image.data() + header.getReserved());
  unsigned invariantPulses = 0;
  for (uint64_t i = 0; i != directory.getFrozenValueCount(); ++i) {
    FrozenValueView value(image.data() + directory.getFrozenValueOffset() +
                          i * FrozenValueLayout.size);
    if (isVPIPathTiming(value.getKindAndFlags()) &&
        (value.getKindAndFlags() & pathTimingPulseInvariant)) {
      ++invariantPulses;
      EXPECT_EQ(value.getBitWidth(), 64u);
      EXPECT_FALSE(value.getKindAndFlags() & pathTimingCornerMap);
    }
  }
  EXPECT_EQ(invariantPulses, 1u);

  talos_rt_context *raw = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&execution, &raw),
            TALOS_RT_OK);
  std::unique_ptr<talos_rt_context, decltype(&talos_rt_v1_context_destroy)>
      runtime(raw, talos_rt_v1_context_destroy);
  ASSERT_EQ(talos_rt_v1_vpi_startup(raw, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(raw), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(raw), TALOS_RT_OK);

  using Bank = std::array<uint32_t, 3>;
  auto check = [&](vpiHandle paths, Bank delay, Bank reject, Bank error,
                   bool retained = true) {
    auto path = vpi_scan(paths);
    ASSERT_NE(path, nullptr);
    std::array<s_vpi_time, 9> times{};
    s_vpi_delay query{};
    query.da = times.data();
    query.no_of_delays = 1;
    query.time_type = vpiSimTime;
    query.mtm_flag = query.pulsere_flag = 1;
    vpi_get_delays(path, &query);
    if (!retained) {
      EXPECT_EQ(vpi_chk_error(nullptr), vpiNotice);
      for (const auto &time : times)
        EXPECT_EQ(time.type, 0);
      query.pulsere_flag = 0;
      vpi_get_delays(path, &query);
    }
    ASSERT_EQ(vpi_chk_error(nullptr), 0);
    std::array banks{delay, reject, error};
    for (size_t bank = 0; bank != (retained ? 3u : 1u); ++bank)
      for (size_t i = 0; i != delay.size(); ++i) {
        const auto &time = times[bank * 3 + i];
        EXPECT_EQ(time.type, vpiSimTime);
        EXPECT_EQ(time.high, 0u);
        EXPECT_EQ(time.low, banks[bank][i])
            << "bank " << bank << ", corner " << i;
      }
    query.mtm_flag = 0;
    query.pulsere_flag = 1;
    vpi_get_delays(path, &query);
    ASSERT_EQ(vpi_chk_error(nullptr), 0);
    for (size_t bank = 0; bank != banks.size(); ++bank)
      EXPECT_EQ(times[bank].low, banks[bank][active]);
    vpi_release_handle(path);
  };
  auto same = [](uint32_t ticks) -> Bank { return {ticks, ticks, ticks}; };
  for (bool annotated : {false, true}) {
    char plain[] = "top.plain", withSDF[] = "top.annotated";
    SCOPED_TRACE(annotated ? withSDF : plain);
    auto instance = vpi_handle_by_name(annotated ? withSDF : plain, nullptr);
    ASSERT_NE(instance, nullptr);
    auto paths = vpi_iterate(vpiModPath, instance);
    ASSERT_NE(paths, nullptr);
    check(paths, same(10000), {1000, 1500, 2000}, {3000, 4600, 6000});
    check(paths, annotated ? same(18000) : Bank{15000, 16000, 17000},
          {1000, 2000, 3000},
          annotated ? Bank{7000, 8000, 9000} : Bank{1000, 2000, 3000});
    check(paths, same(12000), {1000, 2000, 3000}, {4000, 5000, 6000});
    // The source error expression is opaque to alternate-corner evaluation.
    // An explicit SDF error bank recovers it while keeping the reject values.
    check(paths, same(10000), {1000, 2000, 3000},
          annotated ? Bank{7000, 8000, 9000} : same(6000), annotated);
    check(paths, same(13000), {4000, 5000, 6000}, {4000, 5000, 6000});
    check(paths, same(14000), {1000, 3000, 3000}, {4000, 5000, 7000});
    // The function's fixed return type still proves the error bank, so an
    // SDF reject-only update can recover the opposite missing field.
    check(paths, same(12000), annotated ? Bank{4000, 5000, 6000} : same(2000),
          {6000, 7000, 8000}, annotated);
    check(paths, same(20000), same(5000), same(6000));
    EXPECT_EQ(vpi_scan(paths), nullptr);
    vpi_release_handle(instance);
  }
}

TEST(GeneratedDesignDatabase, InterfaceModulePathOwner) {
  talos::EncodedSimulationDesign encoded;
  talos_rt_execution_descriptor_v1 execution{};
  ASSERT_NO_FATAL_FAILURE(encodeSourceTimingFixture(encoded, execution));
  talos_rt_context *raw = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&execution, &raw),
            TALOS_RT_OK);
  std::unique_ptr<talos_rt_context, decltype(&talos_rt_v1_context_destroy)>
      runtime(raw, talos_rt_v1_context_destroy);
  ASSERT_EQ(talos_rt_v1_vpi_startup(raw, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(raw), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(raw), TALOS_RT_OK);
  char name[] = "top.i";
  auto iface = vpi_handle_by_name(name, nullptr);
  ASSERT_NE(iface, nullptr);
  auto paths = vpi_iterate(vpiModPath, iface);
  ASSERT_NE(paths, nullptr);
  auto path = vpi_scan(paths);
  ASSERT_NE(path, nullptr);
  EXPECT_EQ(vpi_scan(paths), nullptr);
  auto owner = vpi_handle(vpiInstance, path);
  ASSERT_NE(owner, nullptr);
  EXPECT_EQ(vpi_compare_objects(owner, iface), 1);
  EXPECT_EQ(vpi_handle(vpiModule, path), nullptr);
  auto inputs = vpi_iterate(vpiModPathIn, path);
  ASSERT_NE(inputs, nullptr);
  auto input = vpi_scan(inputs);
  ASSERT_NE(input, nullptr);
  EXPECT_EQ(vpi_get(vpiEdge, input), vpiPosedge);
  EXPECT_EQ(vpi_scan(inputs), nullptr);
  EXPECT_EQ(vpi_iterate(vpiModDataPathIn, path), nullptr);
}

TEST(GeneratedDesignDatabase, EventTriggerRelations) {
  using namespace talos;
  using namespace talos::reflection;
  EncodedSimulationDesign encoded;
  talos_rt_execution_descriptor_v1 execution{};
  ASSERT_NO_FATAL_FAILURE(encodeSourceTimingFixture(encoded, execution));
  const auto &image = encoded.designDatabase;
  HeaderView header(image.data());
  SemanticDirectoryView directory(image.data() + header.getReserved());
  // Offset owns the only expression node. The triggers retain event identities
  // directly, including the constant selects.
  ASSERT_EQ(directory.getExpressionNodeCount(), 1u);
  ASSERT_EQ(directory.getExpressionRootBindingCount(), 1u);
  ExpressionRootBindingView root(image.data() +
                                 directory.getExpressionRootBindingOffset());
  EXPECT_EQ(root.getSelector(), vpiExpr);
  EXPECT_EQ(root.getMode(), expressionRootDefinitionMember);
  ASSERT_LT(root.getOwnerIndexAndTable(), directory.getDefinitionMemberCount());
  DefinitionMemberView owner(
      image.data() + directory.getDefinitionMemberOffset() +
      root.getOwnerIndexAndTable() * DefinitionMemberLayout.size);
  EXPECT_EQ(owner.getVPIKind(), vpiParameter);
  EXPECT_STREQ(reinterpret_cast<const char *>(
                   image.data() + header.getStringOffset() + owner.getName()),
               "Offset");
  ExpressionNodeView node(image.data() + directory.getExpressionNodeOffset());
  EXPECT_EQ(node.getKind(), vpiConstant);
  uint64_t blocking = 0, begin = 0;
  unsigned triggers = 0, blockingTriggers = 0;
  for (uint64_t index = 0; index != header.getStatementCount(); ++index) {
    uint64_t offset =
        header.getStatementOffset() + index * StatementLayout.size;
    StatementView statement(image.data() + offset);
    if (statement.getVPIKind() == vpiEventStmt) {
      ++triggers;
      EXPECT_NE(statement.getFlags() & statementEventBlockingKnown, 0u);
      if (statement.getFlags() & statementEventBlocking) {
        ++blockingTriggers;
        blocking = offset;
      }
    } else if (statement.getVPIKind() == vpiBegin) {
      begin = offset;
    }
  }
  EXPECT_EQ(triggers, 7u);
  EXPECT_EQ(blockingTriggers, 4u);
  ASSERT_NE(blocking, 0u);
  ASSERT_NE(begin, 0u);
  for (uint64_t i = 0; i != directory.getFixedPropertyCount(); ++i) {
    FixedPropertyView property(image.data() +
                               directory.getFixedPropertyOffset() +
                               i * FixedPropertyLayout.size);
    EXPECT_NE(property.getSelector(), vpiBlocking);
  }
  auto rejects = [&](uint64_t offset, uint16_t flags) {
    auto malformed = image;
    StatementWriter(malformed.data() + offset).setFlags(flags);
    HeaderWriter(malformed.data())
        .setChecksum(talos_stable_image_checksum(
            malformed.data(), malformed.size(), field::HeaderChecksum));
    auto invalid = execution;
    invalid.design_database = malformed.data();
    EXPECT_EQ(talos_rt_v1_design_validate(&invalid), TALOS_RT_INVALID_DESIGN);
  };
  rejects(blocking, statementEventBlocking);
  rejects(begin, statementEventBlockingKnown);

  talos_rt_context *raw = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&execution, &raw),
            TALOS_RT_OK);
  std::unique_ptr<talos_rt_context, decltype(&talos_rt_v1_context_destroy)>
      runtime(raw, talos_rt_v1_context_destroy);
  ASSERT_EQ(talos_rt_v1_vpi_startup(raw, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(raw), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(raw), TALOS_RT_OK);
  auto named = [](const char *name) {
    return vpi_handle_by_name(const_cast<char *>(name), nullptr);
  };
  auto task = named("top.trigger_events");
  ASSERT_NE(task, nullptr);
  auto body = vpi_handle(vpiStmt, task);
  ASSERT_NE(body, nullptr);
  auto statements = vpi_iterate(vpiStmt, body);
  ASSERT_NE(statements, nullptr);
  std::vector<std::pair<vpiHandle, int>> expected;
  for (auto [name, isBlocking] :
       {std::pair{"top.aliased", 1}, std::pair{"top.target.remote", 0},
        std::pair{"top.ready", 0}}) {
    auto event = named(name);
    ASSERT_NE(event, nullptr) << name;
    expected.emplace_back(event, isBlocking);
  }
  auto localArray = named("top.many");
  auto remoteArray = named("top.target.many");
  ASSERT_NE(localArray, nullptr);
  ASSERT_NE(remoteArray, nullptr);
  auto localElement = vpi_handle_by_index(localArray, 2);
  PLI_INT32 indices[] = {-1, 4};
  auto remoteElement = vpi_handle_by_multi_index(remoteArray, 2, indices);
  ASSERT_NE(localElement, nullptr);
  ASSERT_NE(remoteElement, nullptr);
  expected.emplace_back(localElement, 1);
  expected.emplace_back(remoteElement, 0);
  EXPECT_EQ(vpi_release_handle(localArray), 1);
  EXPECT_EQ(vpi_release_handle(remoteArray), 1);
  unsigned invalidIndices = 0;
  while (auto statement = vpi_scan(statements)) {
    EXPECT_EQ(vpi_get(vpiType, statement), vpiEventStmt);
    auto event = vpi_handle(vpiNamedEvent, statement);
    if (!event) {
      EXPECT_EQ(vpi_chk_error(nullptr), 0);
      EXPECT_EQ(vpi_get(vpiBlocking, statement), 1);
      EXPECT_EQ(vpi_release_handle(statement), 1);
      ++invalidIndices;
      continue;
    }
    EXPECT_EQ(vpi_get(vpiType, event), vpiNamedEvent);
    auto found =
        std::find_if(expected.begin(), expected.end(), [&](auto entry) {
          return vpi_compare_objects(event, entry.first);
        });
    ASSERT_NE(found, expected.end());
    EXPECT_EQ(vpi_get(vpiBlocking, statement), found->second);
    for (auto handle : {statement, event, found->first})
      EXPECT_EQ(vpi_release_handle(handle), 1);
    expected.erase(found);
  }
  EXPECT_EQ(invalidIndices, 2u);
  EXPECT_TRUE(expected.empty());
  EXPECT_EQ(vpi_release_handle(body), 1);
  EXPECT_EQ(vpi_release_handle(task), 1);
  EXPECT_EQ(talos_rt_v1_vpi_end_simulation(raw), TALOS_RT_OK);
}

TEST(GeneratedDesignDatabase, ProceduralDelayRelations) {
  using namespace talos::reflection;
  talos::EncodedSimulationDesign encoded;
  talos_rt_execution_descriptor_v1 execution{};
  ASSERT_NO_FATAL_FAILURE(encodeSourceTimingFixture(encoded, execution));
  const auto &image = encoded.designDatabase;
  HeaderView header(image.data());
  SemanticDirectoryView directory(image.data() + header.getReserved());
  uint64_t realNodeOffset = 0, timeNodeOffset = 0;
  for (uint64_t i = 0; i != directory.getExpressionNodeCount(); ++i) {
    uint64_t offset =
        directory.getExpressionNodeOffset() + i * ExpressionNodeLayout.size;
    ExpressionNodeView node(image.data() + offset);
    if (node.getKind() == vpiConstant && node.getCode() == vpiRealConst) {
      FrozenValueView value(image.data() + directory.getFrozenValueOffset() +
                            node.getFrozenValueIndex() *
                                FrozenValueLayout.size);
      std::string_view spelling(reinterpret_cast<const char *>(
          image.data() + header.getStringOffset() + value.getReserved()));
      if (spelling == "025E-1")
        realNodeOffset = offset;
    }
    if (node.getKind() == vpiConstant && node.getCode() == vpiTimeConst)
      timeNodeOffset = offset;
  }
  ASSERT_NE(realNodeOffset, 0u);
  ASSERT_NE(timeNodeOffset, 0u);
  ExpressionNodeView realNode(image.data() + realNodeOffset);
  ExpressionNodeView timeNode(image.data() + timeNodeOffset);
  EXPECT_NE(realNode.getSemanticTypeIndex(), timeNode.getSemanticTypeIndex());
  uint64_t frozenRealOffset =
      directory.getFrozenValueOffset() +
      realNode.getFrozenValueIndex() * FrozenValueLayout.size;
  FrozenValueView frozenReal(image.data() + frozenRealOffset);
  EXPECT_EQ(frozenReal.getKindAndFlags(),
            uint32_t(FrozenValueKind::RealLiteral));
  EXPECT_EQ(frozenReal.getPayloadSize(), 8u);
  auto rejects = [&](auto mutate) {
    auto malformed = image;
    mutate(malformed.data());
    HeaderWriter(malformed.data())
        .setChecksum(talos_stable_image_checksum(
            malformed.data(), malformed.size(), field::HeaderChecksum));
    auto invalid = execution;
    invalid.design_database = malformed.data();
    EXPECT_EQ(talos_rt_v1_design_validate(&invalid), TALOS_RT_INVALID_DESIGN);
  };
  rejects([&](uint8_t *data) {
    ExpressionNodeWriter(data + realNodeOffset)
        .setFrozenValueIndex(timeNode.getFrozenValueIndex());
  });
  rejects([&](uint8_t *data) {
    ExpressionNodeWriter(data + realNodeOffset)
        .setSemanticTypeIndex(timeNode.getSemanticTypeIndex());
  });
  rejects([&](uint8_t *data) {
    // Dropping the leading zero preserves the value but isn't an entry.
    FrozenValueWriter(data + frozenRealOffset)
        .setReserved(frozenReal.getReserved() + 1);
  });
  rejects([&](uint8_t *data) {
    // An unrelated, finite binary64 value would decompile incorrectly.
    uint8_t *payload = data + directory.getFrozenValuePayloadOffset() +
                       frozenReal.getPayloadOffset();
    payload[0] ^= 1;
  });
  rejects([&](uint8_t *data) {
    // A REAL tag with the time literal's spelling is not a real literal.
    uint64_t frozenTimeOffset =
        directory.getFrozenValueOffset() +
        timeNode.getFrozenValueIndex() * FrozenValueLayout.size;
    FrozenValueWriter(data + frozenRealOffset)
        .setReserved(
            FrozenValueView(image.data() + frozenTimeOffset).getReserved());
  });
  const talos_rt_dpi_scope_v1 scopes[] = {
      {0, UINT64_MAX, "$root", 5, -9, -12, 0},
      {1, 0, "top", 3, -9, -10, 0},
      {2, 1, "top.fine", 8, -9, -12, 0}};
  execution.dpi_scopes = scopes;
  execution.dpi_scope_count = std::size(scopes);
  execution.dpi_time_precision = -12;
  talos_rt_context *raw = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&execution, &raw),
            TALOS_RT_OK);
  std::unique_ptr<talos_rt_context, decltype(&talos_rt_v1_context_destroy)>
      runtime(raw, talos_rt_v1_context_destroy);
  ASSERT_EQ(talos_rt_v1_vpi_startup(raw, nullptr, 0), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_end_compile(raw), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_vpi_start_simulation(raw), TALOS_RT_OK);
  auto named = [](const char *name) {
    return vpi_handle_by_name(const_cast<char *>(name), nullptr);
  };
  auto intValue = [](vpiHandle handle) {
    s_vpi_value value{};
    value.format = vpiIntVal;
    vpi_get_value(handle, &value);
    EXPECT_EQ(vpi_chk_error(nullptr), 0);
    return value.value.integer;
  };
  auto realValue = [](vpiHandle handle) {
    s_vpi_value value{};
    value.format = vpiObjTypeVal;
    vpi_get_value(handle, &value);
    EXPECT_EQ(vpi_chk_error(nullptr), 0);
    EXPECT_EQ(value.format, vpiRealVal);
    return value.value.real;
  };
  auto expectRealLiteral = [&](vpiHandle handle, const char *spelling,
                               double expected) {
    EXPECT_EQ(vpi_get(vpiType, handle), vpiConstant);
    EXPECT_EQ(vpi_get(vpiConstType, handle), vpiRealConst);
    EXPECT_EQ(vpi_get(vpiSize, handle), 64);
    EXPECT_STREQ(vpi_get_str(vpiDecompile, handle), spelling);
    EXPECT_DOUBLE_EQ(realValue(handle), expected);
  };
  auto base = named("top.count_base");
  auto real = named("top.real_delay");
  ASSERT_NE(base, nullptr);
  ASSERT_NE(real, nullptr);
  s_vpi_value live{};
  live.format = vpiIntVal;
  live.value.integer = 4;
  vpi_put_value(base, &live, nullptr, vpiNoDelay);
  ASSERT_EQ(vpi_chk_error(nullptr), 0);
  s_vpi_value liveReal{};
  liveReal.format = vpiRealVal;
  liveReal.value.real = 2.25;
  vpi_put_value(real, &liveReal, nullptr, vpiNoDelay);
  ASSERT_EQ(vpi_chk_error(nullptr), 0);

  auto getDelays = [](vpiHandle control, int format, bool allPhases) {
    std::array<s_vpi_time, 3> values{};
    s_vpi_delay request{};
    request.da = values.data();
    request.no_of_delays = 1;
    request.time_type = format;
    request.mtm_flag = allPhases;
    vpi_get_delays(control, &request);
    EXPECT_EQ(vpi_chk_error(nullptr), 0);
    for (size_t i = 0; i != (allPhases ? 3u : 1u); ++i)
      EXPECT_EQ(values[i].type, format);
    return values;
  };
  auto exactTicks = [](const s_vpi_time &time) {
    return (uint64_t{time.high} << 32) | time.low;
  };
  auto expectTicks = [&](vpiHandle control, std::array<uint64_t, 3> expected) {
    auto values = getDelays(control, vpiSimTime, true);
    for (size_t i = 0; i != values.size(); ++i)
      EXPECT_EQ(exactTicks(values[i]), expected[i]);
  };
  auto expectRejected = [](vpiHandle control, int severity, int delayCount,
                           bool pulseLimits) {
    std::array<s_vpi_time, 18> sentinel{};
    sentinel.fill({vpiScaledRealTime, 0, 42, 3.5});
    s_vpi_delay request{};
    request.da = sentinel.data();
    request.no_of_delays = delayCount;
    request.time_type = vpiSimTime;
    request.mtm_flag = 1;
    request.pulsere_flag = pulseLimits;
    vpi_get_delays(control, &request);
    EXPECT_EQ(vpi_chk_error(nullptr), severity);
    for (const auto &time : sentinel) {
      EXPECT_EQ(time.low, 42u);
      EXPECT_EQ(time.real, 3.5);
      EXPECT_EQ(time.type, vpiScaledRealTime);
    }
  };

  auto task = named("top.delays");
  ASSERT_NE(task, nullptr);
  auto body = vpi_handle(vpiStmt, task);
  ASSERT_NE(body, nullptr);
  auto statements = vpi_iterate(vpiStmt, body);
  ASSERT_NE(statements, nullptr);
  unsigned additions = 0, intraAssignments = 0, oneSteps = 0, triples = 0,
           nestedTriples = 0, realDelay = 0, realLiterals = 0;
  while (auto statement = vpi_scan(statements)) {
    bool intra = vpi_get(vpiType, statement) == vpiAssignment;
    auto control = intra ? vpi_handle(vpiDelayControl, statement) : statement;
    ASSERT_NE(control, nullptr);
    EXPECT_EQ(vpi_get(vpiType, control), vpiDelayControl);
    auto delay = vpi_handle(vpiDelay, control);
    ASSERT_NE(delay, nullptr);
    auto controlled = vpi_handle(vpiStmt, control);
    if (intra) {
      ++intraAssignments;
      EXPECT_EQ(controlled, nullptr);
      EXPECT_EQ(vpi_get(vpiConstType, delay), vpiTimeConst);
      EXPECT_STREQ(vpi_get_str(vpiDecompile, delay), "2.75ns");
      expectTicks(control, {2800, 2800, 2800});
      EXPECT_DOUBLE_EQ(getDelays(control, vpiScaledRealTime, false)[0].real,
                       2.8);
      auto rhs = vpi_handle(vpiRhs, statement);
      ASSERT_NE(rhs, nullptr);
      EXPECT_EQ(vpi_compare_objects(delay, rhs), 0);
      EXPECT_EQ(intValue(rhs), 5);
      EXPECT_EQ(vpi_release_handle(rhs), 1);
      EXPECT_EQ(vpi_release_handle(control), 1);
    } else {
      ASSERT_NE(controlled, nullptr);
      auto delayKind = vpi_get(vpiType, delay);
      if (delayKind == vpiConstant &&
          vpi_get(vpiConstType, delay) == vpiRealConst) {
        ++realLiterals;
        expectRealLiteral(delay, "2.50", 2.5);
        expectTicks(control, {2500, 2500, 2500});
      } else if (delayKind == vpiConstant) {
        ++oneSteps;
        EXPECT_EQ(vpi_get(vpiConstType, delay), vpiOneStepConst);
        EXPECT_STREQ(vpi_get_str(vpiDecompile, delay), "1step");
        EXPECT_EQ(vpi_get(vpiType, controlled), vpiNullStmt);
        expectTicks(control, {1, 1, 1});
        EXPECT_DOUBLE_EQ(getDelays(control, vpiScaledRealTime, false)[0].real,
                         0.001);
      } else if (delayKind == vpiRealVar) {
        ++realDelay;
        EXPECT_EQ(vpi_compare_objects(delay, real), 1);
        expectTicks(control, {2300, 2300, 2300});
        // Scaling this value by ten produces the predecessor of half a tick.
        liveReal.value.real = 0x1.9999999999999p-5;
        vpi_put_value(real, &liveReal, nullptr, vpiNoDelay);
        EXPECT_EQ(vpi_chk_error(nullptr), 0);
        expectRejected(control, vpiNotice, 1, false);
      } else {
        EXPECT_EQ(vpi_get(vpiType, controlled), vpiAssignment);
        EXPECT_EQ(vpi_get(vpiType, delay), vpiOperation);
        int operation = vpi_get(vpiOpType, delay);
        auto operands = vpi_iterate(vpiOperand, delay);
        ASSERT_NE(operands, nullptr);
        if (operation == vpiAddOp) {
          auto first = vpi_scan(operands);
          auto second = vpi_scan(operands);
          ASSERT_NE(first, nullptr);
          ASSERT_NE(second, nullptr);
          if (vpi_get(vpiType, first) == vpiOperation) {
            ++nestedTriples;
            EXPECT_EQ(vpi_get(vpiOpType, first), vpiMinTypMaxOp);
            EXPECT_EQ(vpi_get(vpiOpType, second), vpiMinTypMaxOp);
            EXPECT_EQ(intValue(delay), 7);
            expectTicks(control, {3000, 7000, 11000});
            EXPECT_EQ(exactTicks(getDelays(control, vpiSimTime, false)[0]),
                      7000u);
          } else {
            ++additions;
            EXPECT_EQ(vpi_compare_objects(first, base), 1);
            EXPECT_EQ(intValue(second), 1);
            EXPECT_EQ(intValue(delay), 5);
            expectTicks(control, {5000, 5000, 5000});
            s_vpi_vecval unknown{0, 1};
            s_vpi_value x{};
            x.format = vpiVectorVal;
            x.value.vector = &unknown;
            vpi_put_value(base, &x, nullptr, vpiNoDelay);
            EXPECT_EQ(vpi_chk_error(nullptr), 0);
            expectTicks(control, {0, 0, 0});
            vpi_put_value(base, &live, nullptr, vpiNoDelay);
            EXPECT_EQ(vpi_chk_error(nullptr), 0);
          }
          EXPECT_EQ(vpi_release_handle(first), 1);
          EXPECT_EQ(vpi_release_handle(second), 1);
        } else {
          ++triples;
          EXPECT_EQ(operation, vpiMinTypMaxOp);
          auto minimum = vpi_scan(operands);
          auto typical = vpi_scan(operands);
          auto maximum = vpi_scan(operands);
          ASSERT_NE(minimum, nullptr);
          ASSERT_NE(typical, nullptr);
          ASSERT_NE(maximum, nullptr);
          expectRealLiteral(minimum, "15_0e-2", 1.5);
          EXPECT_EQ(intValue(typical), 3);
          EXPECT_EQ(vpi_get(vpiConstType, maximum), vpiTimeConst);
          EXPECT_STREQ(vpi_get_str(vpiDecompile, maximum), "4.5ns");
          for (auto operand : {minimum, typical, maximum})
            EXPECT_EQ(vpi_release_handle(operand), 1);
          EXPECT_EQ(intValue(delay), 3);
          expectTicks(control, {1500, 3000, 4500});
          auto suppressed = getDelays(control, vpiSuppressTime, true);
          for (const auto &time : suppressed) {
            EXPECT_EQ(exactTicks(time), 0u);
            EXPECT_EQ(time.real, 0.0);
          }
          expectRejected(control, vpiError, 2, false);
          expectRejected(control, vpiError, 1, true);
        }
        EXPECT_EQ(vpi_scan(operands), nullptr);
      }
      EXPECT_EQ(vpi_release_handle(controlled), 1);
    }
    EXPECT_EQ(vpi_release_handle(delay), 1);
    EXPECT_EQ(vpi_release_handle(statement), 1);
  }
  EXPECT_EQ(additions, 1u);
  EXPECT_EQ(intraAssignments, 1u);
  EXPECT_EQ(oneSteps, 1u);
  EXPECT_EQ(triples, 1u);
  EXPECT_EQ(nestedTriples, 1u);
  EXPECT_EQ(realDelay, 1u);
  EXPECT_EQ(realLiterals, 1u);
  auto edgeTask = named("top.numeric_edge_cases");
  ASSERT_NE(edgeTask, nullptr);
  auto edgeBody = vpi_handle(vpiStmt, edgeTask);
  ASSERT_NE(edgeBody, nullptr);
  auto edgeControls = vpi_iterate(vpiStmt, edgeBody);
  ASSERT_NE(edgeControls, nullptr);
  unsigned wide = 0, outOfRange = 0, realTriples = 0;
  while (auto edge = vpi_scan(edgeControls)) {
    auto delay = vpi_handle(vpiDelay, edge);
    ASSERT_NE(delay, nullptr);
    if (vpi_get(vpiSize, delay) == 64) {
      ++realTriples;
      EXPECT_EQ(vpi_get(vpiOpType, delay), vpiMinTypMaxOp);
      EXPECT_DOUBLE_EQ(realValue(delay), 2.5);
      auto alternatives = vpi_iterate(vpiOperand, delay);
      ASSERT_NE(alternatives, nullptr);
      auto minimum = vpi_scan(alternatives);
      auto typical = vpi_scan(alternatives);
      auto maximum = vpi_scan(alternatives);
      ASSERT_NE(minimum, nullptr);
      ASSERT_NE(typical, nullptr);
      ASSERT_NE(maximum, nullptr);
      EXPECT_EQ(intValue(minimum), 1);
      expectRealLiteral(typical, "025E-1", 2.5);
      EXPECT_EQ(vpi_get(vpiConstType, maximum), vpiTimeConst);
      EXPECT_EQ(vpi_scan(alternatives), nullptr);
      for (auto operand : {minimum, typical, maximum})
        EXPECT_EQ(vpi_release_handle(operand), 1);
      expectTicks(edge, {1000, 2500, 4000});
    } else if (intValue(delay) == 1 &&
               vpi_get(vpiOpType, delay) == vpiMinTypMaxOp) {
      ++wide;
      expectTicks(edge, {UINT64_C(4294967296000), 1000, 2000});
    } else {
      ++outOfRange;
      expectRejected(edge, vpiNotice, 1, false);
    }
    EXPECT_EQ(vpi_release_handle(delay), 1);
    EXPECT_EQ(vpi_release_handle(edge), 1);
  }
  EXPECT_EQ(wide, 1u);
  EXPECT_EQ(outOfRange, 2u);
  EXPECT_EQ(realTriples, 1u);
  for (auto handle : {edgeBody, edgeTask})
    EXPECT_EQ(vpi_release_handle(handle), 1);
  for (auto handle : {base, real, body, task})
    EXPECT_EQ(vpi_release_handle(handle), 1);
  EXPECT_EQ(talos_rt_v1_vpi_end_simulation(raw), TALOS_RT_OK);
}

TEST(GeneratedDesignDatabase, RealArithmeticDelays) {
  using namespace talos::reflection;
  talos::EncodedSimulationDesign encoded;
  talos_rt_execution_descriptor_v1 execution{};
  ASSERT_NO_FATAL_FAILURE(encodeSourceTimingFixture(encoded, execution));
  const auto &image = encoded.designDatabase;
  HeaderView header(image.data());
  SemanticDirectoryView directory(image.data() + header.getReserved());
  uint64_t operationOffset = 0;
  for (uint64_t i = 0; i != directory.getExpressionNodeCount(); ++i) {
    uint64_t offset =
        directory.getExpressionNodeOffset() + i * ExpressionNodeLayout.size;
    ExpressionNodeView node(image.data() + offset);
    if (node.getKind() == vpiOperation && node.getCode() == vpiDivOp)
      operationOffset = offset;
  }
  ASSERT_NE(operationOffset, 0u);
  auto rejects = [&](auto mutate) {
    auto malformed = image;
    ExpressionNodeWriter writer(malformed.data() + operationOffset);
    mutate(writer);
    HeaderWriter(malformed.data())
        .setChecksum(talos_stable_image_checksum(
            malformed.data(), malformed.size(), field::HeaderChecksum));
    auto invalid = execution;
    invalid.design_database = malformed.data();
    EXPECT_EQ(talos_rt_v1_design_validate(&invalid), TALOS_RT_INVALID_DESIGN);
  };
  rejects([](auto writer) { writer.setCode(vpiBitAndOp); });
  rejects([](auto writer) { writer.setOperandCount(1); });

  const talos_rt_dpi_scope_v1 scopes[] = {
      {0, UINT64_MAX, "$root", 5, -10, -10, 0}, {1, 0, "top", 3, -9, -10, 0}};
  execution.dpi_scopes = scopes;
  execution.dpi_scope_count = std::size(scopes);
  execution.dpi_time_precision = -10;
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
  auto relation = [&](int selector, vpiHandle owner) {
    return owner ? keep(vpi_handle(selector, owner)) : nullptr;
  };
  auto realValue = [](vpiHandle handle) {
    s_vpi_value value{};
    value.format = vpiObjTypeVal;
    vpi_get_value(handle, &value);
    EXPECT_EQ(vpi_chk_error(nullptr), 0);
    EXPECT_EQ(value.format, vpiRealVal);
    return value.value.real;
  };
  auto putReal = [](vpiHandle handle, double number) {
    s_vpi_value value{};
    value.format = vpiRealVal;
    value.value.real = number;
    vpi_put_value(handle, &value, nullptr, vpiNoDelay);
    EXPECT_EQ(vpi_chk_error(nullptr), 0);
  };
  auto amount = named("top.amount");
  auto other = named("top.other");
  auto bits = named("top.bits");
  ASSERT_NE(amount, nullptr);
  ASSERT_NE(other, nullptr);
  ASSERT_NE(bits, nullptr);
  putReal(amount, 2.25);
  putReal(other, 1.5);
  s_vpi_vecval digits{0xd, 4}; // 1x01 converts as signed 1001, i.e. -7.
  s_vpi_value integral{};
  integral.format = vpiVectorVal;
  integral.value.vector = &digits;
  vpi_put_value(bits, &integral, nullptr, vpiNoDelay);
  ASSERT_EQ(vpi_chk_error(nullptr), 0);

  struct Case {
    const char *name;
    int op;
    double value;
    int ticks;
  };
  const Case cases[] = {{"top.add_delay", vpiAddOp, 2.75, 28},
                        {"top.product_delay", vpiMultOp, -1.875, -1},
                        {"top.ratio_delay", vpiDivOp, 0.75, 8},
                        {"top.power_delay", vpiPowerOp, 2.25, 23},
                        {"top.zero_delay", vpiMinusOp, -0.0, 0},
                        {"top.plus_delay", vpiPlusOp, 2.25, 23},
                        {"top.mixed_delay", vpiAddOp, -4.75, -1},
                        {"top.phased_delay", vpiAddOp, 4.75, 48}};
  for (const auto &entry : cases) {
    SCOPED_TRACE(entry.name);
    auto control = relation(vpiStmt, named(entry.name));
    ASSERT_NE(control, nullptr);
    EXPECT_EQ(vpi_get(vpiType, control), vpiDelayControl);
    auto expression = relation(vpiDelay, control);
    ASSERT_NE(expression, nullptr);
    EXPECT_EQ(vpi_get(vpiType, expression), vpiOperation);
    EXPECT_EQ(vpi_get(vpiOpType, expression), entry.op);
    EXPECT_EQ(vpi_get(vpiSize, expression), 64);
    double number = realValue(expression);
    EXPECT_DOUBLE_EQ(number, entry.value);
    EXPECT_EQ(std::signbit(number), std::signbit(entry.value));

    s_vpi_time times[3]{};
    times[0].low = 99;
    s_vpi_delay request{};
    request.da = times;
    request.no_of_delays = 1;
    request.time_type = vpiSimTime;
    vpi_get_delays(control, &request);
    if (entry.ticks >= 0) {
      EXPECT_EQ(vpi_chk_error(nullptr), 0);
      EXPECT_EQ(times[0].type, vpiSimTime);
      EXPECT_EQ(times[0].low, static_cast<PLI_UINT32>(entry.ticks));
    } else {
      EXPECT_EQ(vpi_chk_error(nullptr), vpiNotice);
      EXPECT_EQ(times[0].low, 99u);
    }
    if (std::string_view(entry.name) == "top.phased_delay") {
      request.mtm_flag = 1;
      vpi_get_delays(control, &request);
      EXPECT_EQ(vpi_chk_error(nullptr), 0);
      EXPECT_EQ(times[0].low, 33u);
      EXPECT_EQ(times[1].low, 48u);
      EXPECT_EQ(times[2].low, 53u);
    }
    if (std::string_view(entry.name) == "top.mixed_delay") {
      auto operands = vpi_iterate(vpiOperand, expression);
      ASSERT_NE(operands, nullptr);
      auto first = keep(vpi_scan(operands));
      auto second = keep(vpi_scan(operands));
      ASSERT_NE(first, nullptr);
      ASSERT_NE(second, nullptr);
      EXPECT_EQ(vpi_compare_objects(first, amount), 1);
      EXPECT_EQ(vpi_compare_objects(second, bits), 1);
      EXPECT_EQ(vpi_scan(operands), nullptr);
    }
  }

  auto assignment = relation(vpiStmt, named("top.assignment_value"));
  ASSERT_NE(assignment, nullptr);
  auto rhs = relation(vpiRhs, assignment);
  ASSERT_NE(rhs, nullptr);
  EXPECT_EQ(vpi_get(vpiOpType, rhs), vpiAddOp);
  EXPECT_DOUBLE_EQ(realValue(rhs), 3.75);
  putReal(amount, 3.5);
  EXPECT_DOUBLE_EQ(realValue(rhs), 5.0);
  auto projection = relation(vpiExpr, named("top.real_match"));
  ASSERT_NE(projection, nullptr);
  EXPECT_EQ(vpi_get(vpiType, projection), vpiOperation);
  const char *decompiled = vpi_get_str(vpiDecompile, projection);
  ASSERT_NE(decompiled, nullptr);
  EXPECT_NE(std::string_view(decompiled).find("0.5"), std::string_view::npos);
  auto items = vpi_iterate(vpiMatchItem, projection);
  ASSERT_NE(items, nullptr);
  auto item = keep(vpi_scan(items));
  ASSERT_NE(item, nullptr);
  EXPECT_EQ(vpi_get(vpiType, item), vpiAssignment);
  EXPECT_EQ(vpi_scan(items), nullptr);
  for (auto handle : retained)
    EXPECT_EQ(vpi_release_handle(handle), 1);
  EXPECT_EQ(talos_rt_v1_vpi_end_simulation(raw), TALOS_RT_OK);
}
