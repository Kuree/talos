// RUN: talos-opt %s --talos-sim-prepare | FileCheck %s

// IEEE 1800-2017 18.5.11: a static constraint block has one mode state shared
// by every instance.  Section 18.5.14.1: surviving base constraints have
// lower soft priority than derived constraints.  A derived override replaces
// the base body while retaining the effective block's stable mode identity.

module {
  talos.sv.symbol.definition @s0.top <{
    definition_kind = 0 : i32, hierarchical_name = "top", name = "top",
    node_id = 0 : i64
  }> {}
  talos.sv.symbol.root @s1.$root <{
    hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64
  }> {
    talos.sv.symbol.compilation_unit @s2 <{
      hierarchical_name = "$unit", node_id = 2 : i64
    }> {
      talos.sv.type.class_type @s3.B <{
        bitstream_width = 32 : i64, declared_interfaces = [],
        generic_parameter_paths = [], generic_parameter_symbols = [],
        has_base_constructor_call = false, has_cycles = false,
        hierarchical_name = "B", implemented_interfaces = [],
        is_abstract = false, is_final = false, is_interface = false,
        is_uninstantiated = false, name = "B", node_id = 3 : i64,
        semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.B>
      }> {
        talos.sv.symbol.class_property @s4.x <{
          hierarchical_name = "B::x", name = "x", node_id = 4 : i64,
          rand_mode = 1 : i32,
          semantic_type = !talos.integral<32, true, false, 31 : 0, int>
        }> {}
        talos.sv.symbol.constraint_block @s5.a <{
          hierarchical_name = "B::a", name = "a", node_id = 5 : i64
        }> {
          talos.sv.constraint.list <{
            item_count = 1 : i64, node_id = 6 : i64
          }> {
            talos.sv.constraint.expression <{
              is_soft = true, node_id = 7 : i64
            }> {
              talos.sv.expression.binary_op <{
                node_id = 8 : i64, operator_kind = 14 : i32,
                semantic_type = !talos.integral<1, false, false, 0 : 0, bit>
              }> {
                talos.sv.expression.named_value <{
                  node_id = 9 : i64, referenced_path = "B::x",
                  referenced_symbol = @s1.$root::@s2::@s3.B::@s4.x,
                  semantic_type = !talos.integral<32, true, false, 31 : 0, int>
                }> {}
                talos.sv.expression.integer_literal <{
                  constant_value = "0", node_id = 10 : i64,
                  semantic_type = !talos.integral<32, true, false, 31 : 0, int>
                }> {}
              }
            }
          }
        }
        talos.sv.symbol.constraint_block @s6.shared <{
          hierarchical_name = "B::shared", is_static, name = "shared",
          node_id = 11 : i64
        }> {
          talos.sv.constraint.list <{
            item_count = 1 : i64, node_id = 12 : i64
          }> {
            talos.sv.constraint.expression <{
              is_soft = true, node_id = 13 : i64
            }> {
              talos.sv.expression.binary_op <{
                node_id = 14 : i64, operator_kind = 16 : i32,
                semantic_type = !talos.integral<1, false, false, 0 : 0, bit>
              }> {
                talos.sv.expression.named_value <{
                  node_id = 15 : i64, referenced_path = "B::x",
                  referenced_symbol = @s1.$root::@s2::@s3.B::@s4.x,
                  semantic_type = !talos.integral<32, true, false, 31 : 0, int>
                }> {}
                talos.sv.expression.integer_literal <{
                  constant_value = "10", node_id = 16 : i64,
                  semantic_type = !talos.integral<32, true, false, 31 : 0, int>
                }> {}
              }
            }
          }
        }
      }
      talos.sv.type.class_type @s7.D <{
        base_class = !talos.class_handle<@s1.$root::@s2::@s3.B>,
        bitstream_width = 64 : i64, declared_interfaces = [],
        generic_parameter_paths = [], generic_parameter_symbols = [],
        has_base_constructor_call = false, has_cycles = false,
        hierarchical_name = "D", implemented_interfaces = [],
        is_abstract = false, is_final = false, is_interface = false,
        is_uninstantiated = false, name = "D", node_id = 17 : i64,
        semantic_type = !talos.class_handle<@s1.$root::@s2::@s7.D>
      }> {
        talos.sv.symbol.class_property @s8.y <{
          hierarchical_name = "D::y", name = "y", node_id = 18 : i64,
          rand_mode = 1 : i32,
          semantic_type = !talos.integral<32, true, false, 31 : 0, int>
        }> {}
        talos.sv.symbol.constraint_block @s9.a <{
          hierarchical_name = "D::a", name = "a", node_id = 19 : i64
        }> {
          talos.sv.constraint.list <{
            item_count = 1 : i64, node_id = 20 : i64
          }> {
            talos.sv.constraint.expression <{
              is_soft = true, node_id = 21 : i64
            }> {
              talos.sv.expression.binary_op <{
                node_id = 22 : i64, operator_kind = 16 : i32,
                semantic_type = !talos.integral<1, false, false, 0 : 0, bit>
              }> {
                talos.sv.expression.named_value <{
                  node_id = 23 : i64, referenced_path = "B::x",
                  referenced_symbol = @s1.$root::@s2::@s3.B::@s4.x,
                  semantic_type = !talos.integral<32, true, false, 31 : 0, int>
                }> {}
                talos.sv.expression.integer_literal <{
                  constant_value = "9", node_id = 24 : i64,
                  semantic_type = !talos.integral<32, true, false, 31 : 0, int>
                }> {}
              }
            }
          }
        }
        talos.sv.symbol.constraint_block @s10.z <{
          hierarchical_name = "D::z", name = "z", node_id = 25 : i64
        }> {
          talos.sv.constraint.list <{
            item_count = 1 : i64, node_id = 26 : i64
          }> {
            talos.sv.constraint.expression <{
              is_soft = true, node_id = 27 : i64
            }> {
              talos.sv.expression.binary_op <{
                node_id = 28 : i64, operator_kind = 14 : i32,
                semantic_type = !talos.integral<1, false, false, 0 : 0, bit>
              }> {
                talos.sv.expression.named_value <{
                  node_id = 29 : i64, referenced_path = "D::y",
                  referenced_symbol = @s1.$root::@s2::@s7.D::@s8.y,
                  semantic_type = !talos.integral<32, true, false, 31 : 0, int>
                }> {}
                talos.sv.expression.named_value <{
                  node_id = 30 : i64, referenced_path = "B::x",
                  referenced_symbol = @s1.$root::@s2::@s3.B::@s4.x,
                  semantic_type = !talos.integral<32, true, false, 31 : 0, int>
                }> {}
              }
            }
          }
        }
      }
      // Four-state symbolic values are deliberately not represented by the
      // current one-plane template IR.  The whole class must remain on the
      // legacy path without emitting a diagnostic or a partial template.
      talos.sv.type.class_type @s11.F <{
        bitstream_width = 1 : i64, declared_interfaces = [],
        generic_parameter_paths = [], generic_parameter_symbols = [],
        has_base_constructor_call = false, has_cycles = false,
        hierarchical_name = "F", implemented_interfaces = [],
        is_abstract = false, is_final = false, is_interface = false,
        is_uninstantiated = false, name = "F", node_id = 31 : i64,
        semantic_type = !talos.class_handle<@s1.$root::@s2::@s11.F>
      }> {
        talos.sv.symbol.class_property @s12.flag <{
          hierarchical_name = "F::flag", name = "flag", node_id = 32 : i64,
          rand_mode = 1 : i32,
          semantic_type = !talos.integral<1, false, true, 0 : 0, logic>
        }> {}
        talos.sv.symbol.constraint_block @s13.known <{
          hierarchical_name = "F::known", name = "known", node_id = 33 : i64
        }> {
          talos.sv.constraint.list <{
            item_count = 1 : i64, node_id = 34 : i64
          }> {
            talos.sv.constraint.expression <{
              is_soft = false, node_id = 35 : i64
            }> {
              talos.sv.expression.named_value <{
                node_id = 36 : i64, referenced_path = "F::flag",
                referenced_symbol = @s1.$root::@s2::@s11.F::@s12.flag,
                semantic_type = !talos.integral<1, false, true, 0 : 0, logic>
              }> {}
            }
          }
        }
      }
      // IEEE 1800-2017 11.8.1/11.8.2: an unsigned operand makes the
      // relational common type unsigned, including extension of its peer.
      talos.sv.type.class_type @s14.M <{
        bitstream_width = 40 : i64, declared_interfaces = [],
        generic_parameter_paths = [], generic_parameter_symbols = [],
        has_base_constructor_call = false, has_cycles = false,
        hierarchical_name = "M", implemented_interfaces = [],
        is_abstract = false, is_final = false, is_interface = false,
        is_uninstantiated = false, name = "M", node_id = 37 : i64,
        semantic_type = !talos.class_handle<@s1.$root::@s2::@s14.M>
      }> {
        talos.sv.symbol.class_property @s15.a <{
          hierarchical_name = "M::a", name = "a", node_id = 38 : i64,
          rand_mode = 1 : i32,
          semantic_type = !talos.integral<8, true, false, 7 : 0, byte>
        }> {}
        talos.sv.symbol.class_property @s16.b <{
          hierarchical_name = "M::b", name = "b", node_id = 39 : i64,
          rand_mode = 1 : i32,
          semantic_type = !talos.integral<32, false, false, 31 : 0, int>
        }> {}
        talos.sv.symbol.constraint_block @s17.mixed <{
          hierarchical_name = "M::mixed", name = "mixed", node_id = 40 : i64
        }> {
          talos.sv.constraint.list <{
            item_count = 1 : i64, node_id = 41 : i64
          }> {
            talos.sv.constraint.expression <{
              is_soft = false, node_id = 42 : i64
            }> {
              talos.sv.expression.binary_op <{
                node_id = 43 : i64, operator_kind = 16 : i32,
                semantic_type = !talos.integral<1, false, false, 0 : 0, bit>
              }> {
                talos.sv.expression.conversion <{
                  node_id = 44 : i64,
                  semantic_type = !talos.integral<32, false, false, 31 : 0, int>
                }> attributes {zero_extends} {
                  talos.sv.expression.named_value <{
                    node_id = 45 : i64, referenced_path = "M::a",
                    referenced_symbol = @s1.$root::@s2::@s14.M::@s15.a,
                    semantic_type = !talos.integral<8, true, false, 7 : 0, byte>
                  }> {}
                }
                talos.sv.expression.named_value <{
                  node_id = 46 : i64, referenced_path = "M::b",
                  referenced_symbol = @s1.$root::@s2::@s14.M::@s16.b,
                  semantic_type = !talos.integral<32, false, false, 31 : 0, int>
                }> {}
              }
            }
          }
        }
      }
    }
  }
}

// CHECK: simulation.class.decl @[[BASE:[A-Za-z0-9_.$]+]] id 1
// CHECK-SAME: random_constraint_template = @[[BASE_TEMPLATE:[A-Za-z0-9_.$]+]]
// CHECK: simulation.class.decl @[[DERIVED:[A-Za-z0-9_.$]+]] id 2 extends @[[BASE]]
// CHECK-SAME: random_constraint_template = @[[DERIVED_TEMPLATE:[A-Za-z0-9_.$]+]]
// CHECK: simulation.class.decl @[[FOUR_STATE:[A-Za-z0-9_.$]+]] id 3 <{
// CHECK-NOT: random_constraint_template
// CHECK: simulation.class.field {{.*}} of @[[FOUR_STATE]]
// CHECK: simulation.class.decl @[[MIXED:[A-Za-z0-9_.$]+]] id 4 <{
// CHECK-SAME: random_constraint_template = @[[MIXED_TEMPLATE:[A-Za-z0-9_.$]+]]
// CHECK: simulation.storage.decl [[STATIC_MODE:[0-9]+]] {{.*}} : i64 design hierarchy "B::shared.__talos_constraint_mode"

// CHECK: simulation.random.constraint_template @[[BASE_TEMPLATE]] of @[[BASE]]
// CHECK-SAME: constraint_blocks = [#simulation.random_constraint_block_reference<kind = object_block, index = 0 : i32>, #simulation.random_constraint_block_reference<kind = storage, storage = [[STATIC_MODE]] : i64>]
// CHECK: simulation.random.soft_constraint %{{.*}} block 0 priority 0
// CHECK: simulation.random.soft_constraint %{{.*}} block 1 priority 1

// CHECK: simulation.random.constraint_template @[[DERIVED_TEMPLATE]] of @[[DERIVED]]
// CHECK-SAME: constraint_blocks = [#simulation.random_constraint_block_reference<kind = object_block, index = 0 : i32>, #simulation.random_constraint_block_reference<kind = storage, storage = [[STATIC_MODE]] : i64>, #simulation.random_constraint_block_reference<kind = object_block, index = 2 : i32>]
// CHECK-SAME: references = [#simulation.random_value_reference<kind = object_field, target = @{{[^,]+}}, low = 0, width = 32>, #simulation.random_value_reference<kind = object_field, target = @{{[^,]+}}, low = 0, width = 32>]
// CHECK: %[[BASE_X:.*]] = simulation.random.constraint_value 0 : i32
// CHECK: %[[TEN:.*]] = arith.constant 10 : i32
// CHECK: %[[BASE_STATIC:.*]] = arith.cmpi slt, %[[BASE_X]], %[[TEN]] : i32
// CHECK: simulation.random.soft_constraint %[[BASE_STATIC]] block 1 priority 0
// Every read of x shares one template value.
// CHECK-NOT: simulation.random.constraint_value 0
// CHECK: %[[NINE:.*]] = arith.constant 9 : i32
// CHECK: %[[DERIVED_OVERRIDE:.*]] = arith.cmpi slt, %[[BASE_X]], %[[NINE]] : i32
// CHECK: simulation.random.soft_constraint %[[DERIVED_OVERRIDE]] block 0 priority 1
// CHECK: %[[Y:.*]] = simulation.random.constraint_value 1 : i32
// CHECK: %[[DERIVED_LOCAL:.*]] = arith.cmpi sgt, %[[Y]], %[[BASE_X]] : i32
// CHECK: simulation.random.soft_constraint %[[DERIVED_LOCAL]] block 2 priority 2
// CHECK-NOT: simulation.random.soft_constraint {{.*}} priority 3
// CHECK: simulation.random.constraint_template @[[MIXED_TEMPLATE]] of @[[MIXED]]
// CHECK: %[[SIGNED_BYTE:.*]] = simulation.random.constraint_value 0 : i8
// CHECK: %[[UNSIGNED_WIDE:.*]] = arith.extui %[[SIGNED_BYTE]] : i8 to i32
// CHECK: %[[UNSIGNED_INT:.*]] = simulation.random.constraint_value 1 : i32
// CHECK: %[[MIXED_LESS:.*]] = arith.cmpi ult, %[[UNSIGNED_WIDE]], %[[UNSIGNED_INT]] : i32
// CHECK: simulation.random.hard_constraint %[[MIXED_LESS]] block 0
// CHECK: simulation.code_unit.decl
