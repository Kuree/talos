// RUN: talos-opt %s --convert-talos-sim-processes-to-llvm-coroutines --verify-each | FileCheck %s
// RUN: talos-opt %s --convert-talos-sim-processes-to-llvm-coroutines | talos-translate --allow-unregistered-dialect --mlir-to-llvmir | opt -passes=verify -disable-output

#arg = #dpi.abi<kind = int, direction = input, width = 32, fourState = false, isSigned = true>
#res = #dpi.abi<kind = int, direction = result, width = 32, fourState = false, isSigned = true>
module attributes {native.closed_executable, native.two_state,
    llvm.data_layout = "e-p:64:64-i64:64-i32:32-i16:16-i8:8"} {
  llvm.func @__talos_dpi_words_17()
  // A compatible external callback declaration has no body to specialize.
  llvm.func @__talos_dpi_thunk_19(!llvm.ptr, i32, !llvm.ptr, i32, !llvm.ptr, i32, !llvm.ptr) -> i32
      attributes {dpi.c_identifier = "external_sum", dpi.abi_signature = [#arg, #res]}
  simulation.design @dpi {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 function hierarchy "dpi.sum" {
      dpi.abi_signature = [#arg, #res], dpi.c_identifier = "sum",
      dpi.import, dpi.import_id = 17 : i32, dpi.logical_inputs = 1 : i32
    }
    simulation.code_unit.decl 2 in 0 function hierarchy "dpi.call"
    simulation.code_unit.decl 3 in 0 function hierarchy "dpi.external_sum" {
      dpi.abi_signature = [#arg, #res], dpi.c_identifier = "external_sum",
      dpi.import, dpi.import_id = 19 : i32, dpi.logical_inputs = 1 : i32
    }
    simulation.func @call(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        attributes {code_unit_id = 2 : i64, entry_kind = 8 : i32} {
      %x = arith.constant -3 : i32
      %v:2 = simulation.dpi.call "sum" id 17 scope 0 context %ctx : !simulation.context(%x) {
        abi_signature = [#arg, #res], is_context = false, is_pure = false,
        is_task = false, source_file = "dpi.sv", source_line = 1 : i32, source_column = 1 : i32
      } : (i32) -> (i32, !runtime.status)
      %w:2 = simulation.dpi.call "external_sum" id 19 scope 0 context %ctx : !simulation.context(%x) {
        abi_signature = [#arg, #res], is_context = false, is_pure = false,
        is_task = false, source_file = "dpi.sv", source_line = 2 : i32, source_column = 1 : i32
      } : (i32) -> (i32, !runtime.status)
      simulation.return
    }
  }
}

// CHECK: llvm.mlir.addressof @[[ADAPTER:__talos_dpi_words_17_[0-9]+]]
// CHECK: llvm.call @talos_rt_v1_import_call_words
// CHECK: llvm.func internal @[[ADAPTER]](
// CHECK: [[EXPECTED:%[0-9]+]] = llvm.mlir.addressof @__talos_dpi_thunk_17
// CHECK: [[MATCH:%[0-9]+]] = llvm.icmp "eq" %arg1, [[EXPECTED]]
// CHECK: llvm.cond_br [[MATCH]]
// CHECK: llvm.call %arg1(
// CHECK: llvm.call @sum(
// CHECK: llvm.func internal @__talos_dpi_words_19(
// CHECK-NOT: llvm.cond_br
// CHECK: llvm.call %arg1(
