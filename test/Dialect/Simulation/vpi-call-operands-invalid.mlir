// RUN: talos-opt %s --split-input-file --verify-diagnostics -o /dev/null

// A function call occurrence keeps its elaborated result type so an operation
// can use it as an operand (IEEE 1800-2023 37.59).

#int = #simulation.vpi_type<kind = int, isSigned = true, isFourState = false, range = [31, 0], children = [], childNames = []>
module {
  simulation.design @untyped_semantics {
    simulation.scope.decl 0 hierarchy "$root"
    simulation.scope.decl 1 parent 0 hierarchy "top" vpi_kind 32
    simulation.code_unit.decl 44 in 1 initial hierarchy "top.initial"
    // expected-error @+1 {{call result type requires its VPI type semantics}}
    simulation.vpi_call.decl @c id 1 in 44 scope 1 type 56 name "$countones" : i32
  }
}

// -----

#int = #simulation.vpi_type<kind = int, isSigned = true, isFourState = false, range = [31, 0], children = [], childNames = []>
module {
  simulation.design @task_result {
    simulation.scope.decl 0 hierarchy "$root"
    simulation.scope.decl 1 parent 0 hierarchy "top" vpi_kind 32
    simulation.code_unit.decl 44 in 1 initial hierarchy "top.initial"
    // expected-error @+1 {{only an expression function call has a result type}}
    simulation.vpi_call.decl @c id 1 in 44 scope 1 type 57 name "$display" : i32 <{vpi_type = #int}>
  }
}

// -----

#int = #simulation.vpi_type<kind = int, isSigned = true, isFourState = false, range = [31, 0], children = [], childNames = []>
module {
  simulation.design @statement_result {
    simulation.scope.decl 0 hierarchy "$root"
    simulation.scope.decl 1 parent 0 hierarchy "top" vpi_kind 32
    simulation.code_unit.decl 44 in 1 initial hierarchy "top.initial"
    simulation.statement.decl 11 in 44 scope 1 type 19
    simulation.statement_site.decl 111 on 11 phase 0
    simulation.vpi_statement_relation.decl code_unit 44 type 24 selector 104 ordinal 0 modes 1 to 11
    simulation.func @run(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 1 : i32, code_unit_id = 44 : i64}> { simulation.return }
    // expected-error @+1 {{only an expression function call has a result type}}
    simulation.vpi_call.decl @c id 1 in 44 scope 1 type 19 name "f" statement 11 : i32 <{vpi_type = #int}>
  }
}

// -----

#int = #simulation.vpi_type<kind = int, isSigned = true, isFourState = false, range = [31, 0], children = [], childNames = []>
module {
  simulation.design @unpacked_result {
    simulation.scope.decl 0 hierarchy "$root"
    simulation.scope.decl 1 parent 0 hierarchy "top" vpi_kind 32
    simulation.code_unit.decl 44 in 1 initial hierarchy "top.initial"
    // expected-error @+1 {{call result type must be packed integral or real}}
    simulation.vpi_call.decl @c id 1 in 44 scope 1 type 56 name "$countones" : f32 <{vpi_type = #int}>
  }
}

// -----

#int = #simulation.vpi_type<kind = int, isSigned = true, isFourState = false, range = [31, 0], children = [], childNames = []>
module {
  simulation.design @other_scope {
    simulation.scope.decl 0 hierarchy "$root"
    simulation.scope.decl 1 parent 0 hierarchy "top" vpi_kind 32
    simulation.scope.decl 2 parent 1 hierarchy "top.u" vpi_kind 32
    simulation.code_unit.decl 44 in 1 initial hierarchy "top.initial"
    simulation.code_unit.decl 45 in 2 initial hierarchy "top.u.initial"
    simulation.statement.decl 11 in 44 scope 1 type 3
    simulation.statement_site.decl 111 on 11 phase 0
    simulation.vpi_statement_relation.decl code_unit 44 type 24 selector 104 ordinal 0 modes 1 to 11
    simulation.func @run(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 1 : i32, code_unit_id = 44 : i64}> { simulation.return }
    simulation.func @run_u(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 1 : i32, code_unit_id = 45 : i64}> { simulation.return }
    simulation.vpi_call.decl @c id 1 in 45 scope 2 type 56 name "$countones" : i32 <{vpi_type = #int}>
    simulation.vpi_expression.decl @sum id 100 type 39 in 1 owned_by #simulation.vpi_ref<kind = statement, id = 11 : i64> selector 82 handle ordinal 0 : i32 <{vpi_type = #int, op_type = 24 : i32}>
    simulation.vpi_relation.decl #simulation.vpi_ref<kind = statement, id = 11 : i64> selector 82 handle ordinal 0 to #simulation.vpi_ref<kind = symbol, symbol = @sum>
    // expected-error @+1 {{call operand requires an expression call in the same scope}}
    simulation.vpi_relation.decl #simulation.vpi_ref<kind = symbol, symbol = @sum> selector 97 iterate ordinal 0 to #simulation.vpi_ref<kind = symbol, symbol = @c>
    simulation.vpi_expression.decl @two id 101 type 7 in 1 owned_by #simulation.vpi_ref<kind = symbol, symbol = @sum> selector 97 iterate ordinal 1 : i32 <{vpi_type = #int, immutable_value = #simulation.frozen_constant<value = [2 : i32, 0 : i32], isSigned = true> : i32}>
    simulation.vpi_relation.decl #simulation.vpi_ref<kind = symbol, symbol = @sum> selector 97 iterate ordinal 1 to #simulation.vpi_ref<kind = symbol, symbol = @two>
  }
}

// -----

// The same operand without a result type has no value shape.
#int = #simulation.vpi_type<kind = int, isSigned = true, isFourState = false, range = [31, 0], children = [], childNames = []>
module {
  simulation.design @untyped_operand {
    simulation.scope.decl 0 hierarchy "$root"
    simulation.scope.decl 1 parent 0 hierarchy "top" vpi_kind 32
    simulation.code_unit.decl 44 in 1 initial hierarchy "top.initial"
    simulation.statement.decl 11 in 44 scope 1 type 3
    simulation.statement_site.decl 111 on 11 phase 0
    simulation.vpi_statement_relation.decl code_unit 44 type 24 selector 104 ordinal 0 modes 1 to 11
    simulation.func @run(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 1 : i32, code_unit_id = 44 : i64}> { simulation.return }
    simulation.vpi_call.decl @c id 1 in 44 scope 1 type 56 name "$countones"
    // expected-error @+1 {{expression operand requires an exact integral value or source-only syntax}}
    simulation.vpi_expression.decl @sum id 100 type 39 in 1 owned_by #simulation.vpi_ref<kind = statement, id = 11 : i64> selector 82 handle ordinal 0 : i32 <{vpi_type = #int, op_type = 24 : i32}>
    simulation.vpi_relation.decl #simulation.vpi_ref<kind = statement, id = 11 : i64> selector 82 handle ordinal 0 to #simulation.vpi_ref<kind = symbol, symbol = @sum>
    simulation.vpi_relation.decl #simulation.vpi_ref<kind = symbol, symbol = @sum> selector 97 iterate ordinal 0 to #simulation.vpi_ref<kind = symbol, symbol = @c>
    simulation.vpi_expression.decl @two id 101 type 7 in 1 owned_by #simulation.vpi_ref<kind = symbol, symbol = @sum> selector 97 iterate ordinal 1 : i32 <{vpi_type = #int, immutable_value = #simulation.frozen_constant<value = [2 : i32, 0 : i32], isSigned = true> : i32}>
    simulation.vpi_relation.decl #simulation.vpi_ref<kind = symbol, symbol = @sum> selector 97 iterate ordinal 1 to #simulation.vpi_ref<kind = symbol, symbol = @two>
  }
}

// -----

// A typed call operand in the same scope is valid.
#int = #simulation.vpi_type<kind = int, isSigned = true, isFourState = false, range = [31, 0], children = [], childNames = []>
module {
  simulation.design @typed_operand {
    simulation.scope.decl 0 hierarchy "$root"
    simulation.scope.decl 1 parent 0 hierarchy "top" vpi_kind 32
    simulation.code_unit.decl 44 in 1 initial hierarchy "top.initial"
    simulation.statement.decl 11 in 44 scope 1 type 3
    simulation.statement_site.decl 111 on 11 phase 0
    simulation.vpi_statement_relation.decl code_unit 44 type 24 selector 104 ordinal 0 modes 1 to 11
    simulation.func @run(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 1 : i32, code_unit_id = 44 : i64}> { simulation.return }
    simulation.vpi_call.decl @c id 1 in 44 scope 1 type 56 name "$countones" : i32 <{vpi_type = #int}>
    simulation.vpi_expression.decl @sum id 100 type 39 in 1 owned_by #simulation.vpi_ref<kind = statement, id = 11 : i64> selector 82 handle ordinal 0 : i32 <{vpi_type = #int, op_type = 24 : i32}>
    simulation.vpi_relation.decl #simulation.vpi_ref<kind = statement, id = 11 : i64> selector 82 handle ordinal 0 to #simulation.vpi_ref<kind = symbol, symbol = @sum>
    simulation.vpi_relation.decl #simulation.vpi_ref<kind = symbol, symbol = @sum> selector 97 iterate ordinal 0 to #simulation.vpi_ref<kind = symbol, symbol = @c>
    simulation.vpi_expression.decl @two id 101 type 7 in 1 owned_by #simulation.vpi_ref<kind = symbol, symbol = @sum> selector 97 iterate ordinal 1 : i32 <{vpi_type = #int, immutable_value = #simulation.frozen_constant<value = [2 : i32, 0 : i32], isSigned = true> : i32}>
    simulation.vpi_relation.decl #simulation.vpi_ref<kind = symbol, symbol = @sum> selector 97 iterate ordinal 1 to #simulation.vpi_ref<kind = symbol, symbol = @two>
  }
}
