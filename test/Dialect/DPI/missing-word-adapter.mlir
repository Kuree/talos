// RUN: talos-opt %s --verify-diagnostics

// Verify the missing symbol before an LLVM operation has loaded its dialect.
simulation.design @missing {
  simulation.scope.decl 0
  simulation.code_unit.decl 1 in 0 function hierarchy "missing.call"
  simulation.func @call(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
      attributes {code_unit_id = 1 : i64, entry_kind = 8 : i32} {
    %x = arith.constant 1 : i32
    // expected-error @+1 {{word adapter @absent must reference an LLVM function}}
    %s = simulation.dpi.call "f" id 17 scope 0 context %ctx : !simulation.context(%x) {
      abi_signature = [#dpi.abi<kind = int, direction = input, width = 32,
                                 fourState = false, isSigned = true>],
      dpi.word_adapter = @absent, is_context = false, is_pure = false, is_task = false,
      source_file = "f.sv", source_line = 1 : i32, source_column = 1 : i32
    } : (i32) -> !runtime.status
    simulation.return
  }
}
