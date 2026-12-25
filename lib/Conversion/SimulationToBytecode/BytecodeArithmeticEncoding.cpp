//===- BytecodeArithmeticEncoding.cpp - Arithmetic instruction selection -===//

#include "BytecodeEncoder.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/Math/IR/Math.h"
#include "llvm/ADT/TypeSwitch.h"

using namespace mlir;

namespace talos::bytecode {

/// The real math function (IEEE 1800-2023 20.8.2) that `operation` computes.
static std::optional<uint16_t> getRealMathFunction(Operation *operation) {
  if (operation->getNumResults() != 1 ||
      !operation->getResult(0).getType().isF64())
    return std::nullopt;
  return llvm::TypeSwitch<Operation *, std::optional<uint16_t>>(operation)
      .Case([](math::LogOp) { return TALOS_RT_DB_FMATH_LOG; })
      .Case([](math::Log10Op) { return TALOS_RT_DB_FMATH_LOG10; })
      .Case([](math::ExpOp) { return TALOS_RT_DB_FMATH_EXP; })
      .Case([](math::SqrtOp) { return TALOS_RT_DB_FMATH_SQRT; })
      .Case([](math::FloorOp) { return TALOS_RT_DB_FMATH_FLOOR; })
      .Case([](math::CeilOp) { return TALOS_RT_DB_FMATH_CEIL; })
      .Case([](math::SinOp) { return TALOS_RT_DB_FMATH_SIN; })
      .Case([](math::CosOp) { return TALOS_RT_DB_FMATH_COS; })
      .Case([](math::TanOp) { return TALOS_RT_DB_FMATH_TAN; })
      .Case([](math::AsinOp) { return TALOS_RT_DB_FMATH_ASIN; })
      .Case([](math::AcosOp) { return TALOS_RT_DB_FMATH_ACOS; })
      .Case([](math::AtanOp) { return TALOS_RT_DB_FMATH_ATAN; })
      .Case([](math::SinhOp) { return TALOS_RT_DB_FMATH_SINH; })
      .Case([](math::CoshOp) { return TALOS_RT_DB_FMATH_COSH; })
      .Case([](math::TanhOp) { return TALOS_RT_DB_FMATH_TANH; })
      .Case([](math::AsinhOp) { return TALOS_RT_DB_FMATH_ASINH; })
      .Case([](math::AcoshOp) { return TALOS_RT_DB_FMATH_ACOSH; })
      .Case([](math::AtanhOp) { return TALOS_RT_DB_FMATH_ATANH; })
      .Case([](math::Atan2Op) { return TALOS_RT_DB_FMATH_ATAN2; })
      .Case([](sim::SimRealHypotOp) { return TALOS_RT_DB_FMATH_HYPOT; })
      .Default([](Operation *) { return std::nullopt; });
}

std::optional<LogicalResult>
Encoder::encodeArithmeticOperation(FunctionPlan &plan, Operation *operation) {
  if (auto constant = dyn_cast<arith::ConstantOp>(operation)) {
    if (auto integer = dyn_cast<IntegerAttr>(constant.getValue()))
      return emitConstant(plan, constant.getResult(), integer.getValue());
    if (auto floating = dyn_cast<FloatAttr>(constant.getValue()))
      return emitConstant(plan, constant.getResult(),
                          floating.getValue().bitcastToAPInt());
    return operation->emitOpError(
        "bytecode requires integer or floating-point constants");
  }
  auto binary = [&](uint16_t opcode, Value result, Value left, Value right) {
    emit({opcode, 0, reg(plan, result), reg(plan, left), reg(plan, right)});
    return success();
  };
  if (auto op = dyn_cast<arith::AddIOp>(operation))
    return binary(Add, op.getResult(), op.getLhs(), op.getRhs());
  if (auto op = dyn_cast<arith::SubIOp>(operation))
    return binary(Sub, op.getResult(), op.getLhs(), op.getRhs());
  if (auto op = dyn_cast<arith::MulIOp>(operation))
    return binary(Mul, op.getResult(), op.getLhs(), op.getRhs());
  if (auto op = dyn_cast<arith::AddFOp>(operation))
    return binary(FAdd, op.getResult(), op.getLhs(), op.getRhs());
  if (auto op = dyn_cast<arith::SubFOp>(operation))
    return binary(FSub, op.getResult(), op.getLhs(), op.getRhs());
  if (auto op = dyn_cast<arith::MulFOp>(operation))
    return binary(FMul, op.getResult(), op.getLhs(), op.getRhs());
  if (auto op = dyn_cast<arith::DivFOp>(operation))
    return binary(FDiv, op.getResult(), op.getLhs(), op.getRhs());
  if (auto op = dyn_cast<arith::NegFOp>(operation)) {
    emit({FNeg, 0, reg(plan, op.getResult()), reg(plan, op.getOperand())});
    return success();
  }
  if (auto op = dyn_cast<arith::DivUIOp>(operation))
    return binary(UDiv, op.getResult(), op.getLhs(), op.getRhs());
  if (auto op = dyn_cast<arith::DivSIOp>(operation))
    return binary(SDiv, op.getResult(), op.getLhs(), op.getRhs());
  if (auto op = dyn_cast<arith::RemUIOp>(operation))
    return binary(URem, op.getResult(), op.getLhs(), op.getRhs());
  if (auto op = dyn_cast<arith::RemSIOp>(operation))
    return binary(SRem, op.getResult(), op.getLhs(), op.getRhs());
  if (auto op = dyn_cast<arith::AndIOp>(operation))
    return binary(And, op.getResult(), op.getLhs(), op.getRhs());
  if (auto op = dyn_cast<arith::OrIOp>(operation))
    return binary(Or, op.getResult(), op.getLhs(), op.getRhs());
  if (auto op = dyn_cast<arith::XOrIOp>(operation))
    return binary(Xor, op.getResult(), op.getLhs(), op.getRhs());
  if (auto op = dyn_cast<arith::ShLIOp>(operation))
    return binary(Shl, op.getResult(), op.getLhs(), op.getRhs());
  if (auto op = dyn_cast<arith::ShRUIOp>(operation))
    return binary(LShr, op.getResult(), op.getLhs(), op.getRhs());
  if (auto op = dyn_cast<arith::ShRSIOp>(operation))
    return binary(AShr, op.getResult(), op.getLhs(), op.getRhs());
  auto minMax = [&](Value result, Value lhs, Value rhs,
                    talos_rt_design_compare_kind predicate) {
    uint32_t condition =
        temporary(plan, IntegerType::get(operation->getContext(), 1));
    if (condition == kInvalidRegister)
      return failure();
    emit({Compare, predicate, condition, reg(plan, lhs), reg(plan, rhs)});
    emit({Select, TALOS_RT_DB_SELECT_BINARY, reg(plan, result), reg(plan, lhs),
          reg(plan, rhs), condition});
    return success();
  };
  if (auto op = dyn_cast<arith::MinUIOp>(operation))
    return minMax(op.getResult(), op.getLhs(), op.getRhs(),
                  TALOS_RT_DB_CMP_ULT);
  if (auto op = dyn_cast<arith::MaxUIOp>(operation))
    return minMax(op.getResult(), op.getLhs(), op.getRhs(),
                  TALOS_RT_DB_CMP_UGT);
  if (auto op = dyn_cast<arith::MinSIOp>(operation))
    return minMax(op.getResult(), op.getLhs(), op.getRhs(),
                  TALOS_RT_DB_CMP_SLT);
  if (auto op = dyn_cast<arith::MaxSIOp>(operation))
    return minMax(op.getResult(), op.getLhs(), op.getRhs(),
                  TALOS_RT_DB_CMP_SGT);
  if (auto op = dyn_cast<arith::CmpIOp>(operation)) {
    talos_rt_design_compare_kind predicate = TALOS_RT_DB_CMP_EQ;
    switch (op.getPredicate()) {
    case arith::CmpIPredicate::eq:
      predicate = TALOS_RT_DB_CMP_EQ;
      break;
    case arith::CmpIPredicate::ne:
      predicate = TALOS_RT_DB_CMP_NE;
      break;
    case arith::CmpIPredicate::ult:
      predicate = TALOS_RT_DB_CMP_ULT;
      break;
    case arith::CmpIPredicate::ule:
      predicate = TALOS_RT_DB_CMP_ULE;
      break;
    case arith::CmpIPredicate::ugt:
      predicate = TALOS_RT_DB_CMP_UGT;
      break;
    case arith::CmpIPredicate::uge:
      predicate = TALOS_RT_DB_CMP_UGE;
      break;
    case arith::CmpIPredicate::slt:
      predicate = TALOS_RT_DB_CMP_SLT;
      break;
    case arith::CmpIPredicate::sle:
      predicate = TALOS_RT_DB_CMP_SLE;
      break;
    case arith::CmpIPredicate::sgt:
      predicate = TALOS_RT_DB_CMP_SGT;
      break;
    case arith::CmpIPredicate::sge:
      predicate = TALOS_RT_DB_CMP_SGE;
      break;
    }
    emit({Compare, predicate, reg(plan, op.getResult()), reg(plan, op.getLhs()),
          reg(plan, op.getRhs())});
    return success();
  }
  if (auto op = dyn_cast<arith::CmpFOp>(operation)) {
    uint32_t predicate;
    switch (op.getPredicate()) {
    case arith::CmpFPredicate::OEQ:
      predicate = TALOS_RT_DB_FCMP_EQ;
      break;
    case arith::CmpFPredicate::UNE:
      predicate = TALOS_RT_DB_FCMP_NE;
      break;
    case arith::CmpFPredicate::OLT:
      predicate = TALOS_RT_DB_FCMP_LT;
      break;
    case arith::CmpFPredicate::OLE:
      predicate = TALOS_RT_DB_FCMP_LE;
      break;
    case arith::CmpFPredicate::OGT:
      predicate = TALOS_RT_DB_FCMP_GT;
      break;
    case arith::CmpFPredicate::OGE:
      predicate = TALOS_RT_DB_FCMP_GE;
      break;
    default:
      return op.emitOpError("floating comparison predicate is not executable");
    }
    emit({FCompare, static_cast<uint16_t>(predicate), reg(plan, op.getResult()),
          reg(plan, op.getLhs()), reg(plan, op.getRhs())});
    return success();
  }
  if (auto op = dyn_cast<arith::SelectOp>(operation)) {
    emit({Select, TALOS_RT_DB_SELECT_BINARY, reg(plan, op.getResult()),
          reg(plan, op.getTrueValue()), reg(plan, op.getFalseValue()),
          reg(plan, op.getCondition())});
    return success();
  }
  if (auto op = dyn_cast<arith::ExtUIOp>(operation)) {
    emit({Extract, TALOS_RT_DB_EXTRACT_ZERO_EXTEND, reg(plan, op.getResult()),
          reg(plan, op.getIn()), kInvalidRegister});
    return success();
  }
  if (auto op = dyn_cast<arith::ExtSIOp>(operation)) {
    emit({Extract, TALOS_RT_DB_EXTRACT_SIGN_EXTEND, reg(plan, op.getResult()),
          reg(plan, op.getIn()), kInvalidRegister});
    return success();
  }
  if (auto op = dyn_cast<arith::TruncIOp>(operation)) {
    emit({Extract, TALOS_RT_DB_EXTRACT_ZERO_EXTEND, reg(plan, op.getResult()),
          reg(plan, op.getIn()), kInvalidRegister});
    return success();
  }
  if (auto op = dyn_cast<arith::ExtFOp>(operation)) {
    emit({FExt, 0, reg(plan, op.getResult()), reg(plan, op.getIn())});
    return success();
  }
  if (auto op = dyn_cast<arith::TruncFOp>(operation)) {
    emit({FTrunc, 0, reg(plan, op.getResult()), reg(plan, op.getIn())});
    return success();
  }
  if (auto op = dyn_cast<arith::BitcastOp>(operation)) {
    Type inputType = op.getIn().getType();
    Type resultType = op.getResult().getType();
    auto inputInteger = dyn_cast<IntegerType>(inputType);
    auto resultInteger = dyn_cast<IntegerType>(resultType);
    bool supported =
        ((inputInteger && (resultType.isF32() || resultType.isF64())) ||
         (resultInteger && (inputType.isF32() || inputType.isF64()))) &&
        inputType.getIntOrFloatBitWidth() == resultType.getIntOrFloatBitWidth();
    if (!supported)
      return op.emitOpError(
          "bytecode supports only equal-width scalar integer/float bitcasts");
    emit({Bitcast, 0, reg(plan, op.getResult()), reg(plan, op.getIn())});
    return success();
  }
  if (auto op = dyn_cast<math::PowFOp>(operation))
    return binary(FPow, op.getResult(), op.getLhs(), op.getRhs());
  if (std::optional<uint16_t> function = getRealMathFunction(operation)) {
    emit({FMath, *function, reg(plan, operation->getResult(0)),
          reg(plan, operation->getOperand(0)),
          operation->getNumOperands() == 2 ? reg(plan, operation->getOperand(1))
                                           : 0});
    return success();
  }
  if (auto op = dyn_cast<math::CtPopOp>(operation)) {
    emit({PopCount, 0, reg(plan, op.getResult()), reg(plan, op.getOperand())});
    return success();
  }
  if (auto op = dyn_cast<arith::IndexCastOp>(operation)) {
    emit({Extract, TALOS_RT_DB_EXTRACT_ZERO_EXTEND, reg(plan, op.getResult()),
          reg(plan, op.getIn()), kInvalidRegister});
    return success();
  }
  return std::nullopt;
}

} // namespace talos::bytecode
