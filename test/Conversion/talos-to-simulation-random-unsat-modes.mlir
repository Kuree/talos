// REQUIRES: z3
// RUN: talos-opt %s --split-input-file -verify-diagnostics '--lower-talos-to-sim=opt-level=0' -o /dev/null

// Split 1 (IEEE 1800-2023 18.9): constraint_mode(0) on Controlled::c1
// suppresses the unsatisfiable warning on Controlled::randomize(), while an
// unrelated class Plain using the same block names (c1, c2) still warns.
!b1 = !talos.integral<1, false, false, 0 : 0, bit>
!i32 = !talos.integral<32, true, false, 31 : 0, int>
!C = !talos.class_handle<@r::@cu::@C>
!P = !talos.class_handle<@r::@cu::@P>
module {
  talos.sv.symbol.root @r <{node_id = 0 : i64}> {
    talos.sv.symbol.compilation_unit @cu <{hierarchical_name = "$unit", node_id = 1 : i64}> {
      talos.sv.type.class_type @C <{bitstream_width = 32 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "Controlled", node_id = 2 : i64, semantic_type = !C}> {
        talos.sv.symbol.class_property @cx <{name = "x", node_id = 3 : i64, rand_mode = 1 : i32, semantic_type = !i32}> {}
        talos.sv.symbol.constraint_block @cc1 <{name = "c1", node_id = 4 : i64}> { talos.sv.constraint.list <{item_count = 1 : i64, node_id = 5 : i64}> { talos.sv.constraint.expression <{is_soft = false, node_id = 6 : i64}> { talos.sv.expression.binary_op <{node_id = 7 : i64, operator_kind = 9 : i32, semantic_type = !b1}> { talos.sv.expression.named_value <{node_id = 8 : i64, referenced_path = "Controlled::x", referenced_symbol = @cx, semantic_type = !i32}> {} talos.sv.expression.integer_literal <{constant_value = "1", node_id = 9 : i64, semantic_type = !i32}> {} } } } }
        talos.sv.symbol.constraint_block @cc2 <{name = "c2", node_id = 10 : i64}> { talos.sv.constraint.list <{item_count = 1 : i64, node_id = 11 : i64}> { talos.sv.constraint.expression <{is_soft = false, node_id = 12 : i64}> { talos.sv.expression.binary_op <{node_id = 13 : i64, operator_kind = 9 : i32, semantic_type = !b1}> { talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "Controlled::x", referenced_symbol = @cx, semantic_type = !i32}> {} talos.sv.expression.integer_literal <{constant_value = "2", node_id = 15 : i64, semantic_type = !i32}> {} } } } }
      }
      talos.sv.type.class_type @P <{bitstream_width = 32 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "Plain", node_id = 16 : i64, semantic_type = !P}> {
        talos.sv.symbol.class_property @px <{name = "x", node_id = 17 : i64, rand_mode = 1 : i32, semantic_type = !i32}> {}
        talos.sv.symbol.constraint_block @pc1 <{name = "c1", node_id = 18 : i64}> { talos.sv.constraint.list <{item_count = 1 : i64, node_id = 19 : i64}> { talos.sv.constraint.expression <{is_soft = false, node_id = 20 : i64}> { talos.sv.expression.binary_op <{node_id = 21 : i64, operator_kind = 9 : i32, semantic_type = !b1}> { talos.sv.expression.named_value <{node_id = 22 : i64, referenced_path = "Plain::x", referenced_symbol = @px, semantic_type = !i32}> {} talos.sv.expression.integer_literal <{constant_value = "1", node_id = 23 : i64, semantic_type = !i32}> {} } } } }
        talos.sv.symbol.constraint_block @pc2 <{name = "c2", node_id = 24 : i64}> { talos.sv.constraint.list <{item_count = 1 : i64, node_id = 25 : i64}> { talos.sv.constraint.expression <{is_soft = false, node_id = 26 : i64}> { talos.sv.expression.binary_op <{node_id = 27 : i64, operator_kind = 9 : i32, semantic_type = !b1}> { talos.sv.expression.named_value <{node_id = 28 : i64, referenced_path = "Plain::x", referenced_symbol = @px, semantic_type = !i32}> {} talos.sv.expression.integer_literal <{constant_value = "2", node_id = 29 : i64, semantic_type = !i32}> {} } } } }
      }
    }
    talos.sv.symbol.instance @t <{node_id = 30 : i64}> {
      talos.sv.symbol.instance_body @tb <{name = "top", node_id = 31 : i64}> {
        talos.sv.symbol.variable @a <{hierarchical_name = "top.a", lifetime = 1 : i32, node_id = 33 : i64, semantic_type = !C}> { talos.sv.expression.new_class <{is_super_class = false, node_id = 34 : i64, semantic_type = !C}> {} }
        talos.sv.symbol.variable @b <{hierarchical_name = "top.b", lifetime = 1 : i32, node_id = 35 : i64, semantic_type = !P}> { talos.sv.expression.new_class <{is_super_class = false, node_id = 36 : i64, semantic_type = !P}> {} }
        talos.sv.symbol.procedural_block @init <{hierarchical_name = "top", node_id = 37 : i64, procedure_kind = 0 : i32}> {
          talos.sv.statement.list <{node_id = 38 : i64}> {
            talos.sv.statement.expression_statement <{node_id = 41 : i64}> { talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "constraint_mode", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 42 : i64, semantic_type = !talos.void, subroutine_kind = 0 : i32}> { talos.sv.expression.member_access <{node_id = 43 : i64, referenced_path = "Controlled::c1", referenced_symbol = @cc1, semantic_type = !talos.void}> { talos.sv.expression.named_value <{node_id = 44 : i64, referenced_path = "top.a", referenced_symbol = @a, semantic_type = !C}> {} } talos.sv.expression.integer_literal <{constant_value = "0", node_id = 45 : i64, semantic_type = !i32}> {} } }
            talos.sv.statement.expression_statement <{node_id = 46 : i64}> { talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "randomize", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, is_void_casted, node_id = 47 : i64, semantic_type = !i32, subroutine_kind = 0 : i32}> { talos.sv.expression.named_value <{node_id = 48 : i64, referenced_path = "top.a", referenced_symbol = @a, semantic_type = !C}> {} } }
            talos.sv.statement.expression_statement <{node_id = 49 : i64}> {
              // expected-warning @below {{these constraints cannot all hold}}
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "randomize", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, is_void_casted, node_id = 50 : i64, semantic_type = !i32, subroutine_kind = 0 : i32}> { talos.sv.expression.named_value <{node_id = 51 : i64, referenced_path = "top.b", referenced_symbol = @b, semantic_type = !P}> {} }
            }
          }
        }
      }
    }
  }
}

// -----

// Split 2 (IEEE 1800-2023 18.8): rand_mode(0) on narrow, >64-bit, and >128-bit
// enum properties suppresses the nonmember-domain warning on EnumOff, while a
// read-only rand_mode() query on EnumFixed keeps the warning.
!b1 = !talos.integral<1, false, false, 0 : 0, bit>
!i32 = !talos.integral<32, true, false, 31 : 0, int>
!b3 = !talos.ranged_packed_array<2 : 0 x !b1>
!b65 = !talos.ranged_packed_array<64 : 0 x !b1>
!b130 = !talos.ranged_packed_array<129 : 0 x !b1>
!e3 = !talos.enum<"narrow_e", !b3>
!e65 = !talos.enum<"wide65_e", !b65>
!e130 = !talos.enum<"wide130_e", !b130>
!O = !talos.class_handle<@r::@cu::@O>
!F = !talos.class_handle<@r::@cu::@F>
module attributes {talos.enum_domains = [{names = ["E1", "E2"], type = !e3, values = ["3'b1", "3'b10"]}, {names = ["W1", "W2"], type = !e65, values = ["65'h1", "65'h2"]}, {names = ["X1", "X2"], type = !e130, values = ["130'h1", "130'h2"]}]} {
  talos.sv.symbol.root @r <{node_id = 0 : i64}> {
    talos.sv.symbol.compilation_unit @cu <{hierarchical_name = "$unit", node_id = 1 : i64}> {
      talos.sv.type.class_type @O <{bitstream_width = 198 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "EnumOff", node_id = 2 : i64, semantic_type = !O}> {
        talos.sv.symbol.class_property @e <{name = "e", node_id = 3 : i64, rand_mode = 1 : i32, semantic_type = !e3}> {}
        talos.sv.symbol.class_property @w65 <{name = "w65", node_id = 4 : i64, rand_mode = 1 : i32, semantic_type = !e65}> {}
        talos.sv.symbol.class_property @w130 <{name = "w130", node_id = 5 : i64, rand_mode = 1 : i32, semantic_type = !e130}> {}
        talos.sv.symbol.constraint_block @oc <{name = "c", node_id = 6 : i64}> {
          talos.sv.constraint.list <{item_count = 3 : i64, node_id = 7 : i64}> {
            talos.sv.constraint.expression <{is_soft = false, node_id = 8 : i64}> { talos.sv.expression.binary_op <{node_id = 9 : i64, operator_kind = 9 : i32, semantic_type = !b1}> { talos.sv.expression.conversion <{node_id = 10 : i64, semantic_type = !b3}> { talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "EnumOff::e", referenced_symbol = @e, semantic_type = !e3}> {} } talos.sv.expression.integer_literal <{constant_value = "3'b101", node_id = 12 : i64, semantic_type = !b3}> {} } }
            talos.sv.constraint.expression <{is_soft = false, node_id = 13 : i64}> { talos.sv.expression.binary_op <{node_id = 14 : i64, operator_kind = 9 : i32, semantic_type = !b1}> { talos.sv.expression.conversion <{node_id = 15 : i64, semantic_type = !b65}> { talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "EnumOff::w65", referenced_symbol = @w65, semantic_type = !e65}> {} } talos.sv.expression.integer_literal <{constant_value = "65'h7", node_id = 17 : i64, semantic_type = !b65}> {} } }
            talos.sv.constraint.expression <{is_soft = false, node_id = 18 : i64}> { talos.sv.expression.binary_op <{node_id = 19 : i64, operator_kind = 9 : i32, semantic_type = !b1}> { talos.sv.expression.conversion <{node_id = 20 : i64, semantic_type = !b130}> { talos.sv.expression.named_value <{node_id = 21 : i64, referenced_path = "EnumOff::w130", referenced_symbol = @w130, semantic_type = !e130}> {} } talos.sv.expression.integer_literal <{constant_value = "130'h9", node_id = 22 : i64, semantic_type = !b130}> {} } }
          }
        }
      }
      talos.sv.type.class_type @F <{bitstream_width = 3 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "EnumFixed", node_id = 23 : i64, semantic_type = !F}> {
        talos.sv.symbol.class_property @fe <{name = "e", node_id = 24 : i64, rand_mode = 1 : i32, semantic_type = !e3}> {}
        talos.sv.symbol.constraint_block @fc <{name = "c", node_id = 25 : i64}> {
          talos.sv.constraint.list <{item_count = 1 : i64, node_id = 26 : i64}> { talos.sv.constraint.expression <{is_soft = false, node_id = 27 : i64}> { talos.sv.expression.binary_op <{node_id = 28 : i64, operator_kind = 9 : i32, semantic_type = !b1}> { talos.sv.expression.conversion <{node_id = 29 : i64, semantic_type = !b3}> { talos.sv.expression.named_value <{node_id = 30 : i64, referenced_path = "EnumFixed::e", referenced_symbol = @fe, semantic_type = !e3}> {} } talos.sv.expression.integer_literal <{constant_value = "3'b101", node_id = 31 : i64, semantic_type = !b3}> {} } } }
        }
      }
    }
    talos.sv.symbol.instance @t <{node_id = 32 : i64}> {
      talos.sv.symbol.instance_body @tb <{name = "top", node_id = 33 : i64}> {
        talos.sv.symbol.variable @a <{hierarchical_name = "top.a", lifetime = 1 : i32, node_id = 35 : i64, semantic_type = !O}> { talos.sv.expression.new_class <{is_super_class = false, node_id = 36 : i64, semantic_type = !O}> {} }
        talos.sv.symbol.variable @b <{hierarchical_name = "top.b", lifetime = 1 : i32, node_id = 37 : i64, semantic_type = !F}> { talos.sv.expression.new_class <{is_super_class = false, node_id = 38 : i64, semantic_type = !F}> {} }
        talos.sv.symbol.procedural_block @init <{hierarchical_name = "top", node_id = 39 : i64, procedure_kind = 0 : i32}> {
          talos.sv.statement.list <{node_id = 40 : i64}> {
            talos.sv.statement.expression_statement <{node_id = 43 : i64}> { talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "rand_mode", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 44 : i64, semantic_type = !talos.void, subroutine_kind = 0 : i32}> { talos.sv.expression.member_access <{node_id = 45 : i64, referenced_path = "EnumOff::e", referenced_symbol = @e, semantic_type = !e3}> { talos.sv.expression.named_value <{node_id = 46 : i64, referenced_path = "top.a", referenced_symbol = @a, semantic_type = !O}> {} } talos.sv.expression.integer_literal <{constant_value = "0", node_id = 47 : i64, semantic_type = !i32}> {} } }
            talos.sv.statement.expression_statement <{node_id = 48 : i64}> { talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "rand_mode", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 49 : i64, semantic_type = !talos.void, subroutine_kind = 0 : i32}> { talos.sv.expression.member_access <{node_id = 50 : i64, referenced_path = "EnumOff::w65", referenced_symbol = @w65, semantic_type = !e65}> { talos.sv.expression.named_value <{node_id = 51 : i64, referenced_path = "top.a", referenced_symbol = @a, semantic_type = !O}> {} } talos.sv.expression.integer_literal <{constant_value = "0", node_id = 52 : i64, semantic_type = !i32}> {} } }
            talos.sv.statement.expression_statement <{node_id = 53 : i64}> { talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "rand_mode", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 54 : i64, semantic_type = !talos.void, subroutine_kind = 0 : i32}> { talos.sv.expression.member_access <{node_id = 55 : i64, referenced_path = "EnumOff::w130", referenced_symbol = @w130, semantic_type = !e130}> { talos.sv.expression.named_value <{node_id = 56 : i64, referenced_path = "top.a", referenced_symbol = @a, semantic_type = !O}> {} } talos.sv.expression.integer_literal <{constant_value = "0", node_id = 57 : i64, semantic_type = !i32}> {} } }
            talos.sv.statement.expression_statement <{node_id = 58 : i64}> { talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "randomize", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, is_void_casted, node_id = 59 : i64, semantic_type = !i32, subroutine_kind = 0 : i32}> { talos.sv.expression.named_value <{node_id = 60 : i64, referenced_path = "top.a", referenced_symbol = @a, semantic_type = !O}> {} } }
            talos.sv.statement.expression_statement <{node_id = 61 : i64}> { talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "rand_mode", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, is_void_casted, node_id = 62 : i64, semantic_type = !i32, subroutine_kind = 0 : i32}> { talos.sv.expression.member_access <{node_id = 63 : i64, referenced_path = "EnumFixed::e", referenced_symbol = @fe, semantic_type = !e3}> { talos.sv.expression.named_value <{node_id = 64 : i64, referenced_path = "top.b", referenced_symbol = @b, semantic_type = !F}> {} } } }
            talos.sv.statement.expression_statement <{node_id = 65 : i64}> {
              // expected-warning @below {{these constraints cannot all hold}}
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "randomize", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, is_void_casted, node_id = 66 : i64, semantic_type = !i32, subroutine_kind = 0 : i32}> { talos.sv.expression.named_value <{node_id = 67 : i64, referenced_path = "top.b", referenced_symbol = @b, semantic_type = !F}> {} }
            }
          }
        }
      }
    }
  }
}
