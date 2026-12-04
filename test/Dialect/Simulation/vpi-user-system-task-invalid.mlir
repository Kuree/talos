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

// -----

module {
  simulation.design @string_metadata {
    simulation.scope.decl 0 hierarchy "$root"
    simulation.scope.decl 1 parent 0 hierarchy "top" vpi_kind 32
    simulation.code_unit.decl 2 in 1 initial hierarchy "top.initial"
    // expected-error@+1 {{string constant metadata requires a VPI expression}}
    simulation.vpi_call.decl @call id 1 in 2 scope 1 type 57 name "$t" {simulation.vpi_string_constant}
  }
}

// -----

// IEEE 1800-2023 37.42 detail 8: null (a source-only vpiConstant, source
// flags 512) and an omitted argument (vpiOperation, vpiOpType vpiNullOp 36)
// are whole system task arguments (selector 89, vpiArgument).

module {
  simulation.design @null_outside_argument {
    simulation.scope.decl 0 hierarchy "$root"
    simulation.scope.decl 1 parent 0 hierarchy "top" vpi_kind 32
    simulation.code_unit.decl 2 in 1 initial hierarchy "top.initial"
    simulation.vpi_call.decl @call id 1 in 2 scope 1 type 57 name "$t" <{user_task_slot = 0 : i32}>
    // expected-error@+1 {{null and an omitted argument require a source-only system call argument slot}}
    simulation.vpi_expression.decl @null id 0 type 7 in 1 owned_by <kind = symbol, symbol = @call> selector 88 iterate ordinal 0 <{source_flags = 512 : i32, source_only}>
  }
}

// -----

module {
  simulation.design @omitted_with_value {
    simulation.scope.decl 0 hierarchy "$root"
    simulation.scope.decl 1 parent 0 hierarchy "top" vpi_kind 32
    simulation.code_unit.decl 2 in 1 initial hierarchy "top.initial"
    simulation.vpi_call.decl @call id 1 in 2 scope 1 type 57 name "$t" <{user_task_slot = 0 : i32}>
    // expected-error@+1 {{null and an omitted argument require a source-only system call argument slot}}
    simulation.vpi_expression.decl @omitted id 0 type 39 in 1 owned_by <kind = symbol, symbol = @call> selector 89 iterate ordinal 0 <{op_type = 36 : i32}>
  }
}

// -----

// Detail 8: a string literal argument is a vpiConstant of vpiConstType
// vpiStringConst; it keeps its typed value, so it is never source-only.

module {
  simulation.design @string_source_only {
    simulation.scope.decl 0 hierarchy "$root"
    simulation.scope.decl 1 parent 0 hierarchy "top" vpi_kind 32
    simulation.code_unit.decl 2 in 1 initial hierarchy "top.initial"
    simulation.vpi_call.decl @call id 1 in 2 scope 1 type 57 name "$t" <{user_task_slot = 0 : i32}>
    // expected-error@+1 {{string constant must be a typed literal constant}}
    simulation.vpi_expression.decl @text id 0 type 7 in 1 owned_by <kind = symbol, symbol = @call> selector 89 iterate ordinal 0 <{source_only}> {simulation.vpi_string_constant}
  }
}

// -----

module {
  simulation.design @user_call_cannot_own_null_argument {
    simulation.scope.decl 0 hierarchy "$root"
    simulation.scope.decl 1 parent 0 hierarchy "top" vpi_kind 32
    simulation.code_unit.decl 2 in 1 initial hierarchy "top.initial"
    simulation.code_unit.decl 3 in 1 function hierarchy "top.f"
    simulation.vpi_call.decl @call id 1 in 2 scope 1 type 19 name "f" callee 3
    // expected-error@+1 {{null and an omitted argument require a source-only system call argument slot}}
    simulation.vpi_expression.decl @null id 0 type 7 in 1 owned_by <kind = symbol, symbol = @call> selector 89 iterate ordinal 0 <{source_flags = 512 : i32, source_only}>
    simulation.vpi_relation.decl <kind = symbol, symbol = @call> selector 89 iterate ordinal 0 to <kind = symbol, symbol = @null>
  }
}

// -----

module {
  simulation.design @statement_parent_order {
    simulation.scope.decl 0 hierarchy "$root"
    simulation.scope.decl 1 parent 0 hierarchy "top" vpi_kind 32
    simulation.code_unit.decl 2 in 1 initial hierarchy "top.initial"
    simulation.statement.decl 11 in 2 scope 1 type 33 name "outer" <{is_scope}>
    // expected-error@+1 {{parent statement ID must be smaller than its child ID}}
    simulation.statement.decl 10 in 2 scope 1 type 33 parent 11 name "inner" <{is_scope}>
    simulation.statement_site.decl 1 on 11 phase 0
    simulation.statement_site.decl 2 on 10 phase 0
  }
}
