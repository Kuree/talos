// RUN: talos-opt %s --talos-sim-materialize-dpi-exports --convert-talos-sim-processes-to-llvm-coroutines | FileCheck %s

// The body of an exported function is copied into the bridge that C calls. The block
// that returns the value is listed before the block that loads it, as the
// blocks of a two-state copy can be; the copy must use its own load.

// CHECK-LABEL: llvm.func @late.__talos_dpi_export_bridge
// CHECK: llvm.add %[[VALUE:[0-9]+]], %{{.*}} : i16
// CHECK: %[[VALUE]] = llvm.load %{{.*}} : !llvm.ptr -> i16

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu",
  dpi.has_exports
} {
  simulation.design @exports {
    simulation.scope.decl 0 hierarchy "exports"
    simulation.storage.decl 0 in 0 : i16 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "exports.root"
    simulation.code_unit.decl 10 in 0 function hierarchy "exports.late"

    simulation.func @__talos_root(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 1 : i64, entry_kind = 0 : i32}> {
      simulation.return
    }

    simulation.func @late(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %state: !simulation.ref<i16>
            {simulation.capture_kind = 3 : i32,
             simulation.descriptor_id = 0 : i64}) -> i16
        <{code_unit_id = 10 : i64, entry_kind = 8 : i32}> attributes {
          dpi.export,
          dpi.c_identifier = "export_late",
          dpi.export_id = 101 : i32,
          dpi.scope_id = 0 : i64,
          dpi.logical_inputs = 0 : i32,
          dpi.abi_signature = [
            #dpi.abi<kind = shortint, direction = result, width = 16,
                     fourState = false, isSigned = true>
          ]
        } {
      cf.br ^load
    ^use:
      %one = arith.constant 1 : i16
      %next = arith.addi %value, %one : i16
      simulation.return %next : i16
    ^load:
      %value = simulation.ref.load %state : !simulation.ref<i16> -> i16
      cf.br ^use
    }
  }
}
