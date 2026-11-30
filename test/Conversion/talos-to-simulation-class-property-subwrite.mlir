// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2017 8.3 makes a class property a variable of the object, so one
// member of a structure property (7.2) or one element of an array property
// (7.4.6) is an assignment target like any other variable's part. The object's
// storage is managed and exposes no stable interior reference, so writing one
// part of an aggregate property reads the whole property, replaces the named
// element, and stores it back — the treatment a queue or dynamic-array element
// already gets.

module {
  talos.sv.symbol.definition @s0.class_property_subwrite <{definition_kind = 0 : i32, hierarchical_name = "class_property_subwrite", name = "class_property_subwrite", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.class_property_subwrite <{hierarchical_name = "class_property_subwrite", is_uninstantiated = false, name = "class_property_subwrite", node_id = 3 : i64, referenced_path = "class_property_subwrite", referenced_symbol = @s0.class_property_subwrite}> {
      talos.sv.symbol.instance_body @s4.class_property_subwrite <{hierarchical_name = "class_property_subwrite", name = "class_property_subwrite", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.type.type_alias @s5.pair_t <{hierarchical_name = "class_property_subwrite.pair_t", name = "pair_t", node_id = 5 : i64, semantic_type = !talos.source_aggregate<"class_property_subwrite", false, false, false, false, false, false, 0, 64, 64, 0, [{name = "fst", ordinal = 0 : i32, packed_offset = 0 : i64, type = !talos.integral<32, true, false, 31 : 0, int>}, {name = "snd", ordinal = 1 : i32, packed_offset = 0 : i64, type = !talos.integral<32, true, false, 31 : 0, int>}]>}> {
        }
        talos.sv.type.class_type @s6.Cls <{bitstream_width = 128 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "class_property_subwrite.Cls", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "Cls", node_id = 6 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.class_property_subwrite::@s6.Cls>, this_variable_path = "class_property_subwrite.Cls::this", this_variable_symbol = @s1.$root::@s3.class_property_subwrite::@s4.class_property_subwrite::@s6.Cls::@s23.this}> {
          talos.sv.symbol.class_property @s7.p <{hierarchical_name = "class_property_subwrite.Cls::p", name = "p", node_id = 7 : i64, semantic_type = !talos.source_aggregate<"class_property_subwrite", false, false, false, false, false, false, 0, 64, 64, 0, [{name = "fst", ordinal = 0 : i32, packed_offset = 0 : i64, type = !talos.integral<32, true, false, 31 : 0, int>}, {name = "snd", ordinal = 1 : i32, packed_offset = 0 : i64, type = !talos.integral<32, true, false, 31 : 0, int>}]>}> {
          }
          talos.sv.symbol.class_property @s8.arr <{hierarchical_name = "class_property_subwrite.Cls::arr", name = "arr", node_id = 8 : i64, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.integral<32, true, false, 31 : 0, int>>}> {
          }
          talos.sv.symbol.subroutine @s9.randomize <{hierarchical_name = "class_property_subwrite.Cls::randomize", is_builtin, is_declared_virtual, is_randomize, is_virtual, name = "randomize", node_id = 9 : i64, semantic_type = !talos.subroutine<() -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 10 : i64}> {
            }
          }
          talos.sv.symbol.subroutine @s10.pre_randomize <{hierarchical_name = "class_property_subwrite.Cls::pre_randomize", is_builtin, name = "pre_randomize", node_id = 11 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 12 : i64}> {
            }
          }
          talos.sv.symbol.subroutine @s11.post_randomize <{hierarchical_name = "class_property_subwrite.Cls::post_randomize", is_builtin, name = "post_randomize", node_id = 13 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 14 : i64}> {
            }
          }
          talos.sv.symbol.subroutine @s12.get_randstate <{hierarchical_name = "class_property_subwrite.Cls::get_randstate", is_builtin, name = "get_randstate", node_id = 15 : i64, semantic_type = !talos.subroutine<() -> !talos.string, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 16 : i64}> {
            }
          }
          talos.sv.symbol.subroutine @s13.set_randstate <{hierarchical_name = "class_property_subwrite.Cls::set_randstate", is_builtin, name = "set_randstate", node_id = 17 : i64, semantic_type = !talos.subroutine<(!talos.string) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 18 : i64}> {
            }
            talos.sv.symbol.formal_argument @s14.state <{direction = 0 : i32, hierarchical_name = "class_property_subwrite.Cls::set_randstate.state", name = "state", node_id = 19 : i64, semantic_type = !talos.string}> {
            }
          }
          talos.sv.symbol.subroutine @s15.srandom <{hierarchical_name = "class_property_subwrite.Cls::srandom", is_builtin, name = "srandom", node_id = 20 : i64, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 21 : i64}> {
            }
            talos.sv.symbol.formal_argument @s16.seed <{direction = 0 : i32, hierarchical_name = "class_property_subwrite.Cls::srandom.seed", name = "seed", node_id = 22 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
            }
          }
          talos.sv.symbol.subroutine @s17.rand_mode <{hierarchical_name = "class_property_subwrite.Cls::rand_mode", is_builtin, name = "rand_mode", node_id = 23 : i64, semantic_type = !talos.subroutine<(!talos.integral<1, false, false, 0 : 0, bit>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 24 : i64}> {
            }
            talos.sv.symbol.formal_argument @s18.on_ff <{direction = 0 : i32, hierarchical_name = "class_property_subwrite.Cls::rand_mode.on_ff", name = "on_ff", node_id = 25 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
            }
          }
          talos.sv.symbol.subroutine @s19.constraint_mode <{hierarchical_name = "class_property_subwrite.Cls::constraint_mode", is_builtin, name = "constraint_mode", node_id = 26 : i64, semantic_type = !talos.subroutine<(!talos.integral<1, false, false, 0 : 0, bit>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 27 : i64}> {
            }
            talos.sv.symbol.formal_argument @s20.on_ff <{direction = 0 : i32, hierarchical_name = "class_property_subwrite.Cls::constraint_mode.on_ff", name = "on_ff", node_id = 28 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
            }
          }
          talos.sv.symbol.variable @s23.this <{hierarchical_name = "class_property_subwrite.Cls::this", is_compiler_generated, is_const, name = "this", node_id = 47 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.class_property_subwrite::@s6.Cls>}> {
          }
        }
        talos.sv.symbol.variable @s21.c <{hierarchical_name = "class_property_subwrite.c", lifetime = 1 : i32, name = "c", node_id = 29 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.class_property_subwrite::@s6.Cls>}> {
          talos.sv.expression.new_class <{is_super_class = false, node_id = 30 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.class_property_subwrite::@s6.Cls>}> attributes {is_signed = false} {
          }
        }
        talos.sv.symbol.procedural_block @s22 <{hierarchical_name = "class_property_subwrite", node_id = 31 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 32 : i64}> {
            talos.sv.statement.list <{node_id = 33 : i64}> {
              talos.sv.statement.expression_statement <{node_id = 34 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 35 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  talos.sv.expression.member_access <{node_id = 36 : i64, referenced_path = "class_property_subwrite.fst", referenced_symbol = @s1.$root::@s3.class_property_subwrite::@s4.class_property_subwrite::@s24::@s25.fst, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {field_ordinal = 0 : i64, is_signed = true, member_name = "fst", packed_offset = 0 : i64} {
                    talos.sv.expression.member_access <{node_id = 37 : i64, referenced_path = "class_property_subwrite.Cls::p", referenced_symbol = @s1.$root::@s3.class_property_subwrite::@s4.class_property_subwrite::@s6.Cls::@s7.p, semantic_type = !talos.source_aggregate<"class_property_subwrite", false, false, false, false, false, false, 0, 64, 64, 0, [{name = "fst", ordinal = 0 : i32, packed_offset = 0 : i64, type = !talos.integral<32, true, false, 31 : 0, int>}, {name = "snd", ordinal = 1 : i32, packed_offset = 0 : i64, type = !talos.integral<32, true, false, 31 : 0, int>}]>}> attributes {is_signed = false, member_name = "p"} {
                      talos.sv.expression.named_value <{node_id = 38 : i64, referenced_path = "class_property_subwrite.c", referenced_symbol = @s1.$root::@s3.class_property_subwrite::@s4.class_property_subwrite::@s21.c, semantic_type = !talos.class_handle<@s1.$root::@s4.class_property_subwrite::@s6.Cls>}> attributes {is_signed = false} {
                      }
                    }
                  }
                  talos.sv.expression.integer_literal <{constant_value = "5", is_declared_unsized = true, node_id = 39 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 40 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 41 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  talos.sv.expression.element_select <{node_id = 42 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                    talos.sv.expression.member_access <{node_id = 43 : i64, referenced_path = "class_property_subwrite.Cls::arr", referenced_symbol = @s1.$root::@s3.class_property_subwrite::@s4.class_property_subwrite::@s6.Cls::@s8.arr, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.integral<32, true, false, 31 : 0, int>>}> attributes {is_signed = false, member_name = "arr"} {
                      talos.sv.expression.named_value <{node_id = 44 : i64, referenced_path = "class_property_subwrite.c", referenced_symbol = @s1.$root::@s3.class_property_subwrite::@s4.class_property_subwrite::@s21.c, semantic_type = !talos.class_handle<@s1.$root::@s4.class_property_subwrite::@s6.Cls>}> attributes {is_signed = false} {
                      }
                    }
                    talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 45 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                    }
                  }
                  talos.sv.expression.integer_literal <{constant_value = "7", is_declared_unsized = true, node_id = 46 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  }
                }
              }
            }
          }
        }
        talos.sv.type.unpacked_struct_type @s24 <{hierarchical_name = "class_property_subwrite", node_id = 48 : i64, semantic_type = !talos.source_aggregate<"class_property_subwrite", false, false, false, false, false, false, 0, 64, 64, 0, [{name = "fst", ordinal = 0 : i32, packed_offset = 0 : i64, type = !talos.integral<32, true, false, 31 : 0, int>}, {name = "snd", ordinal = 1 : i32, packed_offset = 0 : i64, type = !talos.integral<32, true, false, 31 : 0, int>}]>}> {
          talos.sv.symbol.field @s25.fst <{bit_offset = 0 : i64, field_index = 0 : i64, hierarchical_name = "class_property_subwrite.fst", name = "fst", node_id = 49 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
          }
          talos.sv.symbol.field @s26.snd <{bit_offset = 32 : i64, field_index = 1 : i64, hierarchical_name = "class_property_subwrite.snd", name = "snd", node_id = 50 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
          }
        }
      }
    }
  }
}

// CHECK-LABEL: simulation.func private @unit_0
// `c.p.fst = 5` rebuilds the struct property around its first member.
// CHECK:      %[[FIELD:.*]] = simulation.class.field_ref {{.*}}@{{.*}}p
// CHECK:      %[[STRUCT:.*]] = simulation.managed.load %[[FIELD]]
// CHECK:      %[[UPDATED:.*]] = simulation.aggregate.insert {{.*}} into %[[STRUCT]][0]
// CHECK:      simulation.managed.store %[[UPDATED]] to %[[FIELD]]
// `c.arr[1] = 7` rebuilds the array property around its second element.
// CHECK:      %[[ELEMENT:.*]] = simulation.class.field_ref {{.*}}@{{.*}}arr
// CHECK:      %[[ARRAY:.*]] = simulation.managed.load %[[ELEMENT]]
// CHECK:      %[[WRITTEN:.*]] = simulation.aggregate.insert {{.*}} into %[[ARRAY]][1]
// CHECK:      simulation.managed.store %[[WRITTEN]] to %[[ELEMENT]]
