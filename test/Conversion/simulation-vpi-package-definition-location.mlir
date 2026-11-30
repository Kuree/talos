// RUN: env TALOS_TEST_INPUT=%s TALOS_TEST_OUTPUT=%t \
// RUN:   TALOS_TEST_VPI=read %obj_root/test/talos-design-database-dump-test \
// RUN:   --gtest_filter=GeneratedDesignDatabase.Dump
// RUN: FileCheck %s --input-file=%t

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @design {
    simulation.scope.decl 0 hierarchy "$root"
    simulation.vpi_object.anchor @pkg id 0 type 600 in 0 ordinal 0
        hierarchy "pkg" debug "pkg" {
      definition_loc = loc("pkg.sv":7:1),
      vpi_properties = #simulation.vpi_properties<[
        #simulation.vpi_property<selector = 9 : i32, value = "pkg">
      ]>
    }
    simulation.code_unit.decl 1 in 0 initial hierarchy "$root.initial"
    simulation.func @initial(%ctx: !simulation.context
        {simulation.capture_kind = 0 : i32})
        <{entry_kind = 1 : i32, code_unit_id = 1 : i64}> {
      simulation.return
    }
  }
}

// CHECK: static_object name=pkg:: vpi_kind=600 id=0 scope=$root
// CHECK-DAG: fixed_property source_table=3 source=0 selector=9 kind=3 value=pkg
// CHECK-DAG: fixed_property source_table=3 source=0 selector=15 kind=3 value=pkg.sv
// CHECK-DAG: fixed_property source_table=3 source=0 selector=16 kind=1 value=7
