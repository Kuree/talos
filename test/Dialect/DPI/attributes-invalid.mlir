// RUN: talos-opt %s --split-input-file --verify-diagnostics

// expected-error @+1 {{has undeclared attribute 'dpi.is_task'}}
func.func private @undeclared() attributes {dpi.is_task = true}

// -----

// expected-error @+1 {{attribute 'dpi.c_identifier' has the wrong payload kind}}
func.func private @wrong_kind() attributes {dpi.c_identifier = 3 : i32}

// -----

// expected-error @+1 {{attribute 'dpi.import_id' must be a nonzero 32-bit identity}}
func.func private @zero_id() attributes {dpi.import_id = 0 : i32}

// -----

// expected-error @+1 {{attribute 'dpi.abi_signature' must contain only #dpi.abi entries}}
func.func private @untyped_signature() attributes {
  dpi.abi_signature = [1 : i32]}

// -----

// expected-error @+1 {{attribute 'dpi.aggregate_layouts' must have one entry per ABI signature entry}}
func.func private @layout_count() attributes {
  dpi.abi_signature = [#dpi.abi<kind = int, direction = input, width = 32,
                                fourState = false, isSigned = true>],
  dpi.aggregate_layouts = [unit, unit]}

// -----

// expected-error @+1 {{attribute 'dpi.logical_inputs' exceeds the ABI signature}}
func.func private @logical_inputs() attributes {
  dpi.abi_signature = [], dpi.logical_inputs = 1 : i32}

// -----

// expected-error @+1 {{attribute 'dpi.elided_inputs' must be strictly increasing formal indices}}
func.func private @elided() attributes {dpi.elided_inputs = array<i64: 2, 1>}

// -----

// expected-error @+1 {{attribute 'dpi.has_exports' belongs on a module}}
func.func private @exports() attributes {dpi.has_exports}

// -----

func.func private @abi() attributes {
  // expected-error @+1 {{DPI ABI category requires width 32}}
  layout = #dpi.abi<kind = int, direction = input, width = 8,
                    fourState = false, isSigned = true>}

// -----

// expected-error @+1 {{'dpi.lexical_scopes' belongs on the root scope of a simulation design}}
func.func private @misplaced() attributes {dpi.lexical_scopes = []}

// -----

simulation.design @nonroot {
  simulation.scope.decl 0
  // expected-error @+1 {{'dpi.lexical_scopes' belongs on the root scope of a simulation design}}
  simulation.scope.decl 1 parent 0 {dpi.lexical_scopes = []}
}

// -----

simulation.design @wrong_entry {
  // expected-error @+1 {{must contain only #dpi.scope entries}}
  simulation.scope.decl 0 {dpi.lexical_scopes = ["pkg"]}
}

// -----

// expected-error @+1 {{DPI scope requires a nonempty name without NUL bytes}}
#empty = #dpi.scope<parent = 0, name = "", unitFs = 1000, precisionFs = 1>
module {}

// -----

// expected-error @+1 {{DPI scope requires a nonempty name without NUL bytes}}
#nul = #dpi.scope<parent = 0, name = "a\00b", unitFs = 1000, precisionFs = 1>
module {}

// -----

// expected-error @+1 {{DPI time scales must be decimal powers from 1 fs to 100 s}}
#invalid_unit = #dpi.scope<parent = 0, name = "pkg", unitFs = 12, precisionFs = 1>
module {}

// -----

// expected-error @+1 {{DPI scope time unit is finer than its precision}}
#invalid_precision = #dpi.scope<parent = 0, name = "pkg", unitFs = 1000, precisionFs = 1000000>
module {}

// -----

simulation.design @global_precision attributes {time_precision_fs = 1000 : i64} {
  // expected-error @+1 {{DPI scope precision is finer than the design precision}}
  simulation.scope.decl 0 {dpi.lexical_scopes = [
    #dpi.scope<parent = 0, name = "pkg", unitFs = 1000, precisionFs = 1>]}
}

// -----

simulation.design @parent {
  // expected-error @+1 {{DPI scope parent must precede its child}}
  simulation.scope.decl 0 {dpi.lexical_scopes = [
    #dpi.scope<parent = 2, name = "top.g", unitFs = 1000000, precisionFs = 1000000>]}
  simulation.scope.decl 1 parent 0 hierarchy "top"
}

// -----

simulation.design @duplicate {
  // expected-error @+1 {{duplicate DPI scope name "top"}}
  simulation.scope.decl 0 {dpi.lexical_scopes = [
    #dpi.scope<parent = 1, name = "top", unitFs = 1000000, precisionFs = 1000000>]}
  simulation.scope.decl 1 parent 0 hierarchy "top"
}

// -----

llvm.func @wrong()
simulation.design @bad_adapter {
  simulation.scope.decl 0
  simulation.code_unit.decl 1 in 0 function hierarchy "bad_adapter.call"
  simulation.func @call(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
      attributes {code_unit_id = 1 : i64, entry_kind = 8 : i32} {
    %x = arith.constant 1 : i32
    // expected-error @+1 {{requires an LLVM word adapter of type i32(ptr, ptr, ptr, ptr)}}
    %s = simulation.dpi.call "f" id 17 scope 0 context %ctx : !simulation.context(%x) {
      abi_signature = [#dpi.abi<kind = int, direction = input, width = 32,
                                 fourState = false, isSigned = true>],
      dpi.word_adapter = @wrong, is_context = false, is_pure = false, is_task = false,
      source_file = "f.sv", source_line = 1 : i32, source_column = 1 : i32
    } : (i32) -> !runtime.status
    simulation.return
  }
}

// -----

llvm.func @wrong_abi(!llvm.ptr, !llvm.ptr, !llvm.ptr, !llvm.ptr) -> i32
simulation.design @bad_signature {
  simulation.scope.decl 0
  simulation.code_unit.decl 1 in 0 function hierarchy "bad_signature.call"
  simulation.func @call(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
      attributes {code_unit_id = 1 : i64, entry_kind = 8 : i32} {
    %x = arith.constant 1 : i32
    // expected-error @+1 {{word adapter does not match the import signature}}
    %s = simulation.dpi.call "f" id 17 scope 0 context %ctx : !simulation.context(%x) {
      abi_signature = [#dpi.abi<kind = int, direction = input, width = 32,
                                 fourState = false, isSigned = true>],
      dpi.word_adapter = @wrong_abi, is_context = false, is_pure = false, is_task = false,
      source_file = "f.sv", source_line = 1 : i32, source_column = 1 : i32
    } : (i32) -> !runtime.status
    simulation.return
  }
}

// -----

// expected-error @+1 {{belongs on a DPI import or its lowered call}}
module attributes {schedule.eval.inline_word_import} {}

// -----

simulation.design @context_import {
  simulation.scope.decl 0
  simulation.code_unit.decl 1 in 0 function hierarchy "context_import.call"
  simulation.func @call(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
      attributes {code_unit_id = 1 : i64, entry_kind = 8 : i32} {
    %x = arith.constant 1 : i32
    // expected-error @+1 {{inline word import requires a non-context function with a word signature}}
    %s = simulation.dpi.call "f" id 17 scope 0 context %ctx : !simulation.context(%x) {
      abi_signature = [#dpi.abi<kind = int, direction = input, width = 32,
                                 fourState = false, isSigned = true>],
      schedule.eval.inline_word_import, is_context = true, is_pure = false, is_task = false,
      source_file = "f.sv", source_line = 1 : i32, source_column = 1 : i32
    } : (i32) -> !runtime.status
    simulation.return
  }
}
