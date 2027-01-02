set(LLVM_TARGET_DEFINITIONS SuspensionInterfaces.td)
mlir_tablegen(SuspensionInterfaces.h.inc -gen-op-interface-decls)
mlir_tablegen(SuspensionInterfaces.cpp.inc -gen-op-interface-defs)
add_public_tablegen_target(TalosSuspensionInterfacesIncGen)

set(LLVM_TARGET_DEFINITIONS LogicTransferInterface.td)
mlir_tablegen(LogicTransferInterface.h.inc -gen-op-interface-decls)
mlir_tablegen(LogicTransferInterface.cpp.inc -gen-op-interface-defs)
add_public_tablegen_target(TalosLogicTransferInterfaceIncGen)

set(LLVM_TARGET_DEFINITIONS SemanticASTInterface.td)
mlir_tablegen(SemanticASTInterface.h.inc -gen-op-interface-decls)
mlir_tablegen(SemanticASTInterface.cpp.inc -gen-op-interface-defs)
add_public_tablegen_target(TalosSemanticASTInterfaceIncGen)

set(LLVM_TARGET_DEFINITIONS ScheduleAttrInterfaces.td)
mlir_tablegen(ScheduleAttrInterfaces.h.inc -gen-attr-interface-decls)
mlir_tablegen(ScheduleAttrInterfaces.cpp.inc -gen-attr-interface-defs)
add_public_tablegen_target(TalosScheduleAttrInterfacesIncGen)
