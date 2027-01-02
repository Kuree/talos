//===- LogicTransferInterface.td - Four-state logic interface --*- td -*-===//

#ifndef TALOS_INTERFACES_LOGICTRANSFERINTERFACE_TD
#define TALOS_INTERFACES_LOGICTRANSFERINTERFACE_TD

include "mlir/IR/OpBase.td"

def LogicTransferOpInterface : OpInterface<"LogicTransferOpInterface"> {
  let description = [{
    Implemented by four-state simulation logic operations to classify shared
    transfer properties (bitwise, known-preserving, reduction, shift, and
    comparison semantics) without duplicating op-kind switches.
  }];
  let cppNamespace = "::talos";

  let methods = [
    InterfaceMethod<
      /*desc=*/"Returns true when the operation acts independently per bit "
               "lane (unary plus, bitwise NOT, AND, OR, XOR, XNOR).",
      /*retTy=*/"bool",
      /*methodName=*/"isBitwiseLogic",
      /*args=*/(ins),
      /*methodBody=*/"",
      /*defaultImplementation=*/"return false;"
    >,
    InterfaceMethod<
      /*desc=*/"Returns true when purely known (zero-unknown) inputs always "
               "produce a purely known output (e.g., false for division/modulo "
               "where division by zero yields X).",
      /*retTy=*/"bool",
      /*methodName=*/"isKnownPreserving",
      /*args=*/(ins),
      /*methodBody=*/"",
      /*defaultImplementation=*/"return true;"
    >,
    InterfaceMethod<
      /*desc=*/"Returns true for four-state reduction operations.",
      /*retTy=*/"bool",
      /*methodName=*/"isReductionLogic",
      /*args=*/(ins),
      /*methodBody=*/"",
      /*defaultImplementation=*/"return false;"
    >,
    InterfaceMethod<
      /*desc=*/"Returns true for four-state shift operations.",
      /*retTy=*/"bool",
      /*methodName=*/"isShiftLogic",
      /*args=*/(ins),
      /*methodBody=*/"",
      /*defaultImplementation=*/"return false;"
    >,
    InterfaceMethod<
      /*desc=*/"Returns true for four-state comparison operations.",
      /*retTy=*/"bool",
      /*methodName=*/"isComparisonLogic",
      /*args=*/(ins),
      /*methodBody=*/"",
      /*defaultImplementation=*/"return false;"
    >,
  ];
}

#endif // TALOS_INTERFACES_LOGICTRANSFERINTERFACE_TD
