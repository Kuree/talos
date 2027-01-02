//===- SemanticASTInterface.td - Semantic AST op interface -----*- td -*-===//

#ifndef TALOS_INTERFACES_SEMANTICASTINTERFACE_TD
#define TALOS_INTERFACES_SEMANTICASTINTERFACE_TD

include "mlir/IR/OpBase.td"

def SemanticASTOpInterface : OpInterface<"SemanticASTOpInterface"> {
  let description = [{
    Implemented by elaborated SystemVerilog AST operations in the `talos.sv`
    family to expose their node identity and category classification.
  }];
  let cppNamespace = "::talos";

  let methods = [
    InterfaceMethod<
      /*desc=*/"Returns the unique source AST node identifier.",
      /*retTy=*/"int64_t",
      /*methodName=*/"getASTNodeId",
      /*args=*/(ins),
      /*methodBody=*/"",
      /*defaultImplementation=*/"return $_op.getNodeId();"
    >,
    InterfaceMethod<
      /*desc=*/"Returns true for declarative semantic nodes (constraints, "
               "assertions, coverage, randsequence, class declarations).",
      /*retTy=*/"bool",
      /*methodName=*/"isDeclarativeASTNode",
      /*args=*/(ins),
      /*methodBody=*/"",
      /*defaultImplementation=*/"return false;"
    >,
    InterfaceMethod<
      /*desc=*/"Returns true for expression semantic AST nodes.",
      /*retTy=*/"bool",
      /*methodName=*/"isExpressionASTNode",
      /*args=*/(ins),
      /*methodBody=*/"",
      /*defaultImplementation=*/"return false;"
    >,
    InterfaceMethod<
      /*desc=*/"Returns true for timing-control semantic AST nodes.",
      /*retTy=*/"bool",
      /*methodName=*/"isTimingASTNode",
      /*args=*/(ins),
      /*methodBody=*/"",
      /*defaultImplementation=*/"return false;"
    >,
    InterfaceMethod<
      /*desc=*/"Returns true for invalid semantic sentinel nodes that must be "
               "rejected during AST finalization.",
      /*retTy=*/"bool",
      /*methodName=*/"isInvalidSemanticNode",
      /*args=*/(ins),
      /*methodBody=*/"",
      /*defaultImplementation=*/"return false;"
    >,
  ];
}

#endif // TALOS_INTERFACES_SEMANTICASTINTERFACE_TD
