// RUN: talos-opt %s --split-input-file --verify-diagnostics

// IEEE 1800-2023 36.9.1: the runtime binds each user-defined system task call
// site to its registration through a dense slot. Types 56 and 57 are
// vpiSysFuncCall and vpiSysTaskCall; user-defined system functions are not
// supported yet.

module {
  simulation.design @task_call_kind {
    simulation.scope.decl 0 hierarchy "$root"
    simulation.scope.decl 1 parent 0 hierarchy "top" vpi_kind 32
    simulation.code_unit.decl 2 in 1 initial hierarchy "top.initial"
    // expected-error@+1 {{user system task slot requires a system task call}}
    simulation.vpi_call.decl @call id 1 in 2 scope 1 type 56 name "$t" <{user_task_slot = 0 : i32}>
  }
}

// -----

module {
  simulation.design @duplicate_slot {
    simulation.scope.decl 0 hierarchy "$root"
    simulation.scope.decl 1 parent 0 hierarchy "top" vpi_kind 32
    simulation.code_unit.decl 2 in 1 initial hierarchy "top.initial"
    simulation.vpi_call.decl @first id 1 in 2 scope 1 type 57 name "$t" <{user_task_slot = 0 : i32}>
    // expected-error@+1 {{duplicates a user system task slot}}
    simulation.vpi_call.decl @second id 2 in 2 scope 1 type 57 name "$t" <{user_task_slot = 0 : i32}>
  }
}

// -----

module {
  // expected-error@+1 {{user system task slots must be dense}}
  simulation.design @sparse_slot {
    simulation.scope.decl 0 hierarchy "$root"
    simulation.scope.decl 1 parent 0 hierarchy "top" vpi_kind 32
    simulation.code_unit.decl 2 in 1 initial hierarchy "top.initial"
    simulation.vpi_call.decl @call id 1 in 2 scope 1 type 57 name "$t" <{user_task_slot = 1 : i32}>
  }
}

// -----

module {
  simulation.design @unbound_task {
    simulation.scope.decl 0 hierarchy "$root"
    simulation.scope.decl 1 parent 0 hierarchy "top" vpi_kind 32
    simulation.code_unit.decl 2 in 1 initial hierarchy "top.initial"
    simulation.vpi_call.decl @call id 1 in 2 scope 1 type 57 name "$t" <{user_task_slot = 0 : i32}>
    simulation.func private @host(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 2 : i64, entry_kind = 1 : i32}> {
      // expected-error@+1 {{requires a user system task call site}}
      simulation.vpi.user_system_task %ctx slot 1
      simulation.return
    }
  }
}
