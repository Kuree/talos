// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' -verify-diagnostics

// IEEE 1800-2023 7.3.2: an untagged unpacked union shares storage across its
// members and cannot hold a watched dynamic container.

!int = !talos.integral<32, true, false, 31 : 0, int>
!q = !talos.queue<!int, 0>
!u_untagged = !talos.source_aggregate<"$unit", false, true, false, false, false, false, 0, 32, 32, 0, [
  {name = "M", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !int},
  {name = "Q", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !q}]>

module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
      talos.sv.type.class_type @s3.C <{
        bitstream_width = 0 : i64, declared_interfaces = [],
        generic_parameter_paths = [], generic_parameter_symbols = [],
        has_base_constructor_call = false, has_cycles = false,
        hierarchical_name = "C", implemented_interfaces = [],
        is_abstract = false, is_final = false, is_interface = false,
        is_uninstantiated = false, name = "C", node_id = 3 : i64,
        semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>,
        this_variable_path = "C::this",
        this_variable_symbol = @s1.$root::@s2::@s3.C::@s5.this
      }> {
        talos.sv.symbol.class_property @s4.u <{hierarchical_name = "C::u", name = "u", node_id = 4 : i64, semantic_type = !u_untagged}> {}
        talos.sv.symbol.variable @s5.this <{hierarchical_name = "C::this", is_compiler_generated, is_const, name = "this", node_id = 5 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> {}
      }
    }
    talos.sv.symbol.instance @s6.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 6 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s7.top <{hierarchical_name = "top", name = "top", node_id = 7 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s8.c <{hierarchical_name = "top.c", lifetime = 1 : i32, name = "c", node_id = 8 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> {}
        talos.sv.symbol.variable @s9.flag <{hierarchical_name = "top.flag", lifetime = 1 : i32, name = "flag", node_id = 9 : i64, semantic_type = !int}> {}
        talos.sv.symbol.subroutine @s10.f <{hierarchical_name = "top.f", name = "f", node_id = 10 : i64, return_variable_path = "top.f.f", return_variable_symbol = @s1.$root::@s6.top::@s7.top::@s10.f::@s12.f, semantic_type = !talos.subroutine<(!u_untagged) -> !int, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.return <{node_id = 11 : i64}> {
            talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "top.flag", referenced_symbol = @s1.$root::@s6.top::@s7.top::@s9.flag, semantic_type = !int}> attributes {is_signed = true} {}
          }
          talos.sv.symbol.formal_argument @s11.x <{direction = 0 : i32, hierarchical_name = "top.f.x", name = "x", node_id = 13 : i64, semantic_type = !u_untagged}> {}
          talos.sv.symbol.variable @s12.f <{hierarchical_name = "top.f.f", is_compiler_generated, name = "f", node_id = 14 : i64, semantic_type = !int}> {}
        }
        talos.sv.symbol.procedural_block @s13 <{hierarchical_name = "top", node_id = 15 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.wait <{node_id = 16 : i64}> {
            talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "f", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 17 : i64, referenced_path = "top.f", referenced_symbol = @s1.$root::@s6.top::@s7.top::@s10.f, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
              // expected-error@+1 {{an expression watched for changes reads a dynamic array held in a union; it cannot be watched}}
              talos.sv.expression.member_access <{node_id = 18 : i64, referenced_path = "C::u", referenced_symbol = @s1.$root::@s2::@s3.C::@s4.u, semantic_type = !u_untagged}> attributes {field_ordinal = 0 : i64, is_signed = false, member_name = "u", packed_offset = 0 : i64} {
                talos.sv.expression.named_value <{node_id = 19 : i64, referenced_path = "top.c", referenced_symbol = @s1.$root::@s6.top::@s7.top::@s8.c, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> attributes {is_signed = false} {}
              }
            }
            talos.sv.statement.empty <{node_id = 20 : i64}> {}
          }
        }
      }
    }
  }
}
