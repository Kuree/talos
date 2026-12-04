// RUN: talos-opt %s --split-input-file --verify-diagnostics -o /dev/null

// IEEE 1800-2023 37.52 detail 2: vpiAlwaysOp and vpiEventuallyOp operands are
// the property, then the left and right range. It gives no rule for an
// operator written without a range (always p, s_eventually p); our reading is
// that it has only the property operand.

// An always without a range.
#bit = #simulation.vpi_type<kind = bit, isSigned = false, isFourState = false, range = [0, 0], children = [], childNames = []>
#int = #simulation.vpi_type<kind = int, isSigned = true, isFourState = false, range = [31, 0], children = [], childNames = []>
module {
  simulation.design @always_without_range {
    simulation.scope.decl 0 hierarchy "$root"
    simulation.scope.decl 1 parent 0 hierarchy "top" vpi_kind 32
    simulation.storage.decl 0 in 1 : i1 design hierarchy "top.a" <{vpi_type = #bit}>
    simulation.vpi_object.anchor @top id 0 type 32 in 1 ordinal 0 hierarchy "top" debug "top" <{backing = #simulation.vpi_backing<kind = scope, id = 1 : i64>}>
    simulation.vpi_object.anchor @check id 1 type 686 in 1 parent @top ordinal 0 hierarchy "top.check" debug "check"
    simulation.vpi_object.anchor @spec id 2 type 656 in 1 parent @check ordinal 0 hierarchy "" debug ""
    simulation.vpi_expression.decl @always id 6 type 39 in 1 owned_by #simulation.vpi_ref<kind = symbol, symbol = @spec> selector 657 handle ordinal 0 <{op_type = 90 : i32, source_only, source_flags = 3 : i32}>
    simulation.vpi_relation.decl #simulation.vpi_ref<kind = symbol, symbol = @spec> selector 657 handle ordinal 0 to #simulation.vpi_ref<kind = symbol, symbol = @always>
    simulation.vpi_relation.decl #simulation.vpi_ref<kind = symbol, symbol = @always> selector 97 iterate ordinal 0 to #simulation.vpi_ref<kind = storage, id = 0 : i64> {simulation.vpi_expression_identifier = "a"}
  }
}

// -----

// An s_eventually without a range.
#bit = #simulation.vpi_type<kind = bit, isSigned = false, isFourState = false, range = [0, 0], children = [], childNames = []>
#int = #simulation.vpi_type<kind = int, isSigned = true, isFourState = false, range = [31, 0], children = [], childNames = []>
module {
  simulation.design @eventually_without_range {
    simulation.scope.decl 0 hierarchy "$root"
    simulation.scope.decl 1 parent 0 hierarchy "top" vpi_kind 32
    simulation.storage.decl 0 in 1 : i1 design hierarchy "top.a" <{vpi_type = #bit}>
    simulation.vpi_object.anchor @top id 0 type 32 in 1 ordinal 0 hierarchy "top" debug "top" <{backing = #simulation.vpi_backing<kind = scope, id = 1 : i64>}>
    simulation.vpi_object.anchor @check id 1 type 686 in 1 parent @top ordinal 0 hierarchy "top.check" debug "check"
    simulation.vpi_object.anchor @spec id 2 type 656 in 1 parent @check ordinal 0 hierarchy "" debug ""
    simulation.vpi_expression.decl @always id 6 type 39 in 1 owned_by #simulation.vpi_ref<kind = symbol, symbol = @spec> selector 657 handle ordinal 0 <{op_type = 91 : i32, source_only, source_flags = 7 : i32}>
    simulation.vpi_relation.decl #simulation.vpi_ref<kind = symbol, symbol = @spec> selector 657 handle ordinal 0 to #simulation.vpi_ref<kind = symbol, symbol = @always>
    simulation.vpi_relation.decl #simulation.vpi_ref<kind = symbol, symbol = @always> selector 97 iterate ordinal 0 to #simulation.vpi_ref<kind = storage, id = 0 : i64> {simulation.vpi_expression_identifier = "a"}
  }
}

// -----

// IEEE 1800-2023 16.12: s_always requires a range.
#bit = #simulation.vpi_type<kind = bit, isSigned = false, isFourState = false, range = [0, 0], children = [], childNames = []>
#int = #simulation.vpi_type<kind = int, isSigned = true, isFourState = false, range = [31, 0], children = [], childNames = []>
module {
  simulation.design @strong_always_without_range {
    simulation.scope.decl 0 hierarchy "$root"
    simulation.scope.decl 1 parent 0 hierarchy "top" vpi_kind 32
    simulation.storage.decl 0 in 1 : i1 design hierarchy "top.a" <{vpi_type = #bit}>
    simulation.vpi_object.anchor @top id 0 type 32 in 1 ordinal 0 hierarchy "top" debug "top" <{backing = #simulation.vpi_backing<kind = scope, id = 1 : i64>}>
    simulation.vpi_object.anchor @check id 1 type 686 in 1 parent @top ordinal 0 hierarchy "top.check" debug "check"
    simulation.vpi_object.anchor @spec id 2 type 656 in 1 parent @check ordinal 0 hierarchy "" debug ""
    // expected-error @+1 {{invalid temporal bound operands}}
    simulation.vpi_expression.decl @always id 6 type 39 in 1 owned_by #simulation.vpi_ref<kind = symbol, symbol = @spec> selector 657 handle ordinal 0 <{op_type = 90 : i32, source_only, source_flags = 7 : i32}>
    simulation.vpi_relation.decl #simulation.vpi_ref<kind = symbol, symbol = @spec> selector 657 handle ordinal 0 to #simulation.vpi_ref<kind = symbol, symbol = @always>
    simulation.vpi_relation.decl #simulation.vpi_ref<kind = symbol, symbol = @always> selector 97 iterate ordinal 0 to #simulation.vpi_ref<kind = storage, id = 0 : i64> {simulation.vpi_expression_identifier = "a"}
  }
}

// -----

// IEEE 1800-2023 16.12: a weak eventually requires a range.
#bit = #simulation.vpi_type<kind = bit, isSigned = false, isFourState = false, range = [0, 0], children = [], childNames = []>
#int = #simulation.vpi_type<kind = int, isSigned = true, isFourState = false, range = [31, 0], children = [], childNames = []>
module {
  simulation.design @weak_eventually_without_range {
    simulation.scope.decl 0 hierarchy "$root"
    simulation.scope.decl 1 parent 0 hierarchy "top" vpi_kind 32
    simulation.storage.decl 0 in 1 : i1 design hierarchy "top.a" <{vpi_type = #bit}>
    simulation.vpi_object.anchor @top id 0 type 32 in 1 ordinal 0 hierarchy "top" debug "top" <{backing = #simulation.vpi_backing<kind = scope, id = 1 : i64>}>
    simulation.vpi_object.anchor @check id 1 type 686 in 1 parent @top ordinal 0 hierarchy "top.check" debug "check"
    simulation.vpi_object.anchor @spec id 2 type 656 in 1 parent @check ordinal 0 hierarchy "" debug ""
    // expected-error @+1 {{invalid temporal bound operands}}
    simulation.vpi_expression.decl @always id 6 type 39 in 1 owned_by #simulation.vpi_ref<kind = symbol, symbol = @spec> selector 657 handle ordinal 0 <{op_type = 91 : i32, source_only, source_flags = 3 : i32}>
    simulation.vpi_relation.decl #simulation.vpi_ref<kind = symbol, symbol = @spec> selector 657 handle ordinal 0 to #simulation.vpi_ref<kind = symbol, symbol = @always>
    simulation.vpi_relation.decl #simulation.vpi_ref<kind = symbol, symbol = @always> selector 97 iterate ordinal 0 to #simulation.vpi_ref<kind = storage, id = 0 : i64> {simulation.vpi_expression_identifier = "a"}
  }
}

// -----

// A range has both bounds.
#bit = #simulation.vpi_type<kind = bit, isSigned = false, isFourState = false, range = [0, 0], children = [], childNames = []>
#int = #simulation.vpi_type<kind = int, isSigned = true, isFourState = false, range = [31, 0], children = [], childNames = []>
module {
  simulation.design @always_one_bound {
    simulation.scope.decl 0 hierarchy "$root"
    simulation.scope.decl 1 parent 0 hierarchy "top" vpi_kind 32
    simulation.storage.decl 0 in 1 : i1 design hierarchy "top.a" <{vpi_type = #bit}>
    simulation.vpi_object.anchor @top id 0 type 32 in 1 ordinal 0 hierarchy "top" debug "top" <{backing = #simulation.vpi_backing<kind = scope, id = 1 : i64>}>
    simulation.vpi_object.anchor @check id 1 type 686 in 1 parent @top ordinal 0 hierarchy "top.check" debug "check"
    simulation.vpi_object.anchor @spec id 2 type 656 in 1 parent @check ordinal 0 hierarchy "" debug ""
    // expected-error @+1 {{source-only operator requires its exact ordered operands}}
    simulation.vpi_expression.decl @always id 6 type 39 in 1 owned_by #simulation.vpi_ref<kind = symbol, symbol = @spec> selector 657 handle ordinal 0 <{op_type = 90 : i32, source_only, source_flags = 3 : i32}>
    simulation.vpi_relation.decl #simulation.vpi_ref<kind = symbol, symbol = @spec> selector 657 handle ordinal 0 to #simulation.vpi_ref<kind = symbol, symbol = @always>
    simulation.vpi_relation.decl #simulation.vpi_ref<kind = symbol, symbol = @always> selector 97 iterate ordinal 0 to #simulation.vpi_ref<kind = storage, id = 0 : i64> {simulation.vpi_expression_identifier = "a"}
    simulation.vpi_expression.decl @lower id 8 type 7 in 1 owned_by #simulation.vpi_ref<kind = symbol, symbol = @always> selector 97 iterate ordinal 1 : i32 <{vpi_type = #int, immutable_value = #simulation.frozen_constant<value = [1 : i32, 0 : i32], isSigned = true> : i32}>
    simulation.vpi_relation.decl #simulation.vpi_ref<kind = symbol, symbol = @always> selector 97 iterate ordinal 1 to #simulation.vpi_ref<kind = symbol, symbol = @lower>
  }
}

// -----

// An always with a range.
#bit = #simulation.vpi_type<kind = bit, isSigned = false, isFourState = false, range = [0, 0], children = [], childNames = []>
#int = #simulation.vpi_type<kind = int, isSigned = true, isFourState = false, range = [31, 0], children = [], childNames = []>
module {
  simulation.design @always_range {
    simulation.scope.decl 0 hierarchy "$root"
    simulation.scope.decl 1 parent 0 hierarchy "top" vpi_kind 32
    simulation.storage.decl 0 in 1 : i1 design hierarchy "top.a" <{vpi_type = #bit}>
    simulation.vpi_object.anchor @top id 0 type 32 in 1 ordinal 0 hierarchy "top" debug "top" <{backing = #simulation.vpi_backing<kind = scope, id = 1 : i64>}>
    simulation.vpi_object.anchor @check id 1 type 686 in 1 parent @top ordinal 0 hierarchy "top.check" debug "check"
    simulation.vpi_object.anchor @spec id 2 type 656 in 1 parent @check ordinal 0 hierarchy "" debug ""
    simulation.vpi_expression.decl @always id 6 type 39 in 1 owned_by #simulation.vpi_ref<kind = symbol, symbol = @spec> selector 657 handle ordinal 0 <{op_type = 90 : i32, source_only, source_flags = 3 : i32}>
    simulation.vpi_relation.decl #simulation.vpi_ref<kind = symbol, symbol = @spec> selector 657 handle ordinal 0 to #simulation.vpi_ref<kind = symbol, symbol = @always>
    simulation.vpi_relation.decl #simulation.vpi_ref<kind = symbol, symbol = @always> selector 97 iterate ordinal 0 to #simulation.vpi_ref<kind = storage, id = 0 : i64> {simulation.vpi_expression_identifier = "a"}
    simulation.vpi_expression.decl @lower id 8 type 7 in 1 owned_by #simulation.vpi_ref<kind = symbol, symbol = @always> selector 97 iterate ordinal 1 : i32 <{vpi_type = #int, immutable_value = #simulation.frozen_constant<value = [1 : i32, 0 : i32], isSigned = true> : i32}>
    simulation.vpi_relation.decl #simulation.vpi_ref<kind = symbol, symbol = @always> selector 97 iterate ordinal 1 to #simulation.vpi_ref<kind = symbol, symbol = @lower>
    simulation.vpi_expression.decl @upper id 9 type 7 in 1 owned_by #simulation.vpi_ref<kind = symbol, symbol = @always> selector 97 iterate ordinal 2 : i32 <{vpi_type = #int, immutable_value = #simulation.frozen_constant<value = [2 : i32, 0 : i32], isSigned = true> : i32}>
    simulation.vpi_relation.decl #simulation.vpi_ref<kind = symbol, symbol = @always> selector 97 iterate ordinal 2 to #simulation.vpi_ref<kind = symbol, symbol = @upper>
  }
}
