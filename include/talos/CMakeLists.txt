add_subdirectory(Reflection)
add_subdirectory(Coverage)
# Reject deprecated MLIR records in project dialects and pass definitions.
list(APPEND LLVM_TABLEGEN_FLAGS --on-deprecated=error)
add_subdirectory(Interfaces)
add_subdirectory(Dialect)
add_subdirectory(Conversion)
add_subdirectory(Transforms)
add_subdirectory(UPF)
