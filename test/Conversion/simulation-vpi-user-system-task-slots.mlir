// RUN: talos-opt %s -o /dev/null
// RUN: env TALOS_TEST_INPUT=%s %obj_root/test/talos-design-database-dump-test \
// RUN:   --gtest_filter=GeneratedDesignDatabase.UserSystemTaskSlots

// IEEE 1800-2023 36.9.1: a startup routine registers a user-defined system
// task. Each call site of one keeps a dense slot in its call-site binding; the
// runtime binds the slots to registrations when compilation ends (36.10.2),
// runs compiletf once per call site (36.8.2) and calltf at each execution
// (36.8.3). The built-in $display keeps no slot.
module attributes {
  llvm.data_layout = "e-p:64:64-i64:64-i32:32-i16:16-i8:8",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @user_system_tasks {
    simulation.scope.decl 0 hierarchy "$root"
    simulation.scope.decl 1 parent 0 hierarchy "top" vpi_kind 32
    simulation.code_unit.decl 44 in 1 initial hierarchy "top.initial"
    simulation.vpi_call.decl @probe id 20 in 44 scope 1 type 57 name "$probe" <{user_task_slot = 0 : i32}>
    simulation.vpi_call.decl @display id 21 in 44 scope 1 type 57 name "$display"
    simulation.vpi_call.decl @probe_again id 22 in 44 scope 1 type 57 name "$probe" <{user_task_slot = 1 : i32}>
    simulation.vpi_call.decl @finish id 23 in 44 scope 1 type 57 name "$finish_now" <{user_task_slot = 2 : i32}>
    simulation.func @initial(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 1 : i32, code_unit_id = 44 : i64}> {
      simulation.vpi.user_system_task %ctx slot 0
      simulation.vpi.user_system_task %ctx slot 1
      simulation.vpi.user_system_task %ctx slot 2
      simulation.return
    }
  }
}
