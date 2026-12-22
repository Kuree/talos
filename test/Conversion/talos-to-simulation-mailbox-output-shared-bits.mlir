// RUN: talos-opt %s --lower-talos-to-sim | FileCheck %s

// The output of a blocking mailbox get is a 2-state member of an untagged union
// that also has a 4-state member. After the wait, the store clears the X and Z
// bits that the 4-state member left in the shared storage (IEEE 1800-2023
// 6.11.2, 7.3, 15.4.5), for a typed and an untyped mailbox.

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK: simulation.mailbox.try_get
// CHECK: simulation.suspend.mailbox
// CHECK: [[BITS:%.*]] = simulation.ref.extract {{%.*}} from 0 : !simulation.ref<!simulation.packed_array<7 : 0 x i1>> -> !simulation.ref<!simulation.packed_array<7 : 0 x !simulation.logic<1>>>
// CHECK: simulation.ref.store {{%.*}} to [[BITS]]
// CHECK-LABEL: simulation.func private @unit_1(
// CHECK: simulation.suspend.mailbox
// CHECK: simulation.mailbox.try_get
// CHECK: [[BOXED:%.*]] = simulation.ref.extract {{%.*}} from 0 : !simulation.ref<!simulation.packed_array<7 : 0 x i1>> -> !simulation.ref<!simulation.packed_array<7 : 0 x !simulation.logic<1>>>
// CHECK: simulation.ref.store {{%.*}} to [[BOXED]]

!bits = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>
!logic = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>
!shared = !talos.source_aggregate<"top", false, true, false, false, false, false, 0, 8, 8, 0, [{name = "w", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !logic}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !bits}]>

module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.variable @s5.u <{hierarchical_name = "top.u", lifetime = 1 : i32, name = "u", node_id = 5 : i64, semantic_type = !shared}> {
        }
        talos.sv.symbol.variable @s6.strict <{hierarchical_name = "top.strict", lifetime = 1 : i32, name = "strict", node_id = 6 : i64, semantic_type = !talos.class_handle<@s8.std::@s7.mailbox>}> {
        }
        talos.sv.symbol.variable @s9.any <{hierarchical_name = "top.any", lifetime = 1 : i32, name = "any", node_id = 7 : i64, semantic_type = !talos.class_handle<@s8.std::@s10.mailbox>}> {
        }
        talos.sv.symbol.procedural_block @s11 <{hierarchical_name = "top", node_id = 8 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 9 : i64}> {
            talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "get", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = true, is_super_class = false, is_system_call = false, node_id = 10 : i64, referenced_path = "std::mailbox#(bit[7:0])::get", referenced_symbol = @s8.std::@s40.mailbox::@s7.mailbox::@s49.get, semantic_type = !talos.void, subroutine_kind = 1 : i32}> attributes {is_signed = false} {
              talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "top.strict", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.strict, semantic_type = !talos.class_handle<@s8.std::@s7.mailbox>}> attributes {is_signed = false} {
              }
              talos.sv.expression.member_access <{node_id = 12 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s76::@s78.b, semantic_type = !bits}> attributes {field_ordinal = 1 : i64, is_signed = false, member_name = "b", packed_offset = 0 : i64} {
                talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "top.u", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.u, semantic_type = !shared}> attributes {is_signed = false} {
                }
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s12 <{hierarchical_name = "top", node_id = 14 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 15 : i64}> {
            talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "get", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = true, is_super_class = false, is_system_call = false, node_id = 16 : i64, referenced_path = "std::mailbox#(untyped)::get", referenced_symbol = @s8.std::@s40.mailbox::@s10.mailbox::@s65.get, semantic_type = !talos.void, subroutine_kind = 1 : i32}> attributes {is_signed = false} {
              talos.sv.expression.named_value <{node_id = 17 : i64, referenced_path = "top.any", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.any, semantic_type = !talos.class_handle<@s8.std::@s10.mailbox>}> attributes {is_signed = false} {
              }
              talos.sv.expression.member_access <{node_id = 18 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s76::@s78.b, semantic_type = !bits}> attributes {field_ordinal = 1 : i64, is_signed = false, member_name = "b", packed_offset = 0 : i64} {
                talos.sv.expression.named_value <{node_id = 19 : i64, referenced_path = "top.u", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.u, semantic_type = !shared}> attributes {is_signed = false} {
                }
              }
            }
          }
        }
        talos.sv.type.unpacked_union_type @s76 <{hierarchical_name = "top", node_id = 122 : i64, semantic_type = !shared}> {
          talos.sv.symbol.field @s77.w <{bit_offset = 0 : i64, field_index = 0 : i64, hierarchical_name = "top.w", name = "w", node_id = 123 : i64, semantic_type = !logic}> {
          }
          talos.sv.symbol.field @s78.b <{bit_offset = 0 : i64, field_index = 1 : i64, hierarchical_name = "top.b", name = "b", node_id = 124 : i64, semantic_type = !bits}> {
          }
        }
      }
    }
  }
  talos.sv.symbol.package @s8.std <{hierarchical_name = "std", name = "std", node_id = 20 : i64}> {
    talos.sv.symbol.generic_class_def @s40.mailbox <{hierarchical_name = "std::mailbox", is_interface = false, name = "mailbox", node_id = 65 : i64, specialization_count = 2 : i64}> {
      talos.sv.type.class_type @s7.mailbox <{bitstream_width = 0 : i64, declared_interfaces = [], generic_class_path = "std::mailbox", generic_class_symbol = @s8.std::@s40.mailbox, generic_parameter_paths = ["std::mailbox#(bit[7:0])::T"], generic_parameter_symbols = [@s8.std::@s7.mailbox::@s41.T], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "std::mailbox#(bit[7:0])", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "mailbox", node_id = 66 : i64, semantic_type = !talos.class_handle<@s8.std::@s7.mailbox>}> {
        talos.sv.symbol.type_parameter @s41.T <{hierarchical_name = "std::mailbox#(bit[7:0])::T", name = "T", node_id = 67 : i64, semantic_type = !bits}> {
        }
        talos.sv.symbol.subroutine @s49.get <{hierarchical_name = "std::mailbox#(bit[7:0])::get", is_builtin, name = "get", node_id = 80 : i64, semantic_type = !talos.subroutine<(!bits) -> (), true>, subroutine_kind = 1 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 81 : i64}> {
          }
          talos.sv.symbol.formal_argument @s50.message <{direction = 3 : i32, hierarchical_name = "std::mailbox#(bit[7:0])::get.message", name = "message", node_id = 82 : i64, semantic_type = !bits}> {
          }
        }
      }
      talos.sv.type.class_type @s10.mailbox <{bitstream_width = 0 : i64, declared_interfaces = [], generic_class_path = "std::mailbox", generic_class_symbol = @s8.std::@s40.mailbox, generic_parameter_paths = ["std::mailbox#(untyped)::T"], generic_parameter_symbols = [@s8.std::@s10.mailbox::@s57.T], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "std::mailbox#(untyped)", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "mailbox", node_id = 92 : i64, semantic_type = !talos.class_handle<@s8.std::@s10.mailbox>}> {
        talos.sv.symbol.type_parameter @s57.T <{hierarchical_name = "std::mailbox#(untyped)::T", name = "T", node_id = 93 : i64, semantic_type = !talos.untyped}> {
        }
        talos.sv.symbol.subroutine @s65.get <{hierarchical_name = "std::mailbox#(untyped)::get", is_builtin, name = "get", node_id = 106 : i64, semantic_type = !talos.subroutine<(!talos.untyped) -> (), true>, subroutine_kind = 1 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 107 : i64}> {
          }
          talos.sv.symbol.formal_argument @s66.message <{direction = 3 : i32, hierarchical_name = "std::mailbox#(untyped)::get.message", name = "message", node_id = 108 : i64, semantic_type = !talos.untyped}> {
          }
        }
      }
    }
  }
}

