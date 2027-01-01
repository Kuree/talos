#ifndef TALOS_UPF_CONTROLVALUE_H
#define TALOS_UPF_CONTROLVALUE_H
// Shared simulation lowering of IEEE 1801-2018 5.4 control expressions.
#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Interfaces/ViewLikeInterface.h"
#include "talos/Dialect/Simulation/SimulationMetadata.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Dialect/UPF/UPFOps.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SetVector.h"
#include "llvm/ADT/StringMap.h"
#include <optional>
namespace talos::upf_detail {
struct Descriptor {
  uint64_t id;
  mlir::Type type;
  bool net = false, driver = false;
  bool hdlSupply = false;
};
inline bool within(llvm::StringRef path, llvm::StringRef prefix) {
  return upf::isWithinPath(path, prefix);
}
inline bool contains(upf::UPFDomainOp domain, llvm::StringRef path) {
  return domain.containsPath(path);
}
inline llvm::SmallVector<llvm::StringRef>
boundaryInstances(upf::UPFDomainOp domain) {
  // IEEE 1801-2018 6.20: a boundary instance has a parent outside the extent.
  // Resolved positive transitions retain re-entry below a negative boundary.
  llvm::SmallVector<llvm::StringRef> roots;
  for (mlir::Attribute element : domain.getExtentAttr().getIncluded())
    roots.push_back(mlir::cast<mlir::StringAttr>(element).getValue());
  return roots;
}
inline mlir::Value handle(mlir::OpBuilder &b, mlir::Location loc,
                          mlir::Value context, Descriptor d) {
  if (d.driver)
    return sim::SimContextDriverOp::create(
        b, loc, sim::DriverType::get(b.getContext(), d.type), context, d.id);
  if (d.net)
    return sim::SimContextNetOp::create(
        b, loc, sim::NetType::get(b.getContext(), d.type), context, d.id);
  return sim::SimContextStorageOp::create(
      b, loc, sim::RefType::get(b.getContext(), d.type), context, d.id);
}
inline mlir::Value load(mlir::OpBuilder &b, mlir::Location loc,
                        mlir::Value reference) {
  if (auto net = mlir::dyn_cast<sim::NetType>(reference.getType()))
    return sim::SimNetReadOp::create(b, loc, net.getElementType(), reference);
  return sim::SimRefLoadOp::create(
      b, loc, mlir::cast<sim::RefType>(reference.getType()).getElementType(),
      reference);
}
inline void store(mlir::OpBuilder &b, mlir::Location loc, mlir::Value reference,
                  mlir::Value value) {
  if (mlir::isa<sim::DriverType>(reference.getType()))
    sim::SimDriverDriveOp::create(b, loc, reference, value);
  else if (mlir::isa<sim::NetType>(reference.getType()))
    sim::SimNetWriteOp::create(b, loc, reference, value);
  else
    sim::SimRefStoreOp::create(b, loc, value, reference);
}
inline mlir::Value logicConstant(mlir::OpBuilder &b, mlir::Location loc,
                                 sim::LogicType type, bool value,
                                 bool unknown = false) {
  auto integer = b.getIntegerType(type.getWidth());
  return sim::SimLogicConstantOp::create(
      b, loc, type,
      b.getIntegerAttr(integer, value ? llvm::APInt::getAllOnes(type.getWidth())
                                      : llvm::APInt(type.getWidth(), 0)),
      b.getIntegerAttr(integer, unknown
                                    ? llvm::APInt::getAllOnes(type.getWidth())
                                    : llvm::APInt(type.getWidth(), 0)));
}
inline bool supportedState(mlir::Type type) {
  if (auto array = mlir::dyn_cast<sim::PackedArrayType>(type))
    return supportedState(array.getElementType());
  return mlir::isa<sim::LogicType, mlir::IntegerType>(type);
}
inline mlir::Value flatten(mlir::OpBuilder &b, mlir::Location loc,
                           mlir::Value value) {
  mlir::Type scalar = sim::getPackedScalarType(value.getType());
  if (scalar == value.getType())
    return value;
  return sim::SimPackedFlattenOp::create(b, loc, scalar, value);
}
inline mlir::Value corrupt(mlir::OpBuilder &b, mlir::Location loc,
                           mlir::Type type) {
  // IEEE 1801-2018 9.5 uses the HDL type's default.
  // IEEE 1800-2023 6.8 and 7.2.1
  // make a mixed packed struct a four-state vector as a whole. Its two-state
  // members convert to two-state when read.
  if (mlir::Type scalar = sim::getPackedScalarType(type); scalar != type) {
    mlir::Value value = corrupt(b, loc, scalar);
    return sim::SimPackedUnflattenOp::create(b, loc, type, value);
  }
  if (auto logic = mlir::dyn_cast<sim::LogicType>(type))
    return logicConstant(b, loc, logic, false, true);
  return mlir::arith::ConstantOp::create(b, loc, type, b.getZeroAttr(type));
}
inline mlir::Value equalsLevel(mlir::OpBuilder &b, mlir::Location loc,
                               mlir::Value value, bool high) {
  value = flatten(b, loc, value);
  if (auto logic = mlir::dyn_cast<sim::LogicType>(value.getType()))
    return sim::SimLogicCompareOp::create(b, loc, b.getI1Type(),
                                          sim::CompareKind::CaseEq, value,
                                          logicConstant(b, loc, logic, high));
  return mlir::arith::CmpIOp::create(
      b, loc, mlir::arith::CmpIPredicate::eq, value,
      mlir::arith::ConstantIntOp::create(b, loc, high, 1));
}
using Opcode = upf::ExpressionOpcode;
struct Expression {
  struct Node {
    upf::ExpressionTokenAttr token;
    upf::StateReferenceAttr state;
    unsigned left = 0, right = 0, width = 1;
    bool isSigned = false;
  };
  llvm::SmallVector<Node> nodes;
  llvm::SetVector<llvm::StringRef> controls;
  llvm::SetVector<upf::ExpressionTokenAttr> references;
  llvm::SetVector<upf::StateReferenceAttr> stateReferences;
  using StateValue = llvm::function_ref<mlir::Value(upf::StateReferenceAttr)>;

  Expression(upf::ExpressionAttr expression)
      : Expression(expression ? expression.getTokens() : mlir::ArrayAttr{}) {}
  explicit Expression(upf::StateLogicAttr expression)
      : Expression(expression ? expression.getTokens() : mlir::ArrayAttr{}) {}

private:
  explicit Expression(mlir::ArrayAttr tokens) {
    if (!tokens)
      return;
    llvm::SmallVector<unsigned> stack;
    for (auto attr : tokens) {
      if (auto state = mlir::dyn_cast<upf::StateReferenceAttr>(attr)) {
        stateReferences.insert(state);
        stack.push_back(nodes.size());
        nodes.push_back(Node{{}, state});
        continue;
      }
      auto token = mlir::cast<upf::ExpressionTokenAttr>(attr);
      Node node{token, {}};
      switch (token.getOpcode()) {
      case Opcode::Control:
        controls.insert(token.getControl().getValue());
        references.insert(token);
        node.width = token.getWidth();
        node.isSigned = token.getIsSigned();
        break;
      case Opcode::Constant:
        node.width = token.getValue().getValue().getBitWidth();
        node.isSigned = token.getIsSigned();
        break;
      case Opcode::Not:
      case Opcode::BitNot:
        node.left = stack.pop_back_val();
        if (token.getOpcode() == Opcode::BitNot) {
          node.width = nodes[node.left].width;
          node.isSigned = nodes[node.left].isSigned;
        }
        break;
      default:
        node.right = stack.pop_back_val();
        node.left = stack.pop_back_val();
        if (token.getOpcode() == Opcode::BitAnd ||
            token.getOpcode() == Opcode::BitXor ||
            token.getOpcode() == Opcode::BitOr) {
          node.width =
              std::max(nodes[node.left].width, nodes[node.right].width);
          node.isSigned =
              nodes[node.left].isSigned && nodes[node.right].isSigned;
        }
        break;
      }
      stack.push_back(nodes.size());
      nodes.push_back(node);
    }
  }

public:
  static mlir::Value reference(mlir::OpBuilder &b, mlir::Location loc,
                               mlir::Value context,
                               const llvm::StringMap<Descriptor> &descriptors,
                               upf::ExpressionTokenAttr token) {
    mlir::Value value = flatten(
        b, loc,
        load(b, loc,
             handle(b, loc, context,
                    descriptors.lookup(token.getControl().getValue()))));
    if (mlir::isa<mlir::IntegerType>(value.getType()))
      value = sim::SimLogicFromBitsOp::create(
          b, loc, sim::LogicType::get(b.getContext(), token.getSourceWidth()),
          value);
    // IEEE 1801-2018 5.4: select the named HDL object before propagating its
    // expression context. 6.22 knownness likewise observes only this selection.
    if (token.getWidth() != token.getSourceWidth() || token.getOffset())
      value = sim::SimLogicExtractOp::create(
          b, loc, sim::LogicType::get(b.getContext(), token.getWidth()), value,
          token.getOffset());
    return value;
  }
  mlir::Value emit(mlir::OpBuilder &b, mlir::Location loc, mlir::Value context,
                   const llvm::StringMap<Descriptor> &descriptors,
                   unsigned index, unsigned width = 0, bool isSigned = false,
                   StateValue stateValue = {}) const {
    const Node &node = nodes[index];
    if (!width) {
      width = node.width;
      isSigned = node.isSigned;
    }
    auto type = sim::LogicType::get(b.getContext(), width);
    auto resize = [&](mlir::Value value, bool sign) -> mlir::Value {
      if (value.getType() == type)
        return value;
      return sim::SimLogicResizeOp::create(b, loc, type, value, sign);
    };
    if (node.state) {
      mlir::Value active = stateValue(node.state);
      auto scalar = sim::LogicType::get(b.getContext(), 1);
      mlir::Value value =
          sim::SimLogicFromBitsOp::create(b, loc, scalar, active);
      return resize(value, false);
    }
    auto child = [&](unsigned index, unsigned width = 0, bool sign = false) {
      return emit(b, loc, context, descriptors, index, width, sign, stateValue);
    };
    switch (node.token.getOpcode()) {
    case Opcode::Control: {
      mlir::Value value = reference(b, loc, context, descriptors, node.token);
      return resize(value, isSigned);
    }
    case Opcode::Constant: {
      llvm::APInt value = node.token.getValue().getValue();
      llvm::APInt unknown = node.token.getUnknown().getValue();
      auto extend = [&](llvm::APInt plane) {
        return node.token.getFill() || isSigned ? plane.sextOrTrunc(width)
                                                : plane.zextOrTrunc(width);
      };
      auto integer = b.getIntegerType(width);
      return sim::SimLogicConstantOp::create(
          b, loc, type, b.getIntegerAttr(integer, extend(value)),
          b.getIntegerAttr(integer, extend(unknown)));
    }
    case Opcode::BitNot:
      // IEEE 1801-2018 5.4 uses SV expression sizing: the comparison/bitwise
      // context must reach the operand BEFORE applying ~, &, ^, or |.
      return sim::SimLogicUnaryOp::create(b, loc, type, sim::UnaryKind::BitNot,
                                          child(node.left, width, isSigned));
    case Opcode::Not: {
      auto resultType = sim::LogicType::get(b.getContext(), 1);
      mlir::Value value = sim::SimLogicUnaryOp::create(
          b, loc, resultType, sim::UnaryKind::LogicalNot, child(node.left));
      return resize(value, false);
    }
    case Opcode::BitAnd:
    case Opcode::BitXor:
    case Opcode::BitOr: {
      auto kind =
          node.token.getOpcode() == Opcode::BitAnd   ? sim::BinaryKind::And
          : node.token.getOpcode() == Opcode::BitXor ? sim::BinaryKind::Xor
                                                     : sim::BinaryKind::Or;
      mlir::Value left = child(node.left, width, isSigned);
      mlir::Value right = child(node.right, width, isSigned);
      return sim::SimLogicBinaryOp::create(b, loc, type, kind, left, right);
    }
    case Opcode::And:
    case Opcode::Or: {
      auto kind = node.token.getOpcode() == Opcode::And ? sim::LogicalKind::And
                                                        : sim::LogicalKind::Or;
      mlir::Value left = child(node.left);
      mlir::Value right = child(node.right);
      mlir::Value value = sim::SimLogicLogicalOp::create(
          b, loc, sim::LogicType::get(b.getContext(), 1), kind, left, right);
      return resize(value, false);
    }
    default: {
      unsigned operandWidth =
          std::max(nodes[node.left].width, nodes[node.right].width);
      bool sign = nodes[node.left].isSigned && nodes[node.right].isSigned;
      sim::CompareKind kind;
      switch (node.token.getOpcode()) {
      case Opcode::Equal:
        kind = sim::CompareKind::Eq;
        break;
      case Opcode::NotEqual:
        kind = sim::CompareKind::Ne;
        break;
      case Opcode::Less:
        kind = sign ? sim::CompareKind::SLT : sim::CompareKind::ULT;
        break;
      case Opcode::LessEqual:
        kind = sign ? sim::CompareKind::SLE : sim::CompareKind::ULE;
        break;
      case Opcode::Greater:
        kind = sign ? sim::CompareKind::SGT : sim::CompareKind::UGT;
        break;
      case Opcode::GreaterEqual:
        kind = sign ? sim::CompareKind::SGE : sim::CompareKind::UGE;
        break;
      default:
        llvm_unreachable("verified UPF expression opcode");
      }
      mlir::Value left = child(node.left, operandWidth, sign);
      mlir::Value right = child(node.right, operandWidth, sign);
      mlir::Value value = sim::SimLogicCompareOp::create(
          b, loc, sim::LogicType::get(b.getContext(), 1), kind, left, right);
      return resize(value, false);
    }
    }
  }
  mlir::Value predicate(mlir::OpBuilder &b, mlir::Location loc,
                        mlir::Value context,
                        const llvm::StringMap<Descriptor> &descriptors,
                        StateValue stateValue = {}) const {
    mlir::Value value = emit(b, loc, context, descriptors, nodes.size() - 1, 0,
                             false, stateValue);
    unsigned width = mlir::cast<sim::LogicType>(value.getType()).getWidth();
    // IEEE 1801-2018 5.4 defines True as the known value 1, otherwise False.
    auto integer = b.getIntegerType(width);
    mlir::Value one = sim::SimLogicConstantOp::create(
        b, loc, value.getType(),
        b.getIntegerAttr(integer, llvm::APInt(width, 1)),
        b.getIntegerAttr(integer, llvm::APInt(width, 0)));
    return sim::SimLogicCompareOp::create(b, loc, b.getI1Type(),
                                          sim::CompareKind::CaseEq, value, one);
  }
};
inline std::optional<uint64_t> storageID(mlir::Value reference,
                                         sim::SimFuncOp function) {
  while (auto view = reference.getDefiningOp<mlir::ViewLikeOpInterface>())
    reference = view.getViewSource();
  if (auto storage = reference.getDefiningOp<sim::SimContextStorageOp>())
    return storage.getId();
  if (auto argument = mlir::dyn_cast<mlir::BlockArgument>(reference))
    if (argument.getOwner() == &function.getBody().front())
      if (auto id = function.getArgAttrOfType<mlir::IntegerAttr>(
              argument.getArgNumber(),
              sim::metadata::DescriptorId::getNameStr()))
        return id.getUInt();
  return std::nullopt;
}
} // namespace talos::upf_detail
#endif
