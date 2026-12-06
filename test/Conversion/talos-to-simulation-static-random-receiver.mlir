// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' -verify-diagnostics

// Static class methods have no this handle (lrm-2023.txt:11661–11681).
!object = !talos.class_handle<@root::@unit::@C>
!bit = !talos.integral<1, false, false, 0 : 0, bit>

module {
  talos.sv.symbol.definition @def <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @unit <{hierarchical_name = "$unit", node_id = 2 : i64}> {
      talos.sv.type.class_type @C <{
        bitstream_width = 1 : i64, declared_interfaces = [],
        generic_parameter_paths = [], generic_parameter_symbols = [],
        has_base_constructor_call = false, has_cycles = false, hierarchical_name = "C",
        implemented_interfaces = [], is_abstract = false, is_final = false,
        is_interface = false, is_uninstantiated = false, name = "C", node_id = 3 : i64,
        semantic_type = !object
      }> {
        talos.sv.symbol.subroutine @rand_mode <{hierarchical_name = "C::rand_mode", is_builtin, name = "rand_mode", node_id = 4 : i64, semantic_type = !talos.subroutine<(!bit) -> !talos.void, false>, subroutine_kind = 0 : i32}> {}
        talos.sv.symbol.subroutine @disable <{
          hierarchical_name = "C::disable", is_static, name = "disable",
          node_id = 5 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32
        }> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 6 : i64}> {
            // expected-error @+1 {{rand_mode() has no implicit this in a static class method}}
            talos.sv.expression.call <{
              argument_count = 1 : i64, callee_name = "rand_mode", constraint_restrictions = [],
              defaulted_arguments = array<i64: 0>, has_inline_constraints = false,
              has_iterator_expression = false, has_output_arguments = false, has_this_class = false,
              is_super_class = false, is_system_call = false, node_id = 7 : i64,
              referenced_path = "C::rand_mode", referenced_symbol = @root::@unit::@C::@rand_mode,
              semantic_type = !talos.void, subroutine_kind = 0 : i32
            }> {
              talos.sv.expression.integer_literal <{constant_value = "1'b0", node_id = 8 : i64, semantic_type = !bit}> {}
            }
          }
        }
      }
    }
    talos.sv.symbol.instance @top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 9 : i64, referenced_path = "top", referenced_symbol = @def}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 10 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    }
  }
}
