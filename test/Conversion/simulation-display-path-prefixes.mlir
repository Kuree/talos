// RUN: talos-opt %s --encode-talos-sim-to-bytecode='vpi=full' --convert-talos-sim-processes-to-llvm-coroutines | FileCheck %s

// Read the NUL-terminated names from the serialized design database.
// CHECK: llvm.mlir.global external constant @__talos_design_database_v1(
// CHECK-SAME: $class.1.C:label\00$class.1.Cextra.member\00C#(\22a.$shadow.1.b\22)::text\00
// CHECK-SAME: C::member\00C::renamed\00C::renamed[2]\00
// CHECK-SAME: top.word\00top.word.field\00top.word[3]\00

module attributes {llvm.data_layout = "e-p:64:64-i64:64"} {
  simulation.design @design attributes {
    simulation.display_paths = {
      "$class.1.C" = "C",
      "$class.1.C::items" = "C::renamed",
      "top.word.$shadow.1" = "top.word"
    }
  } {
    simulation.scope.decl 0 hierarchy "top"
    simulation.storage.decl 0 in 0 : i32 design hierarchy "top.word.$shadow.1"
    simulation.storage.decl 1 in 0 : i32 design hierarchy "top.word.$shadow.1.field"
    simulation.storage.decl 2 in 0 : i32 design hierarchy "top.word.$shadow.1[3]"
    simulation.storage.decl 3 in 0 : i32 design hierarchy "$class.1.C::member"
    simulation.storage.decl 4 in 0 : i32 design hierarchy "$class.1.C::items"
    simulation.storage.decl 5 in 0 : i32 design hierarchy "$class.1.C::items[2]"
    simulation.storage.decl 6 in 0 : i32 design hierarchy "$class.1.C:label"
    simulation.storage.decl 7 in 0 : i32 design hierarchy "$class.1.Cextra.member"
    simulation.storage.decl 8 in 0 : i32 design hierarchy "C#(\22a.$shadow.1.b\22)::text"
    simulation.code_unit.decl 1 in 0 initial hierarchy "top.process"
    simulation.func @process(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 1 : i64, entry_kind = 1 : i32}> {
      simulation.return
    }
  }
}
