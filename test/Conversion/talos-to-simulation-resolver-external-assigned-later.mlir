// RUN: talos-opt %s --split-input-file '--lower-talos-to-sim=opt-level=0' -verify-diagnostics

// IEEE 1800-2023 6.6.7: a module variable initialized later in a procedure is
// still external storage, so writing through it in a resolution function fails.

!int = !talos.integral<32, true, false, 31 : 0, int>
!dyn = !talos.dynarray<!int>
!box = !talos.class_handle<@r::@cu::@B>

talos.sv.symbol.definition @dt <{definition_kind = 0 : i32, hierarchical_name = "t", name = "t", node_id = 0 : i64}> {}
talos.sv.symbol.root @r <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
  talos.sv.symbol.compilation_unit @cu <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    talos.sv.type.class_type @B <{bitstream_width = 32 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "B", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "B", node_id = 3 : i64, semantic_type = !box, this_variable_symbol = @r::@cu::@B::@th}> {
      talos.sv.symbol.class_property @x <{hierarchical_name = "B::x", name = "x", node_id = 4 : i64, semantic_type = !int}> {}
      talos.sv.symbol.variable @th <{hierarchical_name = "B::this", is_compiler_generated, is_const, name = "this", node_id = 5 : i64, semantic_type = !box}> {}
    }
  }
  talos.sv.symbol.instance @t <{hierarchical_name = "t", name = "t", node_id = 6 : i64, referenced_path = "t", referenced_symbol = @dt}> {
    talos.sv.symbol.instance_body @b <{hierarchical_name = "t", name = "t", node_id = 7 : i64}> {
      talos.sv.symbol.variable @g <{hierarchical_name = "t.g", lifetime = 1 : i32, name = "g", node_id = 8 : i64, semantic_type = !box}> {}
      // expected-error@+1 {{net resolution function 't.res' changes an external object}}
      talos.sv.symbol.subroutine @res <{hierarchical_name = "t.res", name = "res", node_id = 9 : i64, return_variable_symbol = @r::@t::@b::@res::@rr, semantic_type = !talos.subroutine<(!dyn) -> !int, false>, subroutine_kind = 0 : i32}> {
        talos.sv.statement.list <{node_id = 10 : i64}> {
          talos.sv.statement.variable_declaration <{node_id = 11 : i64, referenced_path = "t.res.a", referenced_symbol = @r::@t::@b::@res::@a}> {}
          talos.sv.statement.expression_statement <{node_id = 12 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 13 : i64, semantic_type = !int}> {
              talos.sv.expression.member_access <{node_id = 14 : i64, referenced_path = "B::x", referenced_symbol = @r::@cu::@B::@x, semantic_type = !int}> attributes {member_name = "x"} {
                talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "t.res.a", referenced_symbol = @r::@t::@b::@res::@a, semantic_type = !box}> {}
              }
              talos.sv.expression.integer_literal <{constant_value = "1", node_id = 16 : i64, semantic_type = !int}> {}
            }
          }
          talos.sv.statement.return <{node_id = 17 : i64}> {
            talos.sv.expression.integer_literal <{constant_value = "0", node_id = 18 : i64, semantic_type = !int}> {}
          }
        }
        talos.sv.symbol.formal_argument @d <{direction = 0 : i32, hierarchical_name = "t.res.d", name = "d", node_id = 19 : i64, semantic_type = !dyn}> {}
        talos.sv.symbol.variable @rr <{hierarchical_name = "t.res.res", is_compiler_generated, name = "res", node_id = 20 : i64, semantic_type = !int}> {}
        talos.sv.symbol.variable @a <{hierarchical_name = "t.res.a", name = "a", node_id = 21 : i64, semantic_type = !box}> {
          talos.sv.expression.named_value <{node_id = 22 : i64, referenced_path = "t.g", referenced_symbol = @r::@t::@b::@g, semantic_type = !box}> {}
        }
      }
      talos.sv.symbol.procedural_block @pb <{hierarchical_name = "t", node_id = 23 : i64, procedure_kind = 0 : i32}> {
        talos.sv.statement.expression_statement <{node_id = 24 : i64}> {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 25 : i64, semantic_type = !box}> {
            talos.sv.expression.named_value <{node_id = 26 : i64, referenced_path = "t.g", referenced_symbol = @r::@t::@b::@g, semantic_type = !box}> {}
            talos.sv.expression.new_class <{is_super_class = false, node_id = 27 : i64, semantic_type = !box}> {}
          }
        }
      }
      talos.sv.type.net_type @N <{data_type = !int, hierarchical_name = "t.N", is_builtin = false, name = "N", net_kind = 14 : i32, node_id = 28 : i64, resolution_function_path = "t.res", resolution_function_symbol = @r::@t::@b::@res, semantic_type = !int}> {}
      talos.sv.symbol.net @n <{hierarchical_name = "t.n", is_implicit = false, name = "n", net_kind = 14 : i32, nettype_path = "t.N", nettype_symbol = @r::@t::@b::@N, node_id = 29 : i64, resolution_function_path = "t.res", resolution_function_symbol = @r::@t::@b::@res, semantic_type = !int}> {}
    }
  }
}

// -----

// A static local variable assigned `new` from a procedure is still external.

!int = !talos.integral<32, true, false, 31 : 0, int>
!dyn = !talos.dynarray<!int>
!box = !talos.class_handle<@r::@cu::@B>

talos.sv.symbol.definition @dt <{definition_kind = 0 : i32, hierarchical_name = "t", name = "t", node_id = 0 : i64}> {}
talos.sv.symbol.root @r <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
  talos.sv.symbol.compilation_unit @cu <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    talos.sv.type.class_type @B <{bitstream_width = 32 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "B", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "B", node_id = 3 : i64, semantic_type = !box, this_variable_symbol = @r::@cu::@B::@th}> {
      talos.sv.symbol.class_property @x <{hierarchical_name = "B::x", name = "x", node_id = 4 : i64, semantic_type = !int}> {}
      talos.sv.symbol.variable @th <{hierarchical_name = "B::this", is_compiler_generated, is_const, name = "this", node_id = 5 : i64, semantic_type = !box}> {}
    }
  }
  talos.sv.symbol.instance @t <{hierarchical_name = "t", name = "t", node_id = 6 : i64, referenced_path = "t", referenced_symbol = @dt}> {
    talos.sv.symbol.instance_body @b <{hierarchical_name = "t", name = "t", node_id = 7 : i64}> {
      talos.sv.symbol.subroutine @get <{hierarchical_name = "t.get", name = "get", node_id = 8 : i64, return_variable_path = "t.get.get", return_variable_symbol = @r::@t::@b::@get::@gr, semantic_type = !talos.subroutine<() -> !box, false>, subroutine_kind = 0 : i32}> {
        talos.sv.statement.list <{node_id = 9 : i64}> {
          talos.sv.statement.variable_declaration <{node_id = 10 : i64, referenced_path = "t.get.s", referenced_symbol = @r::@t::@b::@get::@s}> {}
          talos.sv.statement.return <{node_id = 11 : i64}> {
            talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "t.get.s", referenced_symbol = @r::@t::@b::@get::@s, semantic_type = !box}> {}
          }
        }
        talos.sv.symbol.variable @gr <{hierarchical_name = "t.get.get", is_compiler_generated, name = "get", node_id = 13 : i64, semantic_type = !box}> {}
        talos.sv.symbol.variable @s <{hierarchical_name = "t.get.s", lifetime = 1 : i32, name = "s", node_id = 14 : i64, semantic_type = !box}> {}
      }
      talos.sv.symbol.procedural_block @pb <{hierarchical_name = "t", node_id = 15 : i64, procedure_kind = 0 : i32}> {
        talos.sv.statement.expression_statement <{node_id = 16 : i64}> {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 17 : i64, semantic_type = !box}> {
            talos.sv.expression.hierarchical_value <{node_id = 18 : i64, referenced_path = "t.get.s", referenced_symbol = @r::@t::@b::@get::@s, semantic_type = !box}> {}
            talos.sv.expression.new_class <{is_super_class = false, node_id = 19 : i64, semantic_type = !box}> {}
          }
        }
      }
      // expected-error@+1 {{net resolution function 't.res_static' changes an external object}}
      talos.sv.symbol.subroutine @res_static <{hierarchical_name = "t.res_static", name = "res_static", node_id = 20 : i64, return_variable_path = "t.res_static.res_static", return_variable_symbol = @r::@t::@b::@res_static::@rr, semantic_type = !talos.subroutine<(!dyn) -> !int, false>, subroutine_kind = 0 : i32}> {
        talos.sv.statement.list <{node_id = 21 : i64}> {
          talos.sv.statement.expression_statement <{node_id = 22 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 23 : i64, semantic_type = !int}> {
              talos.sv.expression.member_access <{node_id = 24 : i64, referenced_path = "B::x", referenced_symbol = @r::@cu::@B::@x, semantic_type = !int}> attributes {member_name = "x"} {
                talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "get", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 25 : i64, referenced_path = "t.get", referenced_symbol = @r::@t::@b::@get, semantic_type = !box, subroutine_kind = 0 : i32}> {}
              }
              talos.sv.expression.integer_literal <{constant_value = "1", node_id = 26 : i64, semantic_type = !int}> {}
            }
          }
          talos.sv.statement.return <{node_id = 27 : i64}> {
            talos.sv.expression.integer_literal <{constant_value = "0", node_id = 28 : i64, semantic_type = !int}> {}
          }
        }
        talos.sv.symbol.formal_argument @d <{direction = 0 : i32, hierarchical_name = "t.res_static.d", name = "d", node_id = 29 : i64, semantic_type = !dyn}> {}
        talos.sv.symbol.variable @rr <{hierarchical_name = "t.res_static.res_static", is_compiler_generated, name = "res_static", node_id = 30 : i64, semantic_type = !int}> {}
      }
      talos.sv.type.net_type @N <{data_type = !int, hierarchical_name = "t.N", is_builtin = false, name = "N", net_kind = 14 : i32, node_id = 31 : i64, resolution_function_path = "t.res_static", resolution_function_symbol = @r::@t::@b::@res_static, semantic_type = !int}> {}
      talos.sv.symbol.net @n <{hierarchical_name = "t.n", is_implicit = false, name = "n", net_kind = 14 : i32, nettype_path = "t.N", nettype_symbol = @r::@t::@b::@N, node_id = 32 : i64, resolution_function_path = "t.res_static", resolution_function_symbol = @r::@t::@b::@res_static, semantic_type = !int}> {}
    }
  }
}
