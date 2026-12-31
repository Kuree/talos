// RUN: talos-opt %s --encode-talos-sim-to-bytecode='vpi=off' | FileCheck %s --check-prefix=LINK
// LINK: runtime.features = #runtime.features<sdf>
// RUN: talos-opt %s --convert-talos-sim-processes-to-llvm-coroutines | FileCheck %s

// The calls of a design name the same objects, so they share one constant. Each
// passes its number.
// CHECK: llvm.mlir.global {{.*}}@[[TABLE:__talos_sdf_table.0]]("2 {{.*}}")
// CHECK-NOT: llvm.mlir.global {{.*}}@__talos_sdf_table
// CHECK: llvm.mlir.addressof @[[TABLE]]
// CHECK: %[[FIRST:.*]] = llvm.mlir.constant(0 : i32)
// CHECK: llvm.call @talos_rt_v1_sdf_annotate({{.*}}, %[[FIRST]])
// CHECK: llvm.mlir.addressof @[[TABLE]]
// CHECK: %[[SECOND:.*]] = llvm.mlir.constant(1 : i32)
// CHECK: llvm.call @talos_rt_v1_sdf_annotate({{.*}}, %[[SECOND]])

module attributes {
  llvm.data_layout = "e-p:64:64-i64:64-i32:32-i16:16-i8:8",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @design {
    simulation.code_unit.decl 1 in 0 initial hierarchy "top"
    simulation.scope.decl 0
    simulation.func @annotate(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 1 : i32, code_unit_id = 1 : i64}> attributes {simulation.hierarchical_name = "top"} {
      %file = simulation.string.literal "x.sdf"
      %log = simulation.string.literal ""
      simulation.file.sdf_annotate %ctx, %file, %log <{call = 0 : i32, table = "2 1000 100 100 1 3:top3:top1000 1000 0 0 0 0 2 0 1 1 0:0 0 0 2 2 0:0 0 0 0 0 0 "}>
          : (!simulation.context, !simulation.string, !simulation.string) -> ()
      simulation.file.sdf_annotate %ctx, %file, %log <{call = 1 : i32, table = "2 1000 100 100 1 3:top3:top1000 1000 0 0 0 0 2 0 1 1 0:0 0 0 2 2 0:0 0 0 0 0 0 "}>
          : (!simulation.context, !simulation.string, !simulation.string) -> ()
      simulation.return
    }
  }
}
