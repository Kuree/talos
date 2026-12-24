// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2023 9.4.2.2
// always @* begin
//   automatic C l = c; y = l.f;
//   l = d; l = d; l = d; l = d; l = d; l = d; l = d; y += l.f;
// end
// The value list has eight entries. Only c.f and d.f need field watches.

// CHECK-LABEL: simulation.func private @unit_2(
// CHECK-SAME: %[[C:[a-z0-9]+]]: !simulation.ref<!simulation.class_handle<{{[^>]+}}>> {{[^%]+}}%[[D:[a-z0-9]+]]: !simulation.ref<!simulation.class_handle<
// CHECK: simulation.observer.reads_begin
// CHECK-NEXT: %[[CV:.+]] = simulation.ref.load %[[C]]
// CHECK-NEXT: %[[CF:.+]] = simulation.class.field_ref %[[CV]]
// CHECK-NEXT: %[[CW:.+]] = simulation.managed.watch field %[[CF]]
// CHECK-NEXT: simulation.observer.managed_read %{{.+}}, %[[CW]]
// CHECK-NEXT: %[[DV:.+]] = simulation.ref.load %[[D]]
// CHECK-NEXT: %[[DF:.+]] = simulation.class.field_ref %[[DV]]
// CHECK-NEXT: %[[DW:.+]] = simulation.managed.watch field %[[DF]]
// CHECK-NEXT: simulation.observer.managed_read %{{.+}}, %[[DW]]
// CHECK-NOT: simulation.observer.managed_read
// CHECK: simulation.suspend.observe

!logic = !talos.integral<1, false, true, 0 : 0, logic>
module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
      talos.sv.type.class_type @s3.C <{bitstream_width = 32 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "C", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "C", node_id = 3 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>, this_variable_path = "C::this", this_variable_symbol = @s1.$root::@s2::@s3.C::@s26.this}> {
        talos.sv.symbol.class_property @s4.f <{hierarchical_name = "C::f", name = "f", node_id = 4 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
        talos.sv.symbol.variable @s26.this <{hierarchical_name = "C::this", is_compiler_generated, is_const, name = "this", node_id = 90 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> {}
      }
    }
    talos.sv.symbol.instance @s17.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 25 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s18.top <{hierarchical_name = "top", name = "top", node_id = 26 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s19.c <{hierarchical_name = "top.c", lifetime = 1 : i32, name = "c", node_id = 27 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> {
          talos.sv.expression.new_class <{is_super_class = false, node_id = 28 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> {}
        }
        talos.sv.symbol.variable @s20.d <{hierarchical_name = "top.d", lifetime = 1 : i32, name = "d", node_id = 29 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> {
          talos.sv.expression.new_class <{is_super_class = false, node_id = 30 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> {}
        }
        talos.sv.symbol.variable @s21.y <{hierarchical_name = "top.y", lifetime = 1 : i32, name = "y", node_id = 31 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
        talos.sv.symbol.statement_block @s22 <{block_kind = 0 : i32, hierarchical_name = "top", node_id = 32 : i64}> {
          talos.sv.symbol.variable @s23.l <{hierarchical_name = "top.l", name = "l", node_id = 33 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> {
            talos.sv.expression.named_value <{node_id = 34 : i64, referenced_path = "top.c", referenced_symbol = @s1.$root::@s17.top::@s18.top::@s19.c, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> {}
          }
        }
        talos.sv.symbol.procedural_block @s24 <{hierarchical_name = "top", node_id = 35 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.timed <{node_id = 36 : i64}> {
            talos.sv.timing.implicit_event <{node_id = 37 : i64}> {}
            talos.sv.statement.block <{block_symbol = @s1.$root::@s17.top::@s18.top::@s22, node_id = 38 : i64}> {
              talos.sv.statement.list <{node_id = 39 : i64}> {
                talos.sv.statement.variable_declaration <{node_id = 40 : i64, referenced_path = "top.l", referenced_symbol = @s1.$root::@s17.top::@s18.top::@s22::@s23.l}> {}
                talos.sv.statement.expression_statement <{node_id = 41 : i64}> {
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 42 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                    talos.sv.expression.named_value <{node_id = 43 : i64, referenced_path = "top.y", referenced_symbol = @s1.$root::@s17.top::@s18.top::@s21.y, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                    talos.sv.expression.member_access <{node_id = 44 : i64, referenced_path = "C::f", referenced_symbol = @s1.$root::@s2::@s3.C::@s4.f, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true, member_name = "f"} {
                      talos.sv.expression.named_value <{node_id = 45 : i64, referenced_path = "top.l", referenced_symbol = @s1.$root::@s17.top::@s18.top::@s22::@s23.l, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> {}
                    }
                  }
                }
                talos.sv.statement.expression_statement <{node_id = 46 : i64}> {
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 47 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> {
                    talos.sv.expression.named_value <{node_id = 48 : i64, referenced_path = "top.l", referenced_symbol = @s1.$root::@s17.top::@s18.top::@s22::@s23.l, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> {}
                    talos.sv.expression.named_value <{node_id = 49 : i64, referenced_path = "top.d", referenced_symbol = @s1.$root::@s17.top::@s18.top::@s20.d, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> {}
                  }
                }
                talos.sv.statement.expression_statement <{node_id = 66 : i64}> {
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 67 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> {
                    talos.sv.expression.named_value <{node_id = 68 : i64, referenced_path = "top.l", referenced_symbol = @s1.$root::@s17.top::@s18.top::@s22::@s23.l, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> {}
                    talos.sv.expression.named_value <{node_id = 69 : i64, referenced_path = "top.d", referenced_symbol = @s1.$root::@s17.top::@s18.top::@s20.d, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> {}
                  }
                }
                talos.sv.statement.expression_statement <{node_id = 70 : i64}> {
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 71 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> {
                    talos.sv.expression.named_value <{node_id = 72 : i64, referenced_path = "top.l", referenced_symbol = @s1.$root::@s17.top::@s18.top::@s22::@s23.l, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> {}
                    talos.sv.expression.named_value <{node_id = 73 : i64, referenced_path = "top.d", referenced_symbol = @s1.$root::@s17.top::@s18.top::@s20.d, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> {}
                  }
                }
                talos.sv.statement.expression_statement <{node_id = 74 : i64}> {
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 75 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> {
                    talos.sv.expression.named_value <{node_id = 76 : i64, referenced_path = "top.l", referenced_symbol = @s1.$root::@s17.top::@s18.top::@s22::@s23.l, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> {}
                    talos.sv.expression.named_value <{node_id = 77 : i64, referenced_path = "top.d", referenced_symbol = @s1.$root::@s17.top::@s18.top::@s20.d, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> {}
                  }
                }
                talos.sv.statement.expression_statement <{node_id = 78 : i64}> {
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 79 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> {
                    talos.sv.expression.named_value <{node_id = 80 : i64, referenced_path = "top.l", referenced_symbol = @s1.$root::@s17.top::@s18.top::@s22::@s23.l, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> {}
                    talos.sv.expression.named_value <{node_id = 81 : i64, referenced_path = "top.d", referenced_symbol = @s1.$root::@s17.top::@s18.top::@s20.d, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> {}
                  }
                }
                talos.sv.statement.expression_statement <{node_id = 82 : i64}> {
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 83 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> {
                    talos.sv.expression.named_value <{node_id = 84 : i64, referenced_path = "top.l", referenced_symbol = @s1.$root::@s17.top::@s18.top::@s22::@s23.l, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> {}
                    talos.sv.expression.named_value <{node_id = 85 : i64, referenced_path = "top.d", referenced_symbol = @s1.$root::@s17.top::@s18.top::@s20.d, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> {}
                  }
                }
                talos.sv.statement.expression_statement <{node_id = 86 : i64}> {
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 87 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> {
                    talos.sv.expression.named_value <{node_id = 88 : i64, referenced_path = "top.l", referenced_symbol = @s1.$root::@s17.top::@s18.top::@s22::@s23.l, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> {}
                    talos.sv.expression.named_value <{node_id = 89 : i64, referenced_path = "top.d", referenced_symbol = @s1.$root::@s17.top::@s18.top::@s20.d, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> {}
                  }
                }
                talos.sv.statement.expression_statement <{node_id = 50 : i64}> {
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 51 : i64, operator_kind = 0 : i32, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                    talos.sv.expression.named_value <{node_id = 52 : i64, referenced_path = "top.y", referenced_symbol = @s1.$root::@s17.top::@s18.top::@s21.y, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                    talos.sv.expression.binary_op <{node_id = 53 : i64, operator_kind = 0 : i32, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                      talos.sv.expression.l_value_reference <{node_id = 54 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                      talos.sv.expression.member_access <{node_id = 55 : i64, referenced_path = "C::f", referenced_symbol = @s1.$root::@s2::@s3.C::@s4.f, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true, member_name = "f"} {
                        talos.sv.expression.named_value <{node_id = 56 : i64, referenced_path = "top.l", referenced_symbol = @s1.$root::@s17.top::@s18.top::@s22::@s23.l, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> {}
                      }
                    }
                  }
                }
              }
            }
          }
        }
      }
    }
  }
}
