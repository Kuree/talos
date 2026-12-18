// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2023 6.16: a character of a string can be written by indexing
// it. A string member of a tagged union in a class-property array is written
// in place through a path to the array element: the member must be active
// (11.9), and the string with the new character is stored back to it, instead
// of the write being refused.
//
// typedef union tagged { int k; string str; } su_t;
// class C; su_t cs[2]; endclass
// module top;
//   C c;
//   initial c.cs[1].str[0] = "z";
// endmodule
// (The class's built-in methods are omitted.)

!t5 = !talos.class_handle<@s1.$root::@s2::@s4.C>
!t4 = !talos.integral<8, true, false, 7 : 0, byte>
!t3 = !talos.integral<32, true, false, 31 : 0, int>
!t2 = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>
!t1 = !talos.source_aggregate<"$unit", false, true, true, false, false, false, 0, 32, 32, 0, [{name = "k", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !t3}, {name = "str", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.string}]>
!t0 = !talos.ranged_unpacked_array<0 : 1 x !t1>

module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> attributes {simulation.vpi_def_net_type = 1 : i32, simulation.vpi_unconn_drive = 1 : i32} {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {simulation.vpi_definition_name = "$unit", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
      talos.sv.type.type_alias @s3.su_t <{hierarchical_name = "su_t", name = "su_t", node_id = 3 : i64, semantic_type = !t1}> attributes {vpi_vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s3.su_t], path = array<i64>}]} {
      }
      talos.sv.type.class_type @s4.C <{bitstream_width = 64 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "C", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "C", node_id = 4 : i64, semantic_type = !t5, this_variable_path = "C::this", this_variable_symbol = @s1.$root::@s2::@s4.C::@s25.this}> {
        talos.sv.symbol.class_property @s5.cs <{hierarchical_name = "C::cs", name = "cs", node_id = 5 : i64, semantic_type = !t0}> attributes {vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s3.su_t], path = array<i64: 0>}]} {
        }
        talos.sv.symbol.variable @s25.this <{hierarchical_name = "C::this", is_compiler_generated, is_const, name = "this", node_id = 44 : i64, semantic_type = !t5}> {
        }
      }
      talos.sv.type.unpacked_union_type @s22 <{hierarchical_name = "$unit", node_id = 41 : i64, semantic_type = !t1}> {
        talos.sv.symbol.field @s23.k <{bit_offset = 0 : i64, field_index = 0 : i64, hierarchical_name = ".k", name = "k", node_id = 42 : i64, semantic_type = !t3}> {
        }
        talos.sv.symbol.field @s24.str <{bit_offset = 0 : i64, field_index = 1 : i64, hierarchical_name = ".str", name = "str", node_id = 43 : i64, semantic_type = !talos.string}> {
        }
      }
    }
    talos.sv.symbol.instance @s18.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 26 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s19.top <{hierarchical_name = "top", name = "top", node_id = 27 : i64}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "top", simulation.vpi_top = true, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.variable @s20.c <{hierarchical_name = "top.c", lifetime = 1 : i32, name = "c", node_id = 28 : i64, semantic_type = !t5}> {
        }
        talos.sv.symbol.procedural_block @s21 <{hierarchical_name = "top", node_id = 29 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 30 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 31 : i64, semantic_type = !t4}> attributes {is_signed = true} {
              talos.sv.expression.element_select <{node_id = 32 : i64, semantic_type = !t4}> attributes {is_signed = true} {
                talos.sv.expression.member_access <{node_id = 33 : i64, referenced_path = ".str", referenced_symbol = @s1.$root::@s2::@s22::@s24.str, semantic_type = !talos.string}> attributes {field_ordinal = 1 : i64, is_signed = false, member_name = "str", packed_offset = 0 : i64} {
                  talos.sv.expression.element_select <{node_id = 34 : i64, semantic_type = !t1}> attributes {is_signed = false, vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s3.su_t], path = array<i64>}]} {
                    talos.sv.expression.member_access <{node_id = 35 : i64, referenced_path = "C::cs", referenced_symbol = @s1.$root::@s2::@s4.C::@s5.cs, semantic_type = !t0}> attributes {is_signed = false, member_name = "cs", vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s3.su_t], path = array<i64: 0>}]} {
                      talos.sv.expression.named_value <{node_id = 36 : i64, referenced_path = "top.c", referenced_symbol = @s1.$root::@s18.top::@s19.top::@s20.c, semantic_type = !t5}> attributes {is_signed = false} {
                      }
                    }
                    talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 37 : i64, semantic_type = !t3}> attributes {is_signed = true} {
                    }
                  }
                }
                talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 38 : i64, semantic_type = !t3}> attributes {is_signed = true} {
                }
              }
              talos.sv.expression.conversion <{node_id = 39 : i64, semantic_type = !t4}> attributes {folded_constant = "8'sd122", is_implicit = true, is_signed = true} {
                talos.sv.expression.string_literal <{constant_value = "z", node_id = 40 : i64, semantic_type = !t2}> attributes {folded_constant = "8'd122", is_signed = false} {
                }
              }
            }
          }
        }
      }
    }
  }
}

// CHECK: %[[PROPERTY:.+]] = simulation.class.field_ref
// CHECK: %[[ARRAY:.+]] = simulation.argument_ref.from_managed %[[PROPERTY]]
// CHECK: %[[ELEMENT_PATH:.+]] = simulation.reference_path.aggregate_element %arg0, %[[ARRAY]], %c1_i64
// CHECK: %[[ELEMENT:.+]] = simulation.argument_ref.from_path %[[ELEMENT_PATH]]
// CHECK: %[[UNION:.+]] = simulation.argument_ref.load %[[ELEMENT]]
// CHECK: simulation.union.is_active %[[UNION]][1]
// CHECK: %[[MEMBER_PATH:.+]] = simulation.reference_path.aggregate_slice %arg0, %[[ELEMENT]]
// CHECK: %[[MEMBER:.+]] = simulation.argument_ref.from_path %[[MEMBER_PATH]] : !simulation.reference_path<!simulation.string>
// CHECK: %[[OLD:.+]] = simulation.argument_ref.load %[[MEMBER]]
// CHECK: %[[NEW:.+]] = simulation.string.putc %[[OLD]], %{{.+}}, %c122_i8
// CHECK: simulation.argument_ref.store %[[NEW]] to %[[MEMBER]]
