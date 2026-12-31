// REQUIRES: z3
// RUN: talos-opt %s -verify-diagnostics '--lower-talos-to-sim=opt-level=0' -o /dev/null

// IEEE 1800-2023 18.8, 18.9: a call of rand_mode() on an element or a member
// disables only that one, and with an index that is not constant each element
// of its row. A call of rand_mode() or constraint_mode() with the constant 1
// disables nothing. The other variables and constraints are always active, so
// a call of randomize() that they make impossible gets the warning.

module attributes {coverage.language_version = 2023 : i32, talos.enum_domains = [{names = ["E1", "E2"], type = !talos.enum<"top.narrow_e", !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>, values = ["3'b1", "3'b10"]}]} {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.parameter @s9.ON <{constant_value = "1'b1", hierarchical_name = "top.ON", name = "ON", node_id = 13 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
          talos.sv.expression.conversion <{node_id = 14 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {folded_constant = "1'b1", is_implicit = true, is_signed = false} {
            talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 15 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
          }
          talos.sv.source.value_default <{node_id = 16 : i64}> {
            talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 18 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
          }
        }
        talos.sv.type.class_type @s10.Element <{bitstream_width = 9 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "top.Element", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "Element", node_id = 19 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s10.Element>, this_variable_path = "top.Element::this", this_variable_symbol = @s1.$root::@s3.top::@s4.top::@s10.Element::@s210.this}> {
          talos.sv.symbol.class_property @s11.a <{hierarchical_name = "top.Element::a", name = "a", node_id = 20 : i64, rand_mode = 1 : i32, semantic_type = !talos.ranged_unpacked_array<0 : 2 x !talos.enum<"top.narrow_e", !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>>}> {}
          talos.sv.symbol.constraint_block @s12.c <{hierarchical_name = "top.Element::c", name = "c", node_id = 21 : i64, this_variable_path = "top.Element::c.this", this_variable_symbol = @s1.$root::@s3.top::@s4.top::@s10.Element::@s12.c::@s13.this}> {
            talos.sv.constraint.list <{item_count = 1 : i64, node_id = 22 : i64}> {
              talos.sv.constraint.expression <{is_soft = false, node_id = 23 : i64}> {
                talos.sv.expression.binary_op <{node_id = 24 : i64, operator_kind = 9 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                  talos.sv.expression.conversion <{node_id = 25 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_implicit = true, is_signed = false} {
                    talos.sv.expression.conversion <{node_id = 26 : i64, semantic_type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_implicit = false, is_signed = false} {
                      talos.sv.expression.element_select <{node_id = 27 : i64, semantic_type = !talos.enum<"top.narrow_e", !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>}> attributes {is_signed = false} {
                        talos.sv.expression.named_value <{node_id = 28 : i64, referenced_path = "top.Element::a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s10.Element::@s11.a, semantic_type = !talos.ranged_unpacked_array<0 : 2 x !talos.enum<"top.narrow_e", !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>>}> attributes {is_signed = false} {}
                        talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 29 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                      }
                    }
                  }
                  talos.sv.expression.conversion <{node_id = 30 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {folded_constant = "32'd5", is_implicit = true, is_signed = false, zero_extends} {
                    talos.sv.expression.integer_literal <{constant_value = "5", is_declared_unsized = true, node_id = 31 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  }
                }
              }
            }
            talos.sv.symbol.variable @s13.this <{hierarchical_name = "top.Element::c.this", is_compiler_generated, is_const, name = "this", node_id = 32 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s10.Element>}> {}
          }
          talos.sv.symbol.variable @s210.this <{hierarchical_name = "top.Element::this", is_compiler_generated, is_const, name = "this", node_id = 555 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s10.Element>}> {}
        }
        talos.sv.type.class_type @s26.SameElement <{bitstream_width = 9 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "top.SameElement", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "SameElement", node_id = 53 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s26.SameElement>, this_variable_path = "top.SameElement::this", this_variable_symbol = @s1.$root::@s3.top::@s4.top::@s26.SameElement::@s213.this}> {
          talos.sv.symbol.class_property @s27.a <{hierarchical_name = "top.SameElement::a", name = "a", node_id = 54 : i64, rand_mode = 1 : i32, semantic_type = !talos.ranged_unpacked_array<0 : 2 x !talos.enum<"top.narrow_e", !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>>}> {}
          talos.sv.symbol.constraint_block @s28.c <{hierarchical_name = "top.SameElement::c", name = "c", node_id = 55 : i64, this_variable_path = "top.SameElement::c.this", this_variable_symbol = @s1.$root::@s3.top::@s4.top::@s26.SameElement::@s28.c::@s29.this}> {
            talos.sv.constraint.list <{item_count = 1 : i64, node_id = 56 : i64}> {
              talos.sv.constraint.expression <{is_soft = false, node_id = 57 : i64}> {
                talos.sv.expression.binary_op <{node_id = 58 : i64, operator_kind = 9 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                  talos.sv.expression.conversion <{node_id = 59 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_implicit = true, is_signed = false} {
                    talos.sv.expression.conversion <{node_id = 60 : i64, semantic_type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_implicit = false, is_signed = false} {
                      talos.sv.expression.element_select <{node_id = 61 : i64, semantic_type = !talos.enum<"top.narrow_e", !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>}> attributes {is_signed = false} {
                        talos.sv.expression.named_value <{node_id = 62 : i64, referenced_path = "top.SameElement::a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s26.SameElement::@s27.a, semantic_type = !talos.ranged_unpacked_array<0 : 2 x !talos.enum<"top.narrow_e", !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>>}> attributes {is_signed = false} {}
                        talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 63 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                      }
                    }
                  }
                  talos.sv.expression.conversion <{node_id = 64 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {folded_constant = "32'd5", is_implicit = true, is_signed = false, zero_extends} {
                    talos.sv.expression.integer_literal <{constant_value = "5", is_declared_unsized = true, node_id = 65 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  }
                }
              }
            }
            talos.sv.symbol.variable @s29.this <{hierarchical_name = "top.SameElement::c.this", is_compiler_generated, is_const, name = "this", node_id = 66 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s26.SameElement>}> {}
          }
          talos.sv.symbol.variable @s213.this <{hierarchical_name = "top.SameElement::this", is_compiler_generated, is_const, name = "this", node_id = 558 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s26.SameElement>}> {}
        }
        talos.sv.type.class_type @s42.AnyElement <{bitstream_width = 9 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "top.AnyElement", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "AnyElement", node_id = 87 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s42.AnyElement>, this_variable_path = "top.AnyElement::this", this_variable_symbol = @s1.$root::@s3.top::@s4.top::@s42.AnyElement::@s207.this}> {
          talos.sv.symbol.class_property @s43.a <{hierarchical_name = "top.AnyElement::a", name = "a", node_id = 88 : i64, rand_mode = 1 : i32, semantic_type = !talos.ranged_unpacked_array<0 : 2 x !talos.enum<"top.narrow_e", !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>>}> {}
          talos.sv.symbol.constraint_block @s44.c <{hierarchical_name = "top.AnyElement::c", name = "c", node_id = 89 : i64, this_variable_path = "top.AnyElement::c.this", this_variable_symbol = @s1.$root::@s3.top::@s4.top::@s42.AnyElement::@s44.c::@s45.this}> {
            talos.sv.constraint.list <{item_count = 1 : i64, node_id = 90 : i64}> {
              talos.sv.constraint.expression <{is_soft = false, node_id = 91 : i64}> {
                talos.sv.expression.binary_op <{node_id = 92 : i64, operator_kind = 9 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                  talos.sv.expression.conversion <{node_id = 93 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_implicit = true, is_signed = false} {
                    talos.sv.expression.conversion <{node_id = 94 : i64, semantic_type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_implicit = false, is_signed = false} {
                      talos.sv.expression.element_select <{node_id = 95 : i64, semantic_type = !talos.enum<"top.narrow_e", !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>}> attributes {is_signed = false} {
                        talos.sv.expression.named_value <{node_id = 96 : i64, referenced_path = "top.AnyElement::a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s42.AnyElement::@s43.a, semantic_type = !talos.ranged_unpacked_array<0 : 2 x !talos.enum<"top.narrow_e", !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>>}> attributes {is_signed = false} {}
                        talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 97 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                      }
                    }
                  }
                  talos.sv.expression.conversion <{node_id = 98 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {folded_constant = "32'd5", is_implicit = true, is_signed = false, zero_extends} {
                    talos.sv.expression.integer_literal <{constant_value = "5", is_declared_unsized = true, node_id = 99 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  }
                }
              }
            }
            talos.sv.symbol.variable @s45.this <{hierarchical_name = "top.AnyElement::c.this", is_compiler_generated, is_const, name = "this", node_id = 100 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s42.AnyElement>}> {}
          }
          talos.sv.symbol.variable @s207.this <{hierarchical_name = "top.AnyElement::this", is_compiler_generated, is_const, name = "this", node_id = 552 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s42.AnyElement>}> {}
        }
        talos.sv.type.class_type @s58.Matrix <{bitstream_width = 12 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "top.Matrix", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "Matrix", node_id = 121 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s58.Matrix>, this_variable_path = "top.Matrix::this", this_variable_symbol = @s1.$root::@s3.top::@s4.top::@s58.Matrix::@s211.this}> {
          talos.sv.symbol.class_property @s59.a <{hierarchical_name = "top.Matrix::a", name = "a", node_id = 122 : i64, rand_mode = 1 : i32, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.ranged_unpacked_array<0 : 1 x !talos.enum<"top.narrow_e", !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>>>}> {}
          talos.sv.symbol.constraint_block @s60.c <{hierarchical_name = "top.Matrix::c", name = "c", node_id = 123 : i64, this_variable_path = "top.Matrix::c.this", this_variable_symbol = @s1.$root::@s3.top::@s4.top::@s58.Matrix::@s60.c::@s61.this}> {
            talos.sv.constraint.list <{item_count = 1 : i64, node_id = 124 : i64}> {
              talos.sv.constraint.expression <{is_soft = false, node_id = 125 : i64}> {
                talos.sv.expression.binary_op <{node_id = 126 : i64, operator_kind = 9 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                  talos.sv.expression.conversion <{node_id = 127 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_implicit = true, is_signed = false} {
                    talos.sv.expression.conversion <{node_id = 128 : i64, semantic_type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_implicit = false, is_signed = false} {
                      talos.sv.expression.element_select <{node_id = 129 : i64, semantic_type = !talos.enum<"top.narrow_e", !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>}> attributes {is_signed = false} {
                        talos.sv.expression.element_select <{node_id = 130 : i64, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.enum<"top.narrow_e", !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>>}> attributes {is_signed = false} {
                          talos.sv.expression.named_value <{node_id = 131 : i64, referenced_path = "top.Matrix::a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s58.Matrix::@s59.a, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.ranged_unpacked_array<0 : 1 x !talos.enum<"top.narrow_e", !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>>>}> attributes {is_signed = false} {}
                          talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 132 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                        }
                        talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 133 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                      }
                    }
                  }
                  talos.sv.expression.conversion <{node_id = 134 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {folded_constant = "32'd5", is_implicit = true, is_signed = false, zero_extends} {
                    talos.sv.expression.integer_literal <{constant_value = "5", is_declared_unsized = true, node_id = 135 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  }
                }
              }
            }
            talos.sv.symbol.variable @s61.this <{hierarchical_name = "top.Matrix::c.this", is_compiler_generated, is_const, name = "this", node_id = 136 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s58.Matrix>}> {}
          }
          talos.sv.symbol.variable @s211.this <{hierarchical_name = "top.Matrix::this", is_compiler_generated, is_const, name = "this", node_id = 556 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s58.Matrix>}> {}
        }
        talos.sv.type.class_type @s74.SameRow <{bitstream_width = 12 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "top.SameRow", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "SameRow", node_id = 157 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s74.SameRow>, this_variable_path = "top.SameRow::this", this_variable_symbol = @s1.$root::@s3.top::@s4.top::@s74.SameRow::@s215.this}> {
          talos.sv.symbol.class_property @s75.a <{hierarchical_name = "top.SameRow::a", name = "a", node_id = 158 : i64, rand_mode = 1 : i32, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.ranged_unpacked_array<0 : 1 x !talos.enum<"top.narrow_e", !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>>>}> {}
          talos.sv.symbol.constraint_block @s76.c <{hierarchical_name = "top.SameRow::c", name = "c", node_id = 159 : i64, this_variable_path = "top.SameRow::c.this", this_variable_symbol = @s1.$root::@s3.top::@s4.top::@s74.SameRow::@s76.c::@s77.this}> {
            talos.sv.constraint.list <{item_count = 1 : i64, node_id = 160 : i64}> {
              talos.sv.constraint.expression <{is_soft = false, node_id = 161 : i64}> {
                talos.sv.expression.binary_op <{node_id = 162 : i64, operator_kind = 9 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                  talos.sv.expression.conversion <{node_id = 163 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_implicit = true, is_signed = false} {
                    talos.sv.expression.conversion <{node_id = 164 : i64, semantic_type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_implicit = false, is_signed = false} {
                      talos.sv.expression.element_select <{node_id = 165 : i64, semantic_type = !talos.enum<"top.narrow_e", !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>}> attributes {is_signed = false} {
                        talos.sv.expression.element_select <{node_id = 166 : i64, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.enum<"top.narrow_e", !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>>}> attributes {is_signed = false} {
                          talos.sv.expression.named_value <{node_id = 167 : i64, referenced_path = "top.SameRow::a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s74.SameRow::@s75.a, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.ranged_unpacked_array<0 : 1 x !talos.enum<"top.narrow_e", !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>>>}> attributes {is_signed = false} {}
                          talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 168 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                        }
                        talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 169 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                      }
                    }
                  }
                  talos.sv.expression.conversion <{node_id = 170 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {folded_constant = "32'd5", is_implicit = true, is_signed = false, zero_extends} {
                    talos.sv.expression.integer_literal <{constant_value = "5", is_declared_unsized = true, node_id = 171 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  }
                }
              }
            }
            talos.sv.symbol.variable @s77.this <{hierarchical_name = "top.SameRow::c.this", is_compiler_generated, is_const, name = "this", node_id = 172 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s74.SameRow>}> {}
          }
          talos.sv.symbol.variable @s215.this <{hierarchical_name = "top.SameRow::this", is_compiler_generated, is_const, name = "this", node_id = 560 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s74.SameRow>}> {}
        }
        talos.sv.type.class_type @s90.Member <{bitstream_width = 6 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "top.Member", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "Member", node_id = 193 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s90.Member>, this_variable_path = "top.Member::this", this_variable_symbol = @s1.$root::@s3.top::@s4.top::@s90.Member::@s212.this}> {
          talos.sv.symbol.class_property @s91.p <{hierarchical_name = "top.Member::p", name = "p", node_id = 194 : i64, rand_mode = 1 : i32, semantic_type = !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 6, 6, 0, [{name = "x", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 1 : i32, type = !talos.enum<"top.narrow_e", !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>}, {name = "y", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 1 : i32, type = !talos.enum<"top.narrow_e", !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>}]>}> {}
          talos.sv.symbol.constraint_block @s92.c <{hierarchical_name = "top.Member::c", name = "c", node_id = 195 : i64, this_variable_path = "top.Member::c.this", this_variable_symbol = @s1.$root::@s3.top::@s4.top::@s90.Member::@s92.c::@s93.this}> {
            talos.sv.constraint.list <{item_count = 1 : i64, node_id = 196 : i64}> {
              talos.sv.constraint.expression <{is_soft = false, node_id = 197 : i64}> {
                talos.sv.expression.binary_op <{node_id = 198 : i64, operator_kind = 9 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                  talos.sv.expression.conversion <{node_id = 199 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_implicit = true, is_signed = false} {
                    talos.sv.expression.conversion <{node_id = 200 : i64, semantic_type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_implicit = false, is_signed = false} {
                      talos.sv.expression.member_access <{node_id = 201 : i64, referenced_path = "top.x", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s217::@s218.x, semantic_type = !talos.enum<"top.narrow_e", !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>}> attributes {field_ordinal = 0 : i64, is_signed = false, member_name = "x", packed_offset = 0 : i64} {
                        talos.sv.expression.named_value <{node_id = 202 : i64, referenced_path = "top.Member::p", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s90.Member::@s91.p, semantic_type = !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 6, 6, 0, [{name = "x", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 1 : i32, type = !talos.enum<"top.narrow_e", !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>}, {name = "y", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 1 : i32, type = !talos.enum<"top.narrow_e", !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>}]>}> attributes {is_signed = false} {}
                      }
                    }
                  }
                  talos.sv.expression.conversion <{node_id = 203 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {folded_constant = "32'd5", is_implicit = true, is_signed = false, zero_extends} {
                    talos.sv.expression.integer_literal <{constant_value = "5", is_declared_unsized = true, node_id = 204 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  }
                }
              }
            }
            talos.sv.symbol.variable @s93.this <{hierarchical_name = "top.Member::c.this", is_compiler_generated, is_const, name = "this", node_id = 205 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s90.Member>}> {}
          }
          talos.sv.symbol.variable @s212.this <{hierarchical_name = "top.Member::this", is_compiler_generated, is_const, name = "this", node_id = 557 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s90.Member>}> {}
        }
        talos.sv.type.class_type @s106.SameMember <{bitstream_width = 6 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "top.SameMember", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "SameMember", node_id = 226 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s106.SameMember>, this_variable_path = "top.SameMember::this", this_variable_symbol = @s1.$root::@s3.top::@s4.top::@s106.SameMember::@s214.this}> {
          talos.sv.symbol.class_property @s107.p <{hierarchical_name = "top.SameMember::p", name = "p", node_id = 227 : i64, rand_mode = 1 : i32, semantic_type = !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 6, 6, 0, [{name = "x", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 1 : i32, type = !talos.enum<"top.narrow_e", !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>}, {name = "y", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 1 : i32, type = !talos.enum<"top.narrow_e", !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>}]>}> {}
          talos.sv.symbol.constraint_block @s108.c <{hierarchical_name = "top.SameMember::c", name = "c", node_id = 228 : i64, this_variable_path = "top.SameMember::c.this", this_variable_symbol = @s1.$root::@s3.top::@s4.top::@s106.SameMember::@s108.c::@s109.this}> {
            talos.sv.constraint.list <{item_count = 1 : i64, node_id = 229 : i64}> {
              talos.sv.constraint.expression <{is_soft = false, node_id = 230 : i64}> {
                talos.sv.expression.binary_op <{node_id = 231 : i64, operator_kind = 9 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                  talos.sv.expression.conversion <{node_id = 232 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_implicit = true, is_signed = false} {
                    talos.sv.expression.conversion <{node_id = 233 : i64, semantic_type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_implicit = false, is_signed = false} {
                      talos.sv.expression.member_access <{node_id = 234 : i64, referenced_path = "top.x", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s217::@s218.x, semantic_type = !talos.enum<"top.narrow_e", !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>}> attributes {field_ordinal = 0 : i64, is_signed = false, member_name = "x", packed_offset = 0 : i64} {
                        talos.sv.expression.named_value <{node_id = 235 : i64, referenced_path = "top.SameMember::p", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s106.SameMember::@s107.p, semantic_type = !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 6, 6, 0, [{name = "x", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 1 : i32, type = !talos.enum<"top.narrow_e", !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>}, {name = "y", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 1 : i32, type = !talos.enum<"top.narrow_e", !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>}]>}> attributes {is_signed = false} {}
                      }
                    }
                  }
                  talos.sv.expression.conversion <{node_id = 236 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {folded_constant = "32'd5", is_implicit = true, is_signed = false, zero_extends} {
                    talos.sv.expression.integer_literal <{constant_value = "5", is_declared_unsized = true, node_id = 237 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  }
                }
              }
            }
            talos.sv.symbol.variable @s109.this <{hierarchical_name = "top.SameMember::c.this", is_compiler_generated, is_const, name = "this", node_id = 238 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s106.SameMember>}> {}
          }
          talos.sv.symbol.variable @s214.this <{hierarchical_name = "top.SameMember::this", is_compiler_generated, is_const, name = "this", node_id = 559 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s106.SameMember>}> {}
        }
        talos.sv.type.class_type @s122.BlockOn <{bitstream_width = 32 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "top.BlockOn", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "BlockOn", node_id = 259 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s122.BlockOn>, this_variable_path = "top.BlockOn::this", this_variable_symbol = @s1.$root::@s3.top::@s4.top::@s122.BlockOn::@s209.this}> {
          talos.sv.symbol.class_property @s123.x <{hierarchical_name = "top.BlockOn::x", name = "x", node_id = 260 : i64, rand_mode = 1 : i32, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
          talos.sv.symbol.constraint_block @s124.a <{hierarchical_name = "top.BlockOn::a", name = "a", node_id = 261 : i64, this_variable_path = "top.BlockOn::a.this", this_variable_symbol = @s1.$root::@s3.top::@s4.top::@s122.BlockOn::@s124.a::@s125.this}> {
            talos.sv.constraint.list <{item_count = 1 : i64, node_id = 262 : i64}> {
              talos.sv.constraint.expression <{is_soft = false, node_id = 263 : i64}> {
                talos.sv.expression.binary_op <{node_id = 264 : i64, operator_kind = 9 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 265 : i64, referenced_path = "top.BlockOn::x", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s122.BlockOn::@s123.x, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 266 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                }
              }
            }
            talos.sv.symbol.variable @s125.this <{hierarchical_name = "top.BlockOn::a.this", is_compiler_generated, is_const, name = "this", node_id = 267 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s122.BlockOn>}> {}
          }
          talos.sv.symbol.constraint_block @s126.b <{hierarchical_name = "top.BlockOn::b", name = "b", node_id = 268 : i64, this_variable_path = "top.BlockOn::b.this", this_variable_symbol = @s1.$root::@s3.top::@s4.top::@s122.BlockOn::@s126.b::@s127.this}> {
            talos.sv.constraint.list <{item_count = 1 : i64, node_id = 269 : i64}> {
              talos.sv.constraint.expression <{is_soft = false, node_id = 270 : i64}> {
                talos.sv.expression.binary_op <{node_id = 271 : i64, operator_kind = 9 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 272 : i64, referenced_path = "top.BlockOn::x", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s122.BlockOn::@s123.x, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  talos.sv.expression.integer_literal <{constant_value = "2", is_declared_unsized = true, node_id = 273 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                }
              }
            }
            talos.sv.symbol.variable @s127.this <{hierarchical_name = "top.BlockOn::b.this", is_compiler_generated, is_const, name = "this", node_id = 274 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s122.BlockOn>}> {}
          }
          talos.sv.symbol.variable @s209.this <{hierarchical_name = "top.BlockOn::this", is_compiler_generated, is_const, name = "this", node_id = 554 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s122.BlockOn>}> {}
        }
        talos.sv.type.class_type @s140.AllOn <{bitstream_width = 32 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "top.AllOn", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "AllOn", node_id = 295 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s140.AllOn>, this_variable_path = "top.AllOn::this", this_variable_symbol = @s1.$root::@s3.top::@s4.top::@s140.AllOn::@s206.this}> {
          talos.sv.symbol.class_property @s141.x <{hierarchical_name = "top.AllOn::x", name = "x", node_id = 296 : i64, rand_mode = 1 : i32, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
          talos.sv.symbol.constraint_block @s142.a <{hierarchical_name = "top.AllOn::a", name = "a", node_id = 297 : i64, this_variable_path = "top.AllOn::a.this", this_variable_symbol = @s1.$root::@s3.top::@s4.top::@s140.AllOn::@s142.a::@s143.this}> {
            talos.sv.constraint.list <{item_count = 1 : i64, node_id = 298 : i64}> {
              talos.sv.constraint.expression <{is_soft = false, node_id = 299 : i64}> {
                talos.sv.expression.binary_op <{node_id = 300 : i64, operator_kind = 9 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 301 : i64, referenced_path = "top.AllOn::x", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s140.AllOn::@s141.x, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 302 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                }
              }
            }
            talos.sv.symbol.variable @s143.this <{hierarchical_name = "top.AllOn::a.this", is_compiler_generated, is_const, name = "this", node_id = 303 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s140.AllOn>}> {}
          }
          talos.sv.symbol.constraint_block @s144.b <{hierarchical_name = "top.AllOn::b", name = "b", node_id = 304 : i64, this_variable_path = "top.AllOn::b.this", this_variable_symbol = @s1.$root::@s3.top::@s4.top::@s140.AllOn::@s144.b::@s145.this}> {
            talos.sv.constraint.list <{item_count = 1 : i64, node_id = 305 : i64}> {
              talos.sv.constraint.expression <{is_soft = false, node_id = 306 : i64}> {
                talos.sv.expression.binary_op <{node_id = 307 : i64, operator_kind = 9 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 308 : i64, referenced_path = "top.AllOn::x", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s140.AllOn::@s141.x, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  talos.sv.expression.integer_literal <{constant_value = "2", is_declared_unsized = true, node_id = 309 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                }
              }
            }
            talos.sv.symbol.variable @s145.this <{hierarchical_name = "top.AllOn::b.this", is_compiler_generated, is_const, name = "this", node_id = 310 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s140.AllOn>}> {}
          }
          talos.sv.symbol.subroutine @s156.constraint_mode <{hierarchical_name = "top.AllOn::constraint_mode", is_builtin, name = "constraint_mode", node_id = 328 : i64, semantic_type = !talos.subroutine<(!talos.integral<1, false, false, 0 : 0, bit>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 329 : i64}> {}
            talos.sv.symbol.formal_argument @s157.on_ff <{direction = 0 : i32, hierarchical_name = "top.AllOn::constraint_mode.on_ff", name = "on_ff", node_id = 330 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {}
          }
          talos.sv.symbol.variable @s206.this <{hierarchical_name = "top.AllOn::this", is_compiler_generated, is_const, name = "this", node_id = 551 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s140.AllOn>}> {}
        }
        talos.sv.type.class_type @s158.BlockAny <{bitstream_width = 32 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "top.BlockAny", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "BlockAny", node_id = 331 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s158.BlockAny>, this_variable_path = "top.BlockAny::this", this_variable_symbol = @s1.$root::@s3.top::@s4.top::@s158.BlockAny::@s208.this}> {
          talos.sv.symbol.class_property @s159.x <{hierarchical_name = "top.BlockAny::x", name = "x", node_id = 332 : i64, rand_mode = 1 : i32, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
          talos.sv.symbol.constraint_block @s160.a <{hierarchical_name = "top.BlockAny::a", name = "a", node_id = 333 : i64, this_variable_path = "top.BlockAny::a.this", this_variable_symbol = @s1.$root::@s3.top::@s4.top::@s158.BlockAny::@s160.a::@s161.this}> {
            talos.sv.constraint.list <{item_count = 1 : i64, node_id = 334 : i64}> {
              talos.sv.constraint.expression <{is_soft = false, node_id = 335 : i64}> {
                talos.sv.expression.binary_op <{node_id = 336 : i64, operator_kind = 9 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 337 : i64, referenced_path = "top.BlockAny::x", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s158.BlockAny::@s159.x, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 338 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                }
              }
            }
            talos.sv.symbol.variable @s161.this <{hierarchical_name = "top.BlockAny::a.this", is_compiler_generated, is_const, name = "this", node_id = 339 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s158.BlockAny>}> {}
          }
          talos.sv.symbol.constraint_block @s162.b <{hierarchical_name = "top.BlockAny::b", name = "b", node_id = 340 : i64, this_variable_path = "top.BlockAny::b.this", this_variable_symbol = @s1.$root::@s3.top::@s4.top::@s158.BlockAny::@s162.b::@s163.this}> {
            talos.sv.constraint.list <{item_count = 1 : i64, node_id = 341 : i64}> {
              talos.sv.constraint.expression <{is_soft = false, node_id = 342 : i64}> {
                talos.sv.expression.binary_op <{node_id = 343 : i64, operator_kind = 9 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 344 : i64, referenced_path = "top.BlockAny::x", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s158.BlockAny::@s159.x, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  talos.sv.expression.integer_literal <{constant_value = "2", is_declared_unsized = true, node_id = 345 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                }
              }
            }
            talos.sv.symbol.variable @s163.this <{hierarchical_name = "top.BlockAny::b.this", is_compiler_generated, is_const, name = "this", node_id = 346 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s158.BlockAny>}> {}
          }
          talos.sv.symbol.variable @s208.this <{hierarchical_name = "top.BlockAny::this", is_compiler_generated, is_const, name = "this", node_id = 553 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s158.BlockAny>}> {}
        }
        talos.sv.type.class_type @s176.VariableOn <{bitstream_width = 3 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "top.VariableOn", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "VariableOn", node_id = 367 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s176.VariableOn>, this_variable_path = "top.VariableOn::this", this_variable_symbol = @s1.$root::@s3.top::@s4.top::@s176.VariableOn::@s216.this}> {
          talos.sv.symbol.class_property @s177.x <{hierarchical_name = "top.VariableOn::x", name = "x", node_id = 368 : i64, rand_mode = 1 : i32, semantic_type = !talos.enum<"top.narrow_e", !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>}> {}
          talos.sv.symbol.constraint_block @s178.a <{hierarchical_name = "top.VariableOn::a", name = "a", node_id = 369 : i64, this_variable_path = "top.VariableOn::a.this", this_variable_symbol = @s1.$root::@s3.top::@s4.top::@s176.VariableOn::@s178.a::@s179.this}> {
            talos.sv.constraint.list <{item_count = 1 : i64, node_id = 370 : i64}> {
              talos.sv.constraint.expression <{is_soft = false, node_id = 371 : i64}> {
                talos.sv.expression.binary_op <{node_id = 372 : i64, operator_kind = 9 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                  talos.sv.expression.conversion <{node_id = 373 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_implicit = true, is_signed = false} {
                    talos.sv.expression.conversion <{node_id = 374 : i64, semantic_type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_implicit = false, is_signed = false} {
                      talos.sv.expression.named_value <{node_id = 375 : i64, referenced_path = "top.VariableOn::x", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s176.VariableOn::@s177.x, semantic_type = !talos.enum<"top.narrow_e", !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>}> attributes {is_signed = false} {}
                    }
                  }
                  talos.sv.expression.conversion <{node_id = 376 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {folded_constant = "32'd5", is_implicit = true, is_signed = false, zero_extends} {
                    talos.sv.expression.integer_literal <{constant_value = "5", is_declared_unsized = true, node_id = 377 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  }
                }
              }
            }
            talos.sv.symbol.variable @s179.this <{hierarchical_name = "top.VariableOn::a.this", is_compiler_generated, is_const, name = "this", node_id = 378 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s176.VariableOn>}> {}
          }
          talos.sv.symbol.variable @s216.this <{hierarchical_name = "top.VariableOn::this", is_compiler_generated, is_const, name = "this", node_id = 561 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s176.VariableOn>}> {}
        }
        talos.sv.symbol.variable @s192.element <{hierarchical_name = "top.element", lifetime = 1 : i32, name = "element", node_id = 399 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s10.Element>}> {
          talos.sv.expression.new_class <{is_super_class = false, node_id = 400 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s10.Element>}> attributes {is_signed = false} {}
        }
        talos.sv.symbol.variable @s193.same_element <{hierarchical_name = "top.same_element", lifetime = 1 : i32, name = "same_element", node_id = 401 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s26.SameElement>}> {
          talos.sv.expression.new_class <{is_super_class = false, node_id = 402 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s26.SameElement>}> attributes {is_signed = false} {}
        }
        talos.sv.symbol.variable @s194.any_element <{hierarchical_name = "top.any_element", lifetime = 1 : i32, name = "any_element", node_id = 403 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s42.AnyElement>}> {
          talos.sv.expression.new_class <{is_super_class = false, node_id = 404 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s42.AnyElement>}> attributes {is_signed = false} {}
        }
        talos.sv.symbol.variable @s195.matrix <{hierarchical_name = "top.matrix", lifetime = 1 : i32, name = "matrix", node_id = 405 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s58.Matrix>}> {
          talos.sv.expression.new_class <{is_super_class = false, node_id = 406 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s58.Matrix>}> attributes {is_signed = false} {}
        }
        talos.sv.symbol.variable @s196.same_row <{hierarchical_name = "top.same_row", lifetime = 1 : i32, name = "same_row", node_id = 407 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s74.SameRow>}> {
          talos.sv.expression.new_class <{is_super_class = false, node_id = 408 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s74.SameRow>}> attributes {is_signed = false} {}
        }
        talos.sv.symbol.variable @s197.member <{hierarchical_name = "top.member", lifetime = 1 : i32, name = "member", node_id = 409 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s90.Member>}> {
          talos.sv.expression.new_class <{is_super_class = false, node_id = 410 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s90.Member>}> attributes {is_signed = false} {}
        }
        talos.sv.symbol.variable @s198.same_member <{hierarchical_name = "top.same_member", lifetime = 1 : i32, name = "same_member", node_id = 411 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s106.SameMember>}> {
          talos.sv.expression.new_class <{is_super_class = false, node_id = 412 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s106.SameMember>}> attributes {is_signed = false} {}
        }
        talos.sv.symbol.variable @s199.block_on <{hierarchical_name = "top.block_on", lifetime = 1 : i32, name = "block_on", node_id = 413 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s122.BlockOn>}> {
          talos.sv.expression.new_class <{is_super_class = false, node_id = 414 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s122.BlockOn>}> attributes {is_signed = false} {}
        }
        talos.sv.symbol.variable @s200.all_on <{hierarchical_name = "top.all_on", lifetime = 1 : i32, name = "all_on", node_id = 415 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s140.AllOn>}> {
          talos.sv.expression.new_class <{is_super_class = false, node_id = 416 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s140.AllOn>}> attributes {is_signed = false} {}
        }
        talos.sv.symbol.variable @s201.block_any <{hierarchical_name = "top.block_any", lifetime = 1 : i32, name = "block_any", node_id = 417 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s158.BlockAny>}> {
          talos.sv.expression.new_class <{is_super_class = false, node_id = 418 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s158.BlockAny>}> attributes {is_signed = false} {}
        }
        talos.sv.symbol.variable @s202.variable_on <{hierarchical_name = "top.variable_on", lifetime = 1 : i32, name = "variable_on", node_id = 419 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s176.VariableOn>}> {
          talos.sv.expression.new_class <{is_super_class = false, node_id = 420 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s176.VariableOn>}> attributes {is_signed = false} {}
        }
        talos.sv.symbol.variable @s203.i <{hierarchical_name = "top.i", lifetime = 1 : i32, name = "i", node_id = 421 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
        talos.sv.symbol.variable @s204.ok <{hierarchical_name = "top.ok", lifetime = 1 : i32, name = "ok", node_id = 422 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
        talos.sv.symbol.procedural_block @s205 <{hierarchical_name = "top", node_id = 423 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 424 : i64}> {
            talos.sv.statement.list <{node_id = 425 : i64}> {
              talos.sv.statement.expression_statement <{node_id = 426 : i64}> {
                talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "rand_mode", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 427 : i64, semantic_type = !talos.void, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = false} {
                  talos.sv.expression.element_select <{node_id = 428 : i64, semantic_type = !talos.enum<"top.narrow_e", !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>}> attributes {is_signed = false} {
                    talos.sv.expression.member_access <{node_id = 429 : i64, referenced_path = "top.Element::a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s10.Element::@s11.a, semantic_type = !talos.ranged_unpacked_array<0 : 2 x !talos.enum<"top.narrow_e", !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>>}> attributes {is_signed = false, member_name = "a"} {
                      talos.sv.expression.named_value <{node_id = 430 : i64, referenced_path = "top.element", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s192.element, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s10.Element>}> attributes {is_signed = false} {}
                    }
                    talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 431 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  }
                  talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 432 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                }
              }
              talos.sv.statement.expression_statement <{node_id = 433 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 434 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 435 : i64, referenced_path = "top.ok", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s204.ok, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  // expected-warning @below {{these constraints cannot all hold}}
                  talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 436 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = true} {
                    talos.sv.expression.named_value <{node_id = 437 : i64, referenced_path = "top.element", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s192.element, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s10.Element>}> attributes {is_signed = false} {}
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 438 : i64}> {
                talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "rand_mode", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 439 : i64, semantic_type = !talos.void, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = false} {
                  talos.sv.expression.element_select <{node_id = 440 : i64, semantic_type = !talos.enum<"top.narrow_e", !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>}> attributes {is_signed = false} {
                    talos.sv.expression.member_access <{node_id = 441 : i64, referenced_path = "top.SameElement::a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s26.SameElement::@s27.a, semantic_type = !talos.ranged_unpacked_array<0 : 2 x !talos.enum<"top.narrow_e", !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>>}> attributes {is_signed = false, member_name = "a"} {
                      talos.sv.expression.named_value <{node_id = 442 : i64, referenced_path = "top.same_element", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s193.same_element, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s26.SameElement>}> attributes {is_signed = false} {}
                    }
                    talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 443 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  }
                  talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 444 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                }
              }
              talos.sv.statement.expression_statement <{node_id = 445 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 446 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 447 : i64, referenced_path = "top.ok", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s204.ok, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 448 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = true} {
                    talos.sv.expression.named_value <{node_id = 449 : i64, referenced_path = "top.same_element", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s193.same_element, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s26.SameElement>}> attributes {is_signed = false} {}
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 450 : i64}> {
                talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "rand_mode", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 451 : i64, semantic_type = !talos.void, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = false} {
                  talos.sv.expression.element_select <{node_id = 452 : i64, semantic_type = !talos.enum<"top.narrow_e", !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>}> attributes {is_signed = false} {
                    talos.sv.expression.member_access <{node_id = 453 : i64, referenced_path = "top.AnyElement::a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s42.AnyElement::@s43.a, semantic_type = !talos.ranged_unpacked_array<0 : 2 x !talos.enum<"top.narrow_e", !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>>}> attributes {is_signed = false, member_name = "a"} {
                      talos.sv.expression.named_value <{node_id = 454 : i64, referenced_path = "top.any_element", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s194.any_element, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s42.AnyElement>}> attributes {is_signed = false} {}
                    }
                    talos.sv.expression.named_value <{node_id = 455 : i64, referenced_path = "top.i", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s203.i, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  }
                  talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 456 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                }
              }
              talos.sv.statement.expression_statement <{node_id = 457 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 458 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 459 : i64, referenced_path = "top.ok", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s204.ok, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 460 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = true} {
                    talos.sv.expression.named_value <{node_id = 461 : i64, referenced_path = "top.any_element", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s194.any_element, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s42.AnyElement>}> attributes {is_signed = false} {}
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 462 : i64}> {
                talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "rand_mode", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 463 : i64, semantic_type = !talos.void, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = false} {
                  talos.sv.expression.element_select <{node_id = 464 : i64, semantic_type = !talos.enum<"top.narrow_e", !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>}> attributes {is_signed = false} {
                    talos.sv.expression.element_select <{node_id = 465 : i64, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.enum<"top.narrow_e", !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>>}> attributes {is_signed = false} {
                      talos.sv.expression.member_access <{node_id = 466 : i64, referenced_path = "top.Matrix::a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s58.Matrix::@s59.a, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.ranged_unpacked_array<0 : 1 x !talos.enum<"top.narrow_e", !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>>>}> attributes {is_signed = false, member_name = "a"} {
                        talos.sv.expression.named_value <{node_id = 467 : i64, referenced_path = "top.matrix", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s195.matrix, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s58.Matrix>}> attributes {is_signed = false} {}
                      }
                      talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 468 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                    }
                    talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 469 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  }
                  talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 470 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                }
              }
              talos.sv.statement.expression_statement <{node_id = 471 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 472 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 473 : i64, referenced_path = "top.ok", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s204.ok, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  // expected-warning @below {{these constraints cannot all hold}}
                  talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 474 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = true} {
                    talos.sv.expression.named_value <{node_id = 475 : i64, referenced_path = "top.matrix", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s195.matrix, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s58.Matrix>}> attributes {is_signed = false} {}
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 476 : i64}> {
                talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "rand_mode", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 477 : i64, semantic_type = !talos.void, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = false} {
                  talos.sv.expression.element_select <{node_id = 478 : i64, semantic_type = !talos.enum<"top.narrow_e", !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>}> attributes {is_signed = false} {
                    talos.sv.expression.element_select <{node_id = 479 : i64, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.enum<"top.narrow_e", !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>>}> attributes {is_signed = false} {
                      talos.sv.expression.member_access <{node_id = 480 : i64, referenced_path = "top.SameRow::a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s74.SameRow::@s75.a, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.ranged_unpacked_array<0 : 1 x !talos.enum<"top.narrow_e", !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>>>}> attributes {is_signed = false, member_name = "a"} {
                        talos.sv.expression.named_value <{node_id = 481 : i64, referenced_path = "top.same_row", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s196.same_row, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s74.SameRow>}> attributes {is_signed = false} {}
                      }
                      talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 482 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                    }
                    talos.sv.expression.named_value <{node_id = 483 : i64, referenced_path = "top.i", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s203.i, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  }
                  talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 484 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                }
              }
              talos.sv.statement.expression_statement <{node_id = 485 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 486 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 487 : i64, referenced_path = "top.ok", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s204.ok, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 488 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = true} {
                    talos.sv.expression.named_value <{node_id = 489 : i64, referenced_path = "top.same_row", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s196.same_row, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s74.SameRow>}> attributes {is_signed = false} {}
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 490 : i64}> {
                talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "rand_mode", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 491 : i64, semantic_type = !talos.void, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = false} {
                  talos.sv.expression.member_access <{node_id = 492 : i64, referenced_path = "top.y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s217::@s219.y, semantic_type = !talos.enum<"top.narrow_e", !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>}> attributes {field_ordinal = 1 : i64, is_signed = false, member_name = "y", packed_offset = 3 : i64} {
                    talos.sv.expression.member_access <{node_id = 493 : i64, referenced_path = "top.Member::p", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s90.Member::@s91.p, semantic_type = !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 6, 6, 0, [{name = "x", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 1 : i32, type = !talos.enum<"top.narrow_e", !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>}, {name = "y", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 1 : i32, type = !talos.enum<"top.narrow_e", !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>}]>}> attributes {is_signed = false, member_name = "p"} {
                      talos.sv.expression.named_value <{node_id = 494 : i64, referenced_path = "top.member", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s197.member, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s90.Member>}> attributes {is_signed = false} {}
                    }
                  }
                  talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 495 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                }
              }
              talos.sv.statement.expression_statement <{node_id = 496 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 497 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 498 : i64, referenced_path = "top.ok", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s204.ok, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  // expected-warning @below {{these constraints cannot all hold}}
                  talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 499 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = true} {
                    talos.sv.expression.named_value <{node_id = 500 : i64, referenced_path = "top.member", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s197.member, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s90.Member>}> attributes {is_signed = false} {}
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 501 : i64}> {
                talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "rand_mode", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 502 : i64, semantic_type = !talos.void, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = false} {
                  talos.sv.expression.member_access <{node_id = 503 : i64, referenced_path = "top.x", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s217::@s218.x, semantic_type = !talos.enum<"top.narrow_e", !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>}> attributes {field_ordinal = 0 : i64, is_signed = false, member_name = "x", packed_offset = 0 : i64} {
                    talos.sv.expression.member_access <{node_id = 504 : i64, referenced_path = "top.SameMember::p", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s106.SameMember::@s107.p, semantic_type = !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 6, 6, 0, [{name = "x", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 1 : i32, type = !talos.enum<"top.narrow_e", !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>}, {name = "y", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 1 : i32, type = !talos.enum<"top.narrow_e", !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>}]>}> attributes {is_signed = false, member_name = "p"} {
                      talos.sv.expression.named_value <{node_id = 505 : i64, referenced_path = "top.same_member", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s198.same_member, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s106.SameMember>}> attributes {is_signed = false} {}
                    }
                  }
                  talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 506 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                }
              }
              talos.sv.statement.expression_statement <{node_id = 507 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 508 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 509 : i64, referenced_path = "top.ok", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s204.ok, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 510 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = true} {
                    talos.sv.expression.named_value <{node_id = 511 : i64, referenced_path = "top.same_member", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s198.same_member, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s106.SameMember>}> attributes {is_signed = false} {}
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 512 : i64}> {
                talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "constraint_mode", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 513 : i64, semantic_type = !talos.void, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = false} {
                  talos.sv.expression.member_access <{node_id = 514 : i64, referenced_path = "top.BlockOn::a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s122.BlockOn::@s124.a, semantic_type = !talos.void}> attributes {is_signed = false, member_name = "a"} {
                    talos.sv.expression.named_value <{node_id = 515 : i64, referenced_path = "top.block_on", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s199.block_on, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s122.BlockOn>}> attributes {is_signed = false} {}
                  }
                  talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 516 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                }
              }
              talos.sv.statement.expression_statement <{node_id = 517 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 518 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 519 : i64, referenced_path = "top.ok", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s204.ok, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  // expected-warning @below {{these constraints cannot all hold}}
                  talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 520 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = true} {
                    talos.sv.expression.named_value <{node_id = 521 : i64, referenced_path = "top.block_on", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s199.block_on, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s122.BlockOn>}> attributes {is_signed = false} {}
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 522 : i64}> {
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "constraint_mode", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = true, is_super_class = false, is_system_call = false, node_id = 523 : i64, referenced_path = "top.AllOn::constraint_mode", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s140.AllOn::@s156.constraint_mode, semantic_type = !talos.void, subroutine_kind = 0 : i32}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 524 : i64, referenced_path = "top.all_on", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s200.all_on, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s140.AllOn>}> attributes {is_signed = false} {}
                  talos.sv.expression.named_value <{node_id = 525 : i64, referenced_path = "top.ON", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.ON, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {}
                }
              }
              talos.sv.statement.expression_statement <{node_id = 526 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 527 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 528 : i64, referenced_path = "top.ok", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s204.ok, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  // expected-warning @below {{these constraints cannot all hold}}
                  talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 529 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = true} {
                    talos.sv.expression.named_value <{node_id = 530 : i64, referenced_path = "top.all_on", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s200.all_on, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s140.AllOn>}> attributes {is_signed = false} {}
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 531 : i64}> {
                talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "constraint_mode", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 532 : i64, semantic_type = !talos.void, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = false} {
                  talos.sv.expression.member_access <{node_id = 533 : i64, referenced_path = "top.BlockAny::a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s158.BlockAny::@s160.a, semantic_type = !talos.void}> attributes {is_signed = false, member_name = "a"} {
                    talos.sv.expression.named_value <{node_id = 534 : i64, referenced_path = "top.block_any", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s201.block_any, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s158.BlockAny>}> attributes {is_signed = false} {}
                  }
                  talos.sv.expression.named_value <{node_id = 535 : i64, referenced_path = "top.i", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s203.i, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                }
              }
              talos.sv.statement.expression_statement <{node_id = 536 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 537 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 538 : i64, referenced_path = "top.ok", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s204.ok, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 539 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = true} {
                    talos.sv.expression.named_value <{node_id = 540 : i64, referenced_path = "top.block_any", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s201.block_any, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s158.BlockAny>}> attributes {is_signed = false} {}
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 541 : i64}> {
                talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "rand_mode", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 542 : i64, semantic_type = !talos.void, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = false} {
                  talos.sv.expression.member_access <{node_id = 543 : i64, referenced_path = "top.VariableOn::x", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s176.VariableOn::@s177.x, semantic_type = !talos.enum<"top.narrow_e", !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>}> attributes {is_signed = false, member_name = "x"} {
                    talos.sv.expression.named_value <{node_id = 544 : i64, referenced_path = "top.variable_on", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s202.variable_on, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s176.VariableOn>}> attributes {is_signed = false} {}
                  }
                  talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 545 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                }
              }
              talos.sv.statement.expression_statement <{node_id = 546 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 547 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 548 : i64, referenced_path = "top.ok", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s204.ok, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  // expected-warning @below {{these constraints cannot all hold}}
                  talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 549 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = true} {
                    talos.sv.expression.named_value <{node_id = 550 : i64, referenced_path = "top.variable_on", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s202.variable_on, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s176.VariableOn>}> attributes {is_signed = false} {}
                  }
                }
              }
            }
          }
        }
        talos.sv.type.unpacked_struct_type @s217 <{hierarchical_name = "top", node_id = 562 : i64, semantic_type = !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 6, 6, 0, [{name = "x", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 1 : i32, type = !talos.enum<"top.narrow_e", !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>}, {name = "y", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 1 : i32, type = !talos.enum<"top.narrow_e", !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>}]>}> {
          talos.sv.symbol.field @s218.x <{bit_offset = 0 : i64, field_index = 0 : i64, hierarchical_name = "top.x", name = "x", node_id = 563 : i64, rand_mode = 1 : i32, semantic_type = !talos.enum<"top.narrow_e", !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>}> {}
          talos.sv.symbol.field @s219.y <{bit_offset = 3 : i64, field_index = 1 : i64, hierarchical_name = "top.y", name = "y", node_id = 564 : i64, rand_mode = 1 : i32, semantic_type = !talos.enum<"top.narrow_e", !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>}> {}
        }
      }
    }
  }
}
