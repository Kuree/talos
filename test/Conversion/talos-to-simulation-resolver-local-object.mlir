// RUN: talos-opt %s --split-input-file '--lower-talos-to-sim=opt-level=0' -verify-diagnostics

// IEEE 1800-2023 6.6.7: a resolution function may write handles obtained from
// local properties, local arrays, or local variables overwritten with `new`
// after holding an external handle.

!int = !talos.integral<32, true, false, 31 : 0, int>
!dyn = !talos.dynarray<!int>
!box = !talos.class_handle<@s1.$root::@s2::@s3.Box>
!arr = !talos.ranged_unpacked_array<0 : 1 x !box>

module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
      talos.sv.type.class_type @s3.Box <{
        bitstream_width = 32 : i64, declared_interfaces = [],
        generic_parameter_paths = [], generic_parameter_symbols = [],
        has_base_constructor_call = false, has_cycles = false,
        hierarchical_name = "Box", implemented_interfaces = [],
        is_abstract = false, is_final = false, is_interface = false,
        is_uninstantiated = false, name = "Box", node_id = 3 : i64,
        semantic_type = !box,
        this_variable_path = "Box::this",
        this_variable_symbol = @s1.$root::@s2::@s3.Box::@s6.this
      }> {
        talos.sv.symbol.class_property @s4.x <{hierarchical_name = "Box::x", name = "x", node_id = 4 : i64, semantic_type = !int}> {}
        talos.sv.symbol.class_property @s5.other <{hierarchical_name = "Box::other", name = "other", node_id = 5 : i64, semantic_type = !box}> {}
        talos.sv.symbol.variable @s6.this <{hierarchical_name = "Box::this", is_compiler_generated, is_const, name = "this", node_id = 6 : i64, semantic_type = !box}> {}
      }
    }
    talos.sv.symbol.instance @s7.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 7 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s8.top <{hierarchical_name = "top", name = "top", node_id = 8 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s9.g <{hierarchical_name = "top.g", lifetime = 1 : i32, name = "g", node_id = 9 : i64, semantic_type = !box}> {
          talos.sv.expression.new_class <{is_super_class = false, node_id = 10 : i64, semantic_type = !box}> {}
        }
        talos.sv.symbol.subroutine @s11.res <{hierarchical_name = "top.res", name = "res", node_id = 11 : i64, return_variable_path = "top.res.res", return_variable_symbol = @s1.$root::@s7.top::@s8.top::@s11.res::@s13.res, semantic_type = !talos.subroutine<(!dyn) -> !int, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 12 : i64}> {
            talos.sv.statement.variable_declaration <{node_id = 13 : i64, referenced_path = "top.res.a", referenced_symbol = @s1.$root::@s7.top::@s8.top::@s11.res::@s14.a}> {}
            talos.sv.statement.variable_declaration <{node_id = 14 : i64, referenced_path = "top.res.b", referenced_symbol = @s1.$root::@s7.top::@s8.top::@s11.res::@s15.b}> {}
            talos.sv.statement.variable_declaration <{node_id = 15 : i64, referenced_path = "top.res.v", referenced_symbol = @s1.$root::@s7.top::@s8.top::@s11.res::@s16.v}> {}
            // Overwrite `a` (initialized from `g`) with `b.other`, then write.
            talos.sv.statement.expression_statement <{node_id = 16 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 17 : i64, semantic_type = !box}> {
                talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "top.res.a", referenced_symbol = @s1.$root::@s7.top::@s8.top::@s11.res::@s14.a, semantic_type = !box}> {}
                talos.sv.expression.member_access <{node_id = 19 : i64, referenced_path = "Box::other", referenced_symbol = @s1.$root::@s2::@s3.Box::@s5.other, semantic_type = !box}> attributes {member_name = "other"} {
                  talos.sv.expression.named_value <{node_id = 20 : i64, referenced_path = "top.res.b", referenced_symbol = @s1.$root::@s7.top::@s8.top::@s11.res::@s15.b, semantic_type = !box}> {}
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 21 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 22 : i64, semantic_type = !int}> {
                talos.sv.expression.member_access <{node_id = 23 : i64, referenced_path = "Box::x", referenced_symbol = @s1.$root::@s2::@s3.Box::@s4.x, semantic_type = !int}> attributes {member_name = "x"} {
                  talos.sv.expression.named_value <{node_id = 24 : i64, referenced_path = "top.res.a", referenced_symbol = @s1.$root::@s7.top::@s8.top::@s11.res::@s14.a, semantic_type = !box}> {}
                }
                talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 25 : i64, semantic_type = !int}> {}
              }
            }
            // Overwrite `a` with `v[0]` from local array `v`, then write.
            talos.sv.statement.expression_statement <{node_id = 26 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 27 : i64, semantic_type = !box}> {
                talos.sv.expression.named_value <{node_id = 28 : i64, referenced_path = "top.res.a", referenced_symbol = @s1.$root::@s7.top::@s8.top::@s11.res::@s14.a, semantic_type = !box}> {}
                talos.sv.expression.element_select <{node_id = 29 : i64, semantic_type = !box}> {
                  talos.sv.expression.named_value <{node_id = 30 : i64, referenced_path = "top.res.v", referenced_symbol = @s1.$root::@s7.top::@s8.top::@s11.res::@s16.v, semantic_type = !arr}> {}
                  talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 31 : i64, semantic_type = !int}> {}
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 32 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 33 : i64, semantic_type = !int}> {
                talos.sv.expression.member_access <{node_id = 34 : i64, referenced_path = "Box::x", referenced_symbol = @s1.$root::@s2::@s3.Box::@s4.x, semantic_type = !int}> attributes {member_name = "x"} {
                  talos.sv.expression.named_value <{node_id = 35 : i64, referenced_path = "top.res.a", referenced_symbol = @s1.$root::@s7.top::@s8.top::@s11.res::@s14.a, semantic_type = !box}> {}
                }
                talos.sv.expression.integer_literal <{constant_value = "2", is_declared_unsized = true, node_id = 36 : i64, semantic_type = !int}> {}
              }
            }
            talos.sv.statement.return <{node_id = 37 : i64}> {
              talos.sv.expression.member_access <{node_id = 38 : i64, referenced_path = "Box::x", referenced_symbol = @s1.$root::@s2::@s3.Box::@s4.x, semantic_type = !int}> attributes {member_name = "x"} {
                talos.sv.expression.named_value <{node_id = 39 : i64, referenced_path = "top.g", referenced_symbol = @s1.$root::@s7.top::@s8.top::@s9.g, semantic_type = !box}> {}
              }
            }
          }
          talos.sv.symbol.formal_argument @s12.d <{direction = 0 : i32, hierarchical_name = "top.res.d", name = "d", node_id = 40 : i64, semantic_type = !dyn}> {}
          talos.sv.symbol.variable @s13.res <{hierarchical_name = "top.res.res", is_compiler_generated, name = "res", node_id = 41 : i64, semantic_type = !int}> {}
          talos.sv.symbol.variable @s14.a <{hierarchical_name = "top.res.a", name = "a", node_id = 42 : i64, semantic_type = !box}> {
            talos.sv.expression.named_value <{node_id = 43 : i64, referenced_path = "top.g", referenced_symbol = @s1.$root::@s7.top::@s8.top::@s9.g, semantic_type = !box}> {}
          }
          talos.sv.symbol.variable @s15.b <{hierarchical_name = "top.res.b", name = "b", node_id = 44 : i64, semantic_type = !box}> {
            talos.sv.expression.new_class <{is_super_class = false, node_id = 45 : i64, semantic_type = !box}> {}
          }
          talos.sv.symbol.variable @s16.v <{hierarchical_name = "top.res.v", name = "v", node_id = 46 : i64, semantic_type = !arr}> {}
        }
        talos.sv.type.net_type @s17.N <{data_type = !int, hierarchical_name = "top.N", is_builtin = false, name = "N", net_kind = 14 : i32, node_id = 47 : i64, resolution_function_path = "top.res", resolution_function_symbol = @s1.$root::@s7.top::@s8.top::@s11.res, semantic_type = !int}> {}
        talos.sv.symbol.net @s18.n <{hierarchical_name = "top.n", is_implicit = false, name = "n", net_kind = 14 : i32, nettype_path = "top.N", nettype_symbol = @s1.$root::@s7.top::@s8.top::@s17.N, node_id = 48 : i64, resolution_function_path = "top.res", resolution_function_symbol = @s1.$root::@s7.top::@s8.top::@s11.res, semantic_type = !int}> {}
      }
    }
  }
}

// -----

// Writing through a property of an external object is still refused.

!int = !talos.integral<32, true, false, 31 : 0, int>
!dyn = !talos.dynarray<!int>
!box = !talos.class_handle<@s1.$root::@s2::@s3.Box>

module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
      talos.sv.type.class_type @s3.Box <{
        bitstream_width = 32 : i64, declared_interfaces = [],
        generic_parameter_paths = [], generic_parameter_symbols = [],
        has_base_constructor_call = false, has_cycles = false,
        hierarchical_name = "Box", implemented_interfaces = [],
        is_abstract = false, is_final = false, is_interface = false,
        is_uninstantiated = false, name = "Box", node_id = 3 : i64,
        semantic_type = !box,
        this_variable_path = "Box::this",
        this_variable_symbol = @s1.$root::@s2::@s3.Box::@s6.this
      }> {
        talos.sv.symbol.class_property @s4.x <{hierarchical_name = "Box::x", name = "x", node_id = 4 : i64, semantic_type = !int}> {}
        talos.sv.symbol.class_property @s5.other <{hierarchical_name = "Box::other", name = "other", node_id = 5 : i64, semantic_type = !box}> {}
        talos.sv.symbol.variable @s6.this <{hierarchical_name = "Box::this", is_compiler_generated, is_const, name = "this", node_id = 6 : i64, semantic_type = !box}> {}
      }
    }
    talos.sv.symbol.instance @s7.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 7 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s8.top <{hierarchical_name = "top", name = "top", node_id = 8 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s9.g <{hierarchical_name = "top.g", lifetime = 1 : i32, name = "g", node_id = 9 : i64, semantic_type = !box}> {
          talos.sv.expression.new_class <{is_super_class = false, node_id = 10 : i64, semantic_type = !box}> {}
        }
        // expected-error@+1 {{net resolution function 'top.res_ext' changes an external object}}
        talos.sv.symbol.subroutine @s11.res_ext <{hierarchical_name = "top.res_ext", name = "res_ext", node_id = 11 : i64, return_variable_path = "top.res_ext.res_ext", return_variable_symbol = @s1.$root::@s7.top::@s8.top::@s11.res_ext::@s13.res_ext, semantic_type = !talos.subroutine<(!dyn) -> !int, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 12 : i64}> {
            talos.sv.statement.expression_statement <{node_id = 13 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 14 : i64, semantic_type = !int}> {
                talos.sv.expression.member_access <{node_id = 15 : i64, referenced_path = "Box::x", referenced_symbol = @s1.$root::@s2::@s3.Box::@s4.x, semantic_type = !int}> attributes {member_name = "x"} {
                  talos.sv.expression.member_access <{node_id = 16 : i64, referenced_path = "Box::other", referenced_symbol = @s1.$root::@s2::@s3.Box::@s5.other, semantic_type = !box}> attributes {member_name = "other"} {
                    talos.sv.expression.named_value <{node_id = 17 : i64, referenced_path = "top.g", referenced_symbol = @s1.$root::@s7.top::@s8.top::@s9.g, semantic_type = !box}> {}
                  }
                }
                talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 18 : i64, semantic_type = !int}> {}
              }
            }
            talos.sv.statement.return <{node_id = 19 : i64}> {
              talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 20 : i64, semantic_type = !int}> {}
            }
          }
          talos.sv.symbol.formal_argument @s12.d <{direction = 0 : i32, hierarchical_name = "top.res_ext.d", name = "d", node_id = 21 : i64, semantic_type = !dyn}> {}
          talos.sv.symbol.variable @s13.res_ext <{hierarchical_name = "top.res_ext.res_ext", is_compiler_generated, name = "res_ext", node_id = 22 : i64, semantic_type = !int}> {}
        }
        talos.sv.type.net_type @s17.N <{data_type = !int, hierarchical_name = "top.N", is_builtin = false, name = "N", net_kind = 14 : i32, node_id = 23 : i64, resolution_function_path = "top.res_ext", resolution_function_symbol = @s1.$root::@s7.top::@s8.top::@s11.res_ext, semantic_type = !int}> {}
        talos.sv.symbol.net @s18.n <{hierarchical_name = "top.n", is_implicit = false, name = "n", net_kind = 14 : i32, nettype_path = "top.N", nettype_symbol = @s1.$root::@s7.top::@s8.top::@s17.N, node_id = 24 : i64, resolution_function_path = "top.res_ext", resolution_function_symbol = @s1.$root::@s7.top::@s8.top::@s11.res_ext, semantic_type = !int}> {}
      }
    }
  }
}
