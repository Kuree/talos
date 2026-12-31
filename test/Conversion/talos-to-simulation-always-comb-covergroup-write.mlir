// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// covergroup cg; coverpoint f(); endgroup
// always_comb begin y = g; c.sample(); end
//
// sample() evaluates f() (IEEE 1800-2023 19.5), which can write what the block
// reads. Such a write does not start the block again (9.2.2.2.1).

// CHECK: simulation.suspend.any {{.*}} {schedule.procedural_event_wait} :

!bit = !talos.integral<1, false, false, 0 : 0, bit>
!int = !talos.integral<32, true, false, 31 : 0, int>
module {
  talos.sv.symbol.root @r <{node_id = 1 : i64}> {
    talos.sv.symbol.instance @t <{node_id = 2 : i64}> {
      talos.sv.symbol.instance_body @top <{name = "top", node_id = 3 : i64}> {
        talos.sv.symbol.variable @g <{hierarchical_name = "top.g", lifetime = 1 : i32, node_id = 4 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.variable @y <{hierarchical_name = "top.y", lifetime = 1 : i32, node_id = 5 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.subroutine @f <{name = "f", node_id = 6 : i64, semantic_type = !talos.subroutine<() -> !bit, false>, subroutine_kind = 0 : i32}> {}
        talos.sv.type.covergroup_type @cg <{constructor_argument_count = 0 : i64, constructor_formals = [], coverage_event_kind = 0 : i32, has_coverage_event = false, node_id = 7 : i64, sample_formal_count = 0 : i64, sample_formals = [], semantic_type = !talos.covergroup_handle<@r::@top::@cg>}> {
          talos.sv.symbol.covergroup_body @b <{node_id = 8 : i64, option_count = 0 : i64}> {
            talos.sv.symbol.class_property @type_option <{is_compiler_generated, lifetime = 1 : i32, name = "type_option", node_id = 9 : i64, semantic_type = !talos.source_aggregate<"top.cg", false, false, false, false, false, false, 0, 132, 0, 0, [{name = "weight", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !int}, {name = "goal", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !int}, {name = "comment", ordinal = 2 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.string}, {name = "strobe", ordinal = 3 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !bit}, {name = "merge_instances", ordinal = 4 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !bit}, {name = "distribute_first", ordinal = 5 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !bit}, {name = "real_interval", ordinal = 6 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.real}]>}> {}
            talos.sv.symbol.coverpoint @b2 <{expression_roles = [0 : i32], has_iff = false, node_id = 10 : i64, option_count = 0 : i64, semantic_type = !talos.ranged_packed_array<0 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
              talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "f", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 11 : i64, referenced_symbol = @r::@t::@top::@f, semantic_type = !bit, subroutine_kind = 0 : i32}> {}
              talos.sv.symbol.class_property @type_option2 <{is_compiler_generated, lifetime = 1 : i32, name = "type_option", node_id = 12 : i64, semantic_type = !talos.source_aggregate<"top.cg", false, false, false, false, false, false, 0, 129, 0, 0, [{name = "weight", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !int}, {name = "goal", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !int}, {name = "comment", ordinal = 2 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.string}, {name = "real_interval", ordinal = 3 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.real}]>}> {}
            }
          }
        }
        talos.sv.symbol.variable @c <{hierarchical_name = "top.c", lifetime = 1 : i32, node_id = 13 : i64, semantic_type = !talos.covergroup_handle<@r::@top::@cg>}> {
          talos.sv.expression.new_covergroup <{argument_count = 0 : i64, node_id = 14 : i64, semantic_type = !talos.covergroup_handle<@r::@top::@cg>}> {}
        }
        talos.sv.symbol.procedural_block @p <{hierarchical_name = "top", node_id = 15 : i64, procedure_kind = 3 : i32}> {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 16 : i64, semantic_type = !bit}> {
            talos.sv.expression.named_value <{node_id = 17 : i64, referenced_path = "top.y", referenced_symbol = @r::@t::@top::@y, semantic_type = !bit}> {}
            talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "top.g", referenced_symbol = @r::@t::@top::@g, semantic_type = !bit}> {}
          }
          talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "sample", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = true, is_super_class = false, is_system_call = false, node_id = 19 : i64, semantic_type = !talos.void, subroutine_kind = 0 : i32}> {
            talos.sv.expression.named_value <{node_id = 20 : i64, referenced_path = "top.c", referenced_symbol = @r::@t::@top::@c, semantic_type = !talos.covergroup_handle<@r::@top::@cg>}> {}
          }
        }
      }
    }
  }
}
