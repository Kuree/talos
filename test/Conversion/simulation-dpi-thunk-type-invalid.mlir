// RUN: talos-opt %s --split-input-file --convert-talos-sim-processes-to-llvm-coroutines --verify-diagnostics

#arg = #dpi.abi<kind = int, direction = input, width = 32, fourState = false, isSigned = true>
module attributes {native.closed_executable, native.two_state,
    llvm.data_layout = "e-p:64:64-i64:64-i32:32-i16:16-i8:8"} {
  llvm.func @__talos_dpi_thunk_17() attributes {dpi.c_identifier = "sum", dpi.abi_signature = [#arg]} {
    llvm.return
  }
  simulation.design @dpi {
    simulation.scope.decl 0
    // expected-error @+1 {{existing DPI thunk has an incompatible C callback type}}
    simulation.code_unit.decl 1 in 0 function hierarchy "dpi.sum" {
      dpi.abi_signature = [#arg], dpi.c_identifier = "sum", dpi.import,
      dpi.import_id = 17 : i32, dpi.logical_inputs = 1 : i32
    }
  }
}

// -----

// Diagnose collisions at the declaration before creating a duplicate symbol.
#arg = #dpi.abi<kind = int, direction = input, width = 32, fourState = false, isSigned = true>
module attributes {native.closed_executable, native.two_state,
    llvm.data_layout = "e-p:64:64-i64:64-i32:32-i16:16-i8:8"} {
  llvm.mlir.global internal @__talos_dpi_thunk_17(0 : i32) : i32
  simulation.design @dpi {
    simulation.scope.decl 0
    // expected-error @+1 {{existing DPI thunk has an incompatible C callback type}}
    simulation.code_unit.decl 1 in 0 function hierarchy "dpi.sum" {
      dpi.abi_signature = [#arg], dpi.c_identifier = "sum", dpi.import,
      dpi.import_id = 17 : i32, dpi.logical_inputs = 1 : i32
    }
  }
}
