// RUN: talos-opt %s --talos-sim-prepare=optimize-input-nets=true | FileCheck %s

// The same as talos-to-simulation-port-group-types.mlir with two states. There a
// port that is declared as a wire can be a variable as well.

// CHECK-DAG: simulation.net.decl [[BIT:[0-9]+]] {{.*}}hierarchy "top.f1"
// CHECK-DAG: simulation.net.decl [[BYTE:[0-9]+]] {{.*}}hierarchy "top.f8"
// CHECK-DAG: simulation.net.decl [[WORD:[0-9]+]] {{.*}}hierarchy "top.f65"
// CHECK-DAG: simulation.net.decl [[WIDE:[0-9]+]] {{.*}}hierarchy "top.f144"
// CHECK-DAG: simulation.net.decl [[RECORD:[0-9]+]] {{.*}}hierarchy "top.fr"
// CHECK-DAG: simulation.net.decl [[UNION:[0-9]+]] {{.*}}hierarchy "top.fu"
// CHECK-DAG: simulation.net.decl [[ARRAY:[0-9]+]] {{.*}}hierarchy "top.fa"
// CHECK-DAG: simulation.net.decl [[LIST:[0-9]+]] {{.*}}hierarchy "top.fl"
// CHECK-DAG: simulation.port.decl {{.*}}source [[BIT]] net = true {{.*}}hierarchy "top.free_bit.p"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "top.kept_bit.p"
// CHECK-DAG: simulation.port.decl {{.*}}source [[BYTE]] net = true {{.*}}hierarchy "top.free_byte.p"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "top.kept_byte.p"
// CHECK-DAG: simulation.port.decl {{.*}}source [[WORD]] net = true {{.*}}hierarchy "top.free_word.p"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "top.kept_word.p"
// CHECK-DAG: simulation.port.decl {{.*}}source [[WIDE]] net = true {{.*}}hierarchy "top.free_wide.p"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "top.kept_wide.p"
// CHECK-DAG: simulation.port.decl {{.*}}source [[RECORD]] net = true {{.*}}hierarchy "top.free_record.p"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "top.kept_record.p"
// CHECK-DAG: simulation.port.decl {{.*}}source [[UNION]] net = true {{.*}}hierarchy "top.free_union.p"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "top.kept_union.p"
// CHECK-DAG: simulation.port.decl {{.*}}source [[ARRAY]] net = true {{.*}}hierarchy "top.free_array.p"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "top.kept_array.p"
// CHECK-DAG: simulation.port.decl {{.*}}source [[LIST]] net = true {{.*}}hierarchy "top.free_list.p"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "top.kept_list.p"
// CHECK-DAG: simulation.port.decl {{.*}}net = false {{.*}}hierarchy "top.free_wire.p"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "top.kept_wire.p"

module attributes {native.two_state} {
  talos.sv.symbol.definition @s0.arrays <{definition_kind = 0 : i32, hierarchical_name = "arrays", name = "arrays", node_id = 0 : i64}> {
  }
  talos.sv.symbol.definition @s1.bits <{definition_kind = 0 : i32, hierarchical_name = "bits", name = "bits", node_id = 1 : i64}> {
  }
  talos.sv.symbol.definition @s2.bytes <{definition_kind = 0 : i32, hierarchical_name = "bytes", name = "bytes", node_id = 2 : i64}> {
  }
  talos.sv.symbol.definition @s3.lists <{definition_kind = 0 : i32, hierarchical_name = "lists", name = "lists", node_id = 3 : i64}> {
  }
  talos.sv.symbol.definition @s4.records <{definition_kind = 0 : i32, hierarchical_name = "records", name = "records", node_id = 4 : i64}> {
  }
  talos.sv.symbol.definition @s5.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 5 : i64}> {
  }
  talos.sv.symbol.definition @s6.unions <{definition_kind = 0 : i32, hierarchical_name = "unions", name = "unions", node_id = 6 : i64}> {
  }
  talos.sv.symbol.definition @s7.wide <{definition_kind = 0 : i32, hierarchical_name = "wide", name = "wide", node_id = 7 : i64}> {
  }
  talos.sv.symbol.definition @s8.wires <{definition_kind = 0 : i32, hierarchical_name = "wires", name = "wires", node_id = 8 : i64}> {
  }
  talos.sv.symbol.definition @s9.words <{definition_kind = 0 : i32, hierarchical_name = "words", name = "words", node_id = 9 : i64}> {
  }
  talos.sv.symbol.root @s10.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 10 : i64}> {
    talos.sv.symbol.compilation_unit @s11 <{hierarchical_name = "$unit", node_id = 11 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
      talos.sv.type.type_alias @s12.packed_t <{hierarchical_name = "packed_t", name = "packed_t", node_id = 12 : i64, semantic_type = !talos.source_aggregate<"$unit", true, false, false, false, false, false, 101, 101, 101, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 98 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<97 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}]>}> {
      }
      talos.sv.type.type_alias @s13.union_t <{hierarchical_name = "union_t", name = "union_t", node_id = 13 : i64, semantic_type = !talos.source_aggregate<"$unit", true, true, false, false, false, false, 8, 8, 8, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}]>}> {
      }
      talos.sv.type.packed_struct_type @s106 <{hierarchical_name = "$unit", node_id = 197 : i64, semantic_type = !talos.source_aggregate<"$unit", true, false, false, false, false, false, 101, 101, 101, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 98 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<97 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}]>}> {
        talos.sv.symbol.field @s107.a <{bit_offset = 98 : i64, field_index = 0 : i64, hierarchical_name = ".a", name = "a", node_id = 198 : i64, semantic_type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}> {
        }
        talos.sv.symbol.field @s108.b <{bit_offset = 0 : i64, field_index = 1 : i64, hierarchical_name = ".b", name = "b", node_id = 199 : i64, semantic_type = !talos.ranged_packed_array<97 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}> {
        }
      }
    }
    talos.sv.symbol.instance @s14.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 14 : i64, referenced_path = "top", referenced_symbol = @s5.top}> {
      talos.sv.symbol.instance_body @s15.top <{hierarchical_name = "top", name = "top", node_id = 15 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.net @s16.f1 <{hierarchical_name = "top.f1", is_implicit = false, name = "f1", net_kind = 1 : i32, node_id = 16 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, logic>}> {
        }
        talos.sv.symbol.instance @s17.free_bit <{hierarchical_name = "top.free_bit", is_uninstantiated = false, name = "free_bit", node_id = 17 : i64, referenced_path = "bits", referenced_symbol = @s1.bits}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "p", formal_ordinal = 0 : i64, formal_path = "top.free_bit.p", formal_symbol = @s10.$root::@s14.top::@s15.top::@s17.free_bit::@s18.bits::@s19.p, formal_type = !talos.integral<1, false, false, 0 : 0, logic>, internal_path = "top.free_bit.p", internal_symbol = @s10.$root::@s14.top::@s15.top::@s17.free_bit::@s18.bits::@s20.p, is_ansi = true, is_net = true, node_id = 18 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {
          } {
            talos.sv.expression.named_value <{node_id = 19 : i64, referenced_path = "top.f1", referenced_symbol = @s10.$root::@s14.top::@s15.top::@s16.f1, semantic_type = !talos.integral<1, false, false, 0 : 0, logic>}> attributes {is_signed = false} {
            }
          }
          talos.sv.symbol.instance_body @s18.bits <{hierarchical_name = "top.free_bit", name = "bits", node_id = 20 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.port @s19.p <{direction = 0 : i32, hierarchical_name = "top.free_bit.p", name = "p", node_id = 21 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, logic>}> {
            }
            talos.sv.symbol.net @s20.p <{hierarchical_name = "top.free_bit.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 22 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, logic>}> attributes {inferred_input_net} {
            }
          }
        }
        talos.sv.symbol.net @s21.k1 <{hierarchical_name = "top.k1", is_implicit = false, name = "k1", net_kind = 1 : i32, node_id = 23 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, logic>}> {
        }
        talos.sv.symbol.instance @s22.kept_bit <{hierarchical_name = "top.kept_bit", is_uninstantiated = false, name = "kept_bit", node_id = 24 : i64, referenced_path = "bits", referenced_symbol = @s1.bits}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "p", formal_ordinal = 0 : i64, formal_path = "top.kept_bit.p", formal_symbol = @s10.$root::@s14.top::@s15.top::@s22.kept_bit::@s23.bits::@s24.p, formal_type = !talos.integral<1, false, false, 0 : 0, logic>, internal_path = "top.kept_bit.p", internal_symbol = @s10.$root::@s14.top::@s15.top::@s22.kept_bit::@s23.bits::@s25.p, is_ansi = true, is_net = true, node_id = 25 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {
          } {
            talos.sv.expression.named_value <{node_id = 26 : i64, referenced_path = "top.k1", referenced_symbol = @s10.$root::@s14.top::@s15.top::@s21.k1, semantic_type = !talos.integral<1, false, false, 0 : 0, logic>}> attributes {is_signed = false} {
            }
          }
          talos.sv.symbol.instance_body @s23.bits <{hierarchical_name = "top.kept_bit", name = "bits", node_id = 27 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.port @s24.p <{direction = 0 : i32, hierarchical_name = "top.kept_bit.p", name = "p", node_id = 28 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, logic>}> {
            }
            talos.sv.symbol.net @s25.p <{hierarchical_name = "top.kept_bit.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 29 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, logic>}> attributes {inferred_input_net} {
            }
          }
        }
        talos.sv.symbol.net @s26.f8 <{hierarchical_name = "top.f8", is_implicit = false, name = "f8", net_kind = 1 : i32, node_id = 30 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}> {
        }
        talos.sv.symbol.instance @s27.free_byte <{hierarchical_name = "top.free_byte", is_uninstantiated = false, name = "free_byte", node_id = 31 : i64, referenced_path = "bytes", referenced_symbol = @s2.bytes}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "p", formal_ordinal = 0 : i64, formal_path = "top.free_byte.p", formal_symbol = @s10.$root::@s14.top::@s15.top::@s27.free_byte::@s28.bytes::@s29.p, formal_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>, internal_path = "top.free_byte.p", internal_symbol = @s10.$root::@s14.top::@s15.top::@s27.free_byte::@s28.bytes::@s30.p, is_ansi = true, is_net = true, node_id = 32 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {
          } {
            talos.sv.expression.named_value <{node_id = 33 : i64, referenced_path = "top.f8", referenced_symbol = @s10.$root::@s14.top::@s15.top::@s26.f8, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}> attributes {is_signed = false} {
            }
          }
          talos.sv.symbol.instance_body @s28.bytes <{hierarchical_name = "top.free_byte", name = "bytes", node_id = 34 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.port @s29.p <{direction = 0 : i32, hierarchical_name = "top.free_byte.p", name = "p", node_id = 35 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}> {
            }
            talos.sv.symbol.net @s30.p <{hierarchical_name = "top.free_byte.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 36 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}> attributes {inferred_input_net} {
            }
          }
        }
        talos.sv.symbol.net @s31.k8 <{hierarchical_name = "top.k8", is_implicit = false, name = "k8", net_kind = 1 : i32, node_id = 37 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}> {
        }
        talos.sv.symbol.instance @s32.kept_byte <{hierarchical_name = "top.kept_byte", is_uninstantiated = false, name = "kept_byte", node_id = 38 : i64, referenced_path = "bytes", referenced_symbol = @s2.bytes}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "p", formal_ordinal = 0 : i64, formal_path = "top.kept_byte.p", formal_symbol = @s10.$root::@s14.top::@s15.top::@s32.kept_byte::@s33.bytes::@s34.p, formal_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>, internal_path = "top.kept_byte.p", internal_symbol = @s10.$root::@s14.top::@s15.top::@s32.kept_byte::@s33.bytes::@s35.p, is_ansi = true, is_net = true, node_id = 39 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {
          } {
            talos.sv.expression.named_value <{node_id = 40 : i64, referenced_path = "top.k8", referenced_symbol = @s10.$root::@s14.top::@s15.top::@s31.k8, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}> attributes {is_signed = false} {
            }
          }
          talos.sv.symbol.instance_body @s33.bytes <{hierarchical_name = "top.kept_byte", name = "bytes", node_id = 41 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.port @s34.p <{direction = 0 : i32, hierarchical_name = "top.kept_byte.p", name = "p", node_id = 42 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}> {
            }
            talos.sv.symbol.net @s35.p <{hierarchical_name = "top.kept_byte.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 43 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}> attributes {inferred_input_net} {
            }
          }
        }
        talos.sv.symbol.net @s36.f65 <{hierarchical_name = "top.f65", is_implicit = false, name = "f65", net_kind = 1 : i32, node_id = 44 : i64, semantic_type = !talos.ranged_packed_array<64 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}> {
        }
        talos.sv.symbol.instance @s37.free_word <{hierarchical_name = "top.free_word", is_uninstantiated = false, name = "free_word", node_id = 45 : i64, referenced_path = "words", referenced_symbol = @s9.words}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "p", formal_ordinal = 0 : i64, formal_path = "top.free_word.p", formal_symbol = @s10.$root::@s14.top::@s15.top::@s37.free_word::@s38.words::@s39.p, formal_type = !talos.ranged_packed_array<64 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>, internal_path = "top.free_word.p", internal_symbol = @s10.$root::@s14.top::@s15.top::@s37.free_word::@s38.words::@s40.p, is_ansi = true, is_net = true, node_id = 46 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {
          } {
            talos.sv.expression.named_value <{node_id = 47 : i64, referenced_path = "top.f65", referenced_symbol = @s10.$root::@s14.top::@s15.top::@s36.f65, semantic_type = !talos.ranged_packed_array<64 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}> attributes {is_signed = false} {
            }
          }
          talos.sv.symbol.instance_body @s38.words <{hierarchical_name = "top.free_word", name = "words", node_id = 48 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.port @s39.p <{direction = 0 : i32, hierarchical_name = "top.free_word.p", name = "p", node_id = 49 : i64, semantic_type = !talos.ranged_packed_array<64 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}> {
            }
            talos.sv.symbol.net @s40.p <{hierarchical_name = "top.free_word.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 50 : i64, semantic_type = !talos.ranged_packed_array<64 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}> attributes {inferred_input_net} {
            }
          }
        }
        talos.sv.symbol.net @s41.k65 <{hierarchical_name = "top.k65", is_implicit = false, name = "k65", net_kind = 1 : i32, node_id = 51 : i64, semantic_type = !talos.ranged_packed_array<64 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}> {
        }
        talos.sv.symbol.instance @s42.kept_word <{hierarchical_name = "top.kept_word", is_uninstantiated = false, name = "kept_word", node_id = 52 : i64, referenced_path = "words", referenced_symbol = @s9.words}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "p", formal_ordinal = 0 : i64, formal_path = "top.kept_word.p", formal_symbol = @s10.$root::@s14.top::@s15.top::@s42.kept_word::@s43.words::@s44.p, formal_type = !talos.ranged_packed_array<64 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>, internal_path = "top.kept_word.p", internal_symbol = @s10.$root::@s14.top::@s15.top::@s42.kept_word::@s43.words::@s45.p, is_ansi = true, is_net = true, node_id = 53 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {
          } {
            talos.sv.expression.named_value <{node_id = 54 : i64, referenced_path = "top.k65", referenced_symbol = @s10.$root::@s14.top::@s15.top::@s41.k65, semantic_type = !talos.ranged_packed_array<64 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}> attributes {is_signed = false} {
            }
          }
          talos.sv.symbol.instance_body @s43.words <{hierarchical_name = "top.kept_word", name = "words", node_id = 55 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.port @s44.p <{direction = 0 : i32, hierarchical_name = "top.kept_word.p", name = "p", node_id = 56 : i64, semantic_type = !talos.ranged_packed_array<64 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}> {
            }
            talos.sv.symbol.net @s45.p <{hierarchical_name = "top.kept_word.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 57 : i64, semantic_type = !talos.ranged_packed_array<64 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}> attributes {inferred_input_net} {
            }
          }
        }
        talos.sv.symbol.net @s46.f144 <{hierarchical_name = "top.f144", is_implicit = false, name = "f144", net_kind = 1 : i32, node_id = 58 : i64, semantic_type = !talos.ranged_packed_array<143 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}> {
        }
        talos.sv.symbol.instance @s47.free_wide <{hierarchical_name = "top.free_wide", is_uninstantiated = false, name = "free_wide", node_id = 59 : i64, referenced_path = "wide", referenced_symbol = @s7.wide}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "p", formal_ordinal = 0 : i64, formal_path = "top.free_wide.p", formal_symbol = @s10.$root::@s14.top::@s15.top::@s47.free_wide::@s48.wide::@s49.p, formal_type = !talos.ranged_packed_array<143 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>, internal_path = "top.free_wide.p", internal_symbol = @s10.$root::@s14.top::@s15.top::@s47.free_wide::@s48.wide::@s50.p, is_ansi = true, is_net = true, node_id = 60 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {
          } {
            talos.sv.expression.named_value <{node_id = 61 : i64, referenced_path = "top.f144", referenced_symbol = @s10.$root::@s14.top::@s15.top::@s46.f144, semantic_type = !talos.ranged_packed_array<143 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}> attributes {is_signed = false} {
            }
          }
          talos.sv.symbol.instance_body @s48.wide <{hierarchical_name = "top.free_wide", name = "wide", node_id = 62 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.port @s49.p <{direction = 0 : i32, hierarchical_name = "top.free_wide.p", name = "p", node_id = 63 : i64, semantic_type = !talos.ranged_packed_array<143 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}> {
            }
            talos.sv.symbol.net @s50.p <{hierarchical_name = "top.free_wide.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 64 : i64, semantic_type = !talos.ranged_packed_array<143 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}> attributes {inferred_input_net} {
            }
          }
        }
        talos.sv.symbol.net @s51.k144 <{hierarchical_name = "top.k144", is_implicit = false, name = "k144", net_kind = 1 : i32, node_id = 65 : i64, semantic_type = !talos.ranged_packed_array<143 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}> {
        }
        talos.sv.symbol.instance @s52.kept_wide <{hierarchical_name = "top.kept_wide", is_uninstantiated = false, name = "kept_wide", node_id = 66 : i64, referenced_path = "wide", referenced_symbol = @s7.wide}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "p", formal_ordinal = 0 : i64, formal_path = "top.kept_wide.p", formal_symbol = @s10.$root::@s14.top::@s15.top::@s52.kept_wide::@s53.wide::@s54.p, formal_type = !talos.ranged_packed_array<143 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>, internal_path = "top.kept_wide.p", internal_symbol = @s10.$root::@s14.top::@s15.top::@s52.kept_wide::@s53.wide::@s55.p, is_ansi = true, is_net = true, node_id = 67 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {
          } {
            talos.sv.expression.named_value <{node_id = 68 : i64, referenced_path = "top.k144", referenced_symbol = @s10.$root::@s14.top::@s15.top::@s51.k144, semantic_type = !talos.ranged_packed_array<143 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}> attributes {is_signed = false} {
            }
          }
          talos.sv.symbol.instance_body @s53.wide <{hierarchical_name = "top.kept_wide", name = "wide", node_id = 69 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.port @s54.p <{direction = 0 : i32, hierarchical_name = "top.kept_wide.p", name = "p", node_id = 70 : i64, semantic_type = !talos.ranged_packed_array<143 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}> {
            }
            talos.sv.symbol.net @s55.p <{hierarchical_name = "top.kept_wide.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 71 : i64, semantic_type = !talos.ranged_packed_array<143 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}> attributes {inferred_input_net} {
            }
          }
        }
        talos.sv.symbol.net @s56.fr <{hierarchical_name = "top.fr", is_implicit = false, name = "fr", net_kind = 1 : i32, node_id = 72 : i64, semantic_type = !talos.source_aggregate<"$unit", true, false, false, false, false, false, 101, 101, 101, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 98 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<97 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}]>}> {
        }
        talos.sv.symbol.instance @s57.free_record <{hierarchical_name = "top.free_record", is_uninstantiated = false, name = "free_record", node_id = 73 : i64, referenced_path = "records", referenced_symbol = @s4.records}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "p", formal_ordinal = 0 : i64, formal_path = "top.free_record.p", formal_symbol = @s10.$root::@s14.top::@s15.top::@s57.free_record::@s58.records::@s59.p, formal_type = !talos.source_aggregate<"$unit", true, false, false, false, false, false, 101, 101, 101, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 98 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<97 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}]>, internal_path = "top.free_record.p", internal_symbol = @s10.$root::@s14.top::@s15.top::@s57.free_record::@s58.records::@s60.p, is_ansi = true, is_net = true, node_id = 74 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {
          } {
            talos.sv.expression.named_value <{node_id = 75 : i64, referenced_path = "top.fr", referenced_symbol = @s10.$root::@s14.top::@s15.top::@s56.fr, semantic_type = !talos.source_aggregate<"$unit", true, false, false, false, false, false, 101, 101, 101, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 98 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<97 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}]>}> attributes {is_signed = false} {
            }
          }
          talos.sv.symbol.instance_body @s58.records <{hierarchical_name = "top.free_record", name = "records", node_id = 76 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.port @s59.p <{direction = 0 : i32, hierarchical_name = "top.free_record.p", name = "p", node_id = 77 : i64, semantic_type = !talos.source_aggregate<"$unit", true, false, false, false, false, false, 101, 101, 101, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 98 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<97 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}]>}> {
            }
            talos.sv.symbol.net @s60.p <{hierarchical_name = "top.free_record.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 78 : i64, semantic_type = !talos.source_aggregate<"$unit", true, false, false, false, false, false, 101, 101, 101, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 98 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<97 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}]>}> attributes {inferred_input_net} {
            }
          }
        }
        talos.sv.symbol.net @s61.kr <{hierarchical_name = "top.kr", is_implicit = false, name = "kr", net_kind = 1 : i32, node_id = 79 : i64, semantic_type = !talos.source_aggregate<"$unit", true, false, false, false, false, false, 101, 101, 101, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 98 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<97 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}]>}> {
        }
        talos.sv.symbol.instance @s62.kept_record <{hierarchical_name = "top.kept_record", is_uninstantiated = false, name = "kept_record", node_id = 80 : i64, referenced_path = "records", referenced_symbol = @s4.records}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "p", formal_ordinal = 0 : i64, formal_path = "top.kept_record.p", formal_symbol = @s10.$root::@s14.top::@s15.top::@s62.kept_record::@s63.records::@s64.p, formal_type = !talos.source_aggregate<"$unit", true, false, false, false, false, false, 101, 101, 101, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 98 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<97 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}]>, internal_path = "top.kept_record.p", internal_symbol = @s10.$root::@s14.top::@s15.top::@s62.kept_record::@s63.records::@s65.p, is_ansi = true, is_net = true, node_id = 81 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {
          } {
            talos.sv.expression.named_value <{node_id = 82 : i64, referenced_path = "top.kr", referenced_symbol = @s10.$root::@s14.top::@s15.top::@s61.kr, semantic_type = !talos.source_aggregate<"$unit", true, false, false, false, false, false, 101, 101, 101, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 98 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<97 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}]>}> attributes {is_signed = false} {
            }
          }
          talos.sv.symbol.instance_body @s63.records <{hierarchical_name = "top.kept_record", name = "records", node_id = 83 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.port @s64.p <{direction = 0 : i32, hierarchical_name = "top.kept_record.p", name = "p", node_id = 84 : i64, semantic_type = !talos.source_aggregate<"$unit", true, false, false, false, false, false, 101, 101, 101, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 98 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<97 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}]>}> {
            }
            talos.sv.symbol.net @s65.p <{hierarchical_name = "top.kept_record.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 85 : i64, semantic_type = !talos.source_aggregate<"$unit", true, false, false, false, false, false, 101, 101, 101, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 98 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<97 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}]>}> attributes {inferred_input_net} {
            }
          }
        }
        talos.sv.symbol.net @s66.fu <{hierarchical_name = "top.fu", is_implicit = false, name = "fu", net_kind = 1 : i32, node_id = 86 : i64, semantic_type = !talos.source_aggregate<"$unit", true, true, false, false, false, false, 8, 8, 8, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}]>}> {
        }
        talos.sv.symbol.instance @s67.free_union <{hierarchical_name = "top.free_union", is_uninstantiated = false, name = "free_union", node_id = 87 : i64, referenced_path = "unions", referenced_symbol = @s6.unions}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "p", formal_ordinal = 0 : i64, formal_path = "top.free_union.p", formal_symbol = @s10.$root::@s14.top::@s15.top::@s67.free_union::@s68.unions::@s69.p, formal_type = !talos.source_aggregate<"$unit", true, true, false, false, false, false, 8, 8, 8, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}]>, internal_path = "top.free_union.p", internal_symbol = @s10.$root::@s14.top::@s15.top::@s67.free_union::@s68.unions::@s70.p, is_ansi = true, is_net = true, node_id = 88 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {
          } {
            talos.sv.expression.named_value <{node_id = 89 : i64, referenced_path = "top.fu", referenced_symbol = @s10.$root::@s14.top::@s15.top::@s66.fu, semantic_type = !talos.source_aggregate<"$unit", true, true, false, false, false, false, 8, 8, 8, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}]>}> attributes {is_signed = false} {
            }
          }
          talos.sv.symbol.instance_body @s68.unions <{hierarchical_name = "top.free_union", name = "unions", node_id = 90 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.port @s69.p <{direction = 0 : i32, hierarchical_name = "top.free_union.p", name = "p", node_id = 91 : i64, semantic_type = !talos.source_aggregate<"$unit", true, true, false, false, false, false, 8, 8, 8, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}]>}> {
            }
            talos.sv.symbol.net @s70.p <{hierarchical_name = "top.free_union.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 92 : i64, semantic_type = !talos.source_aggregate<"$unit", true, true, false, false, false, false, 8, 8, 8, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}]>}> attributes {inferred_input_net} {
            }
          }
        }
        talos.sv.symbol.net @s71.ku <{hierarchical_name = "top.ku", is_implicit = false, name = "ku", net_kind = 1 : i32, node_id = 93 : i64, semantic_type = !talos.source_aggregate<"$unit", true, true, false, false, false, false, 8, 8, 8, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}]>}> {
        }
        talos.sv.symbol.instance @s72.kept_union <{hierarchical_name = "top.kept_union", is_uninstantiated = false, name = "kept_union", node_id = 94 : i64, referenced_path = "unions", referenced_symbol = @s6.unions}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "p", formal_ordinal = 0 : i64, formal_path = "top.kept_union.p", formal_symbol = @s10.$root::@s14.top::@s15.top::@s72.kept_union::@s73.unions::@s74.p, formal_type = !talos.source_aggregate<"$unit", true, true, false, false, false, false, 8, 8, 8, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}]>, internal_path = "top.kept_union.p", internal_symbol = @s10.$root::@s14.top::@s15.top::@s72.kept_union::@s73.unions::@s75.p, is_ansi = true, is_net = true, node_id = 95 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {
          } {
            talos.sv.expression.named_value <{node_id = 96 : i64, referenced_path = "top.ku", referenced_symbol = @s10.$root::@s14.top::@s15.top::@s71.ku, semantic_type = !talos.source_aggregate<"$unit", true, true, false, false, false, false, 8, 8, 8, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}]>}> attributes {is_signed = false} {
            }
          }
          talos.sv.symbol.instance_body @s73.unions <{hierarchical_name = "top.kept_union", name = "unions", node_id = 97 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.port @s74.p <{direction = 0 : i32, hierarchical_name = "top.kept_union.p", name = "p", node_id = 98 : i64, semantic_type = !talos.source_aggregate<"$unit", true, true, false, false, false, false, 8, 8, 8, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}]>}> {
            }
            talos.sv.symbol.net @s75.p <{hierarchical_name = "top.kept_union.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 99 : i64, semantic_type = !talos.source_aggregate<"$unit", true, true, false, false, false, false, 8, 8, 8, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}]>}> attributes {inferred_input_net} {
            }
          }
        }
        talos.sv.symbol.net @s76.fa <{hierarchical_name = "top.fa", is_implicit = false, name = "fa", net_kind = 1 : i32, node_id = 100 : i64, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.ranged_packed_array<143 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>>}> {
        }
        talos.sv.symbol.instance @s77.free_array <{hierarchical_name = "top.free_array", is_uninstantiated = false, name = "free_array", node_id = 101 : i64, referenced_path = "arrays", referenced_symbol = @s0.arrays}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "p", formal_ordinal = 0 : i64, formal_path = "top.free_array.p", formal_symbol = @s10.$root::@s14.top::@s15.top::@s77.free_array::@s78.arrays::@s79.p, formal_type = !talos.ranged_unpacked_array<0 : 1 x !talos.ranged_packed_array<143 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>>, internal_path = "top.free_array.p", internal_symbol = @s10.$root::@s14.top::@s15.top::@s77.free_array::@s78.arrays::@s80.p, is_ansi = true, is_net = true, node_id = 102 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {
          } {
            talos.sv.expression.named_value <{node_id = 103 : i64, referenced_path = "top.fa", referenced_symbol = @s10.$root::@s14.top::@s15.top::@s76.fa, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.ranged_packed_array<143 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>>}> attributes {is_signed = false} {
            }
          }
          talos.sv.symbol.instance_body @s78.arrays <{hierarchical_name = "top.free_array", name = "arrays", node_id = 104 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.port @s79.p <{direction = 0 : i32, hierarchical_name = "top.free_array.p", name = "p", node_id = 105 : i64, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.ranged_packed_array<143 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>>}> {
            }
            talos.sv.symbol.net @s80.p <{hierarchical_name = "top.free_array.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 106 : i64, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.ranged_packed_array<143 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>>}> attributes {inferred_input_net} {
            }
          }
        }
        talos.sv.symbol.net @s81.ka <{hierarchical_name = "top.ka", is_implicit = false, name = "ka", net_kind = 1 : i32, node_id = 107 : i64, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.ranged_packed_array<143 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>>}> {
        }
        talos.sv.symbol.instance @s82.kept_array <{hierarchical_name = "top.kept_array", is_uninstantiated = false, name = "kept_array", node_id = 108 : i64, referenced_path = "arrays", referenced_symbol = @s0.arrays}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "p", formal_ordinal = 0 : i64, formal_path = "top.kept_array.p", formal_symbol = @s10.$root::@s14.top::@s15.top::@s82.kept_array::@s83.arrays::@s84.p, formal_type = !talos.ranged_unpacked_array<0 : 1 x !talos.ranged_packed_array<143 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>>, internal_path = "top.kept_array.p", internal_symbol = @s10.$root::@s14.top::@s15.top::@s82.kept_array::@s83.arrays::@s85.p, is_ansi = true, is_net = true, node_id = 109 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {
          } {
            talos.sv.expression.named_value <{node_id = 110 : i64, referenced_path = "top.ka", referenced_symbol = @s10.$root::@s14.top::@s15.top::@s81.ka, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.ranged_packed_array<143 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>>}> attributes {is_signed = false} {
            }
          }
          talos.sv.symbol.instance_body @s83.arrays <{hierarchical_name = "top.kept_array", name = "arrays", node_id = 111 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.port @s84.p <{direction = 0 : i32, hierarchical_name = "top.kept_array.p", name = "p", node_id = 112 : i64, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.ranged_packed_array<143 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>>}> {
            }
            talos.sv.symbol.net @s85.p <{hierarchical_name = "top.kept_array.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 113 : i64, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.ranged_packed_array<143 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>>}> attributes {inferred_input_net} {
            }
          }
        }
        talos.sv.symbol.net @s86.fl <{hierarchical_name = "top.fl", is_implicit = false, name = "fl", net_kind = 1 : i32, node_id = 114 : i64, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.source_aggregate<"$unit", true, false, false, false, false, false, 101, 101, 101, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 98 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<97 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}]>>}> {
        }
        talos.sv.symbol.instance @s87.free_list <{hierarchical_name = "top.free_list", is_uninstantiated = false, name = "free_list", node_id = 115 : i64, referenced_path = "lists", referenced_symbol = @s3.lists}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "p", formal_ordinal = 0 : i64, formal_path = "top.free_list.p", formal_symbol = @s10.$root::@s14.top::@s15.top::@s87.free_list::@s88.lists::@s89.p, formal_type = !talos.ranged_unpacked_array<0 : 1 x !talos.source_aggregate<"$unit", true, false, false, false, false, false, 101, 101, 101, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 98 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<97 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}]>>, internal_path = "top.free_list.p", internal_symbol = @s10.$root::@s14.top::@s15.top::@s87.free_list::@s88.lists::@s90.p, is_ansi = true, is_net = true, node_id = 116 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {
          } {
            talos.sv.expression.named_value <{node_id = 117 : i64, referenced_path = "top.fl", referenced_symbol = @s10.$root::@s14.top::@s15.top::@s86.fl, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.source_aggregate<"$unit", true, false, false, false, false, false, 101, 101, 101, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 98 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<97 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}]>>}> attributes {is_signed = false} {
            }
          }
          talos.sv.symbol.instance_body @s88.lists <{hierarchical_name = "top.free_list", name = "lists", node_id = 118 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.port @s89.p <{direction = 0 : i32, hierarchical_name = "top.free_list.p", name = "p", node_id = 119 : i64, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.source_aggregate<"$unit", true, false, false, false, false, false, 101, 101, 101, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 98 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<97 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}]>>}> {
            }
            talos.sv.symbol.net @s90.p <{hierarchical_name = "top.free_list.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 120 : i64, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.source_aggregate<"$unit", true, false, false, false, false, false, 101, 101, 101, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 98 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<97 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}]>>}> attributes {inferred_input_net} {
            }
          }
        }
        talos.sv.symbol.net @s91.kl <{hierarchical_name = "top.kl", is_implicit = false, name = "kl", net_kind = 1 : i32, node_id = 121 : i64, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.source_aggregate<"$unit", true, false, false, false, false, false, 101, 101, 101, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 98 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<97 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}]>>}> {
        }
        talos.sv.symbol.instance @s92.kept_list <{hierarchical_name = "top.kept_list", is_uninstantiated = false, name = "kept_list", node_id = 122 : i64, referenced_path = "lists", referenced_symbol = @s3.lists}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "p", formal_ordinal = 0 : i64, formal_path = "top.kept_list.p", formal_symbol = @s10.$root::@s14.top::@s15.top::@s92.kept_list::@s93.lists::@s94.p, formal_type = !talos.ranged_unpacked_array<0 : 1 x !talos.source_aggregate<"$unit", true, false, false, false, false, false, 101, 101, 101, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 98 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<97 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}]>>, internal_path = "top.kept_list.p", internal_symbol = @s10.$root::@s14.top::@s15.top::@s92.kept_list::@s93.lists::@s95.p, is_ansi = true, is_net = true, node_id = 123 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {
          } {
            talos.sv.expression.named_value <{node_id = 124 : i64, referenced_path = "top.kl", referenced_symbol = @s10.$root::@s14.top::@s15.top::@s91.kl, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.source_aggregate<"$unit", true, false, false, false, false, false, 101, 101, 101, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 98 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<97 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}]>>}> attributes {is_signed = false} {
            }
          }
          talos.sv.symbol.instance_body @s93.lists <{hierarchical_name = "top.kept_list", name = "lists", node_id = 125 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.port @s94.p <{direction = 0 : i32, hierarchical_name = "top.kept_list.p", name = "p", node_id = 126 : i64, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.source_aggregate<"$unit", true, false, false, false, false, false, 101, 101, 101, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 98 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<97 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}]>>}> {
            }
            talos.sv.symbol.net @s95.p <{hierarchical_name = "top.kept_list.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 127 : i64, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.source_aggregate<"$unit", true, false, false, false, false, false, 101, 101, 101, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 98 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<97 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}]>>}> attributes {inferred_input_net} {
            }
          }
        }
        talos.sv.symbol.variable @s96.v <{hierarchical_name = "top.v", lifetime = 1 : i32, name = "v", node_id = 128 : i64, semantic_type = !talos.ranged_packed_array<143 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}> {
        }
        talos.sv.symbol.instance @s97.free_wire <{hierarchical_name = "top.free_wire", is_uninstantiated = false, name = "free_wire", node_id = 129 : i64, referenced_path = "wires", referenced_symbol = @s8.wires}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "p", formal_ordinal = 0 : i64, formal_path = "top.free_wire.p", formal_symbol = @s10.$root::@s14.top::@s15.top::@s97.free_wire::@s98.wires::@s99.p, formal_type = !talos.ranged_packed_array<143 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>, internal_path = "top.free_wire.p", internal_symbol = @s10.$root::@s14.top::@s15.top::@s97.free_wire::@s98.wires::@s100.p, is_ansi = true, is_net = true, node_id = 130 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {
          } {
            talos.sv.expression.named_value <{node_id = 131 : i64, referenced_path = "top.v", referenced_symbol = @s10.$root::@s14.top::@s15.top::@s96.v, semantic_type = !talos.ranged_packed_array<143 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}> attributes {is_signed = false} {
            }
          }
          talos.sv.symbol.instance_body @s98.wires <{hierarchical_name = "top.free_wire", name = "wires", node_id = 132 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.port @s99.p <{direction = 0 : i32, hierarchical_name = "top.free_wire.p", name = "p", node_id = 133 : i64, semantic_type = !talos.ranged_packed_array<143 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}> {
            }
            talos.sv.symbol.net @s100.p <{hierarchical_name = "top.free_wire.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 134 : i64, semantic_type = !talos.ranged_packed_array<143 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}> {
            }
          }
        }
        talos.sv.symbol.instance @s101.kept_wire <{hierarchical_name = "top.kept_wire", is_uninstantiated = false, name = "kept_wire", node_id = 135 : i64, referenced_path = "wires", referenced_symbol = @s8.wires}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "p", formal_ordinal = 0 : i64, formal_path = "top.kept_wire.p", formal_symbol = @s10.$root::@s14.top::@s15.top::@s101.kept_wire::@s102.wires::@s103.p, formal_type = !talos.ranged_packed_array<143 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>, internal_path = "top.kept_wire.p", internal_symbol = @s10.$root::@s14.top::@s15.top::@s101.kept_wire::@s102.wires::@s104.p, is_ansi = true, is_net = true, node_id = 136 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {
          } {
            talos.sv.expression.named_value <{node_id = 137 : i64, referenced_path = "top.v", referenced_symbol = @s10.$root::@s14.top::@s15.top::@s96.v, semantic_type = !talos.ranged_packed_array<143 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}> attributes {is_signed = false} {
            }
          }
          talos.sv.symbol.instance_body @s102.wires <{hierarchical_name = "top.kept_wire", name = "wires", node_id = 138 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.port @s103.p <{direction = 0 : i32, hierarchical_name = "top.kept_wire.p", name = "p", node_id = 139 : i64, semantic_type = !talos.ranged_packed_array<143 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}> {
            }
            talos.sv.symbol.net @s104.p <{hierarchical_name = "top.kept_wire.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 140 : i64, semantic_type = !talos.ranged_packed_array<143 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}> {
            }
          }
        }
        talos.sv.symbol.procedural_block @s105 <{hierarchical_name = "top", node_id = 141 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 142 : i64}> {
            talos.sv.statement.list <{node_id = 143 : i64}> {
              talos.sv.statement.procedural_assign <{is_force = true, node_id = 144 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 145 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, logic>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 146 : i64, referenced_path = "top.k1", referenced_symbol = @s10.$root::@s14.top::@s15.top::@s21.k1, semantic_type = !talos.integral<1, false, false, 0 : 0, logic>}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.conversion <{node_id = 147 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, logic>}> attributes {folded_constant = "1'b1", is_implicit = true, is_signed = false} {
                    talos.sv.expression.conversion <{node_id = 148 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, true, false, 0 : 0, logic>>}> attributes {folded_constant = "1", is_implicit = true, is_signed = true} {
                      talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 149 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                      }
                    }
                  }
                }
              }
              talos.sv.statement.procedural_assign <{is_force = true, node_id = 150 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 151 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 152 : i64, referenced_path = "top.k8", referenced_symbol = @s10.$root::@s14.top::@s15.top::@s31.k8, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.conversion <{node_id = 153 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}> attributes {folded_constant = "8'd1", is_implicit = true, is_signed = false} {
                    talos.sv.expression.conversion <{node_id = 154 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, true, false, 0 : 0, logic>>}> attributes {folded_constant = "1", is_implicit = true, is_signed = true} {
                      talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 155 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                      }
                    }
                  }
                }
              }
              talos.sv.statement.procedural_assign <{is_force = true, node_id = 156 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 157 : i64, semantic_type = !talos.ranged_packed_array<64 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 158 : i64, referenced_path = "top.k65", referenced_symbol = @s10.$root::@s14.top::@s15.top::@s41.k65, semantic_type = !talos.ranged_packed_array<64 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.conversion <{node_id = 159 : i64, semantic_type = !talos.ranged_packed_array<64 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}> attributes {folded_constant = "65'h1", is_implicit = true, is_signed = false} {
                    talos.sv.expression.conversion <{node_id = 160 : i64, semantic_type = !talos.ranged_packed_array<64 : 0 x !talos.integral<1, true, false, 0 : 0, logic>>}> attributes {folded_constant = "65'sd1", is_implicit = true, is_signed = true} {
                      talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 161 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                      }
                    }
                  }
                }
              }
              talos.sv.statement.procedural_assign <{is_force = true, node_id = 162 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 163 : i64, semantic_type = !talos.ranged_packed_array<143 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 164 : i64, referenced_path = "top.k144", referenced_symbol = @s10.$root::@s14.top::@s15.top::@s51.k144, semantic_type = !talos.ranged_packed_array<143 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.conversion <{node_id = 165 : i64, semantic_type = !talos.ranged_packed_array<143 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}> attributes {folded_constant = "144'h1", is_implicit = true, is_signed = false} {
                    talos.sv.expression.conversion <{node_id = 166 : i64, semantic_type = !talos.ranged_packed_array<143 : 0 x !talos.integral<1, true, false, 0 : 0, logic>>}> attributes {folded_constant = "144'sd1", is_implicit = true, is_signed = true} {
                      talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 167 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                      }
                    }
                  }
                }
              }
              talos.sv.statement.procedural_assign <{is_force = true, node_id = 168 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 169 : i64, semantic_type = !talos.source_aggregate<"$unit", true, false, false, false, false, false, 101, 101, 101, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 98 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<97 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}]>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 170 : i64, referenced_path = "top.kr", referenced_symbol = @s10.$root::@s14.top::@s15.top::@s61.kr, semantic_type = !talos.source_aggregate<"$unit", true, false, false, false, false, false, 101, 101, 101, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 98 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<97 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}]>}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.conversion <{node_id = 171 : i64, semantic_type = !talos.source_aggregate<"$unit", true, false, false, false, false, false, 101, 101, 101, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 98 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<97 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}]>}> attributes {folded_constant = "101'h1", is_implicit = true, is_signed = false} {
                    talos.sv.expression.conversion <{node_id = 172 : i64, semantic_type = !talos.ranged_packed_array<100 : 0 x !talos.integral<1, true, false, 0 : 0, logic>>}> attributes {folded_constant = "101'sd1", is_implicit = true, is_signed = true} {
                      talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 173 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                      }
                    }
                  }
                }
              }
              talos.sv.statement.procedural_assign <{is_force = true, node_id = 174 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 175 : i64, semantic_type = !talos.source_aggregate<"$unit", true, true, false, false, false, false, 8, 8, 8, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}]>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 176 : i64, referenced_path = "top.ku", referenced_symbol = @s10.$root::@s14.top::@s15.top::@s71.ku, semantic_type = !talos.source_aggregate<"$unit", true, true, false, false, false, false, 8, 8, 8, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}]>}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.conversion <{node_id = 177 : i64, semantic_type = !talos.source_aggregate<"$unit", true, true, false, false, false, false, 8, 8, 8, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}]>}> attributes {folded_constant = "8'd1", is_implicit = true, is_signed = false} {
                    talos.sv.expression.conversion <{node_id = 178 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, true, false, 0 : 0, logic>>}> attributes {folded_constant = "1", is_implicit = true, is_signed = true} {
                      talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 179 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                      }
                    }
                  }
                }
              }
              talos.sv.statement.procedural_assign <{is_force = true, node_id = 180 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 181 : i64, semantic_type = !talos.ranged_packed_array<143 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}> attributes {is_signed = false} {
                  talos.sv.expression.hierarchical_value <{node_id = 182 : i64, referenced_path = "top.kept_wire.p", referenced_symbol = @s10.$root::@s14.top::@s15.top::@s101.kept_wire::@s102.wires::@s104.p, semantic_type = !talos.ranged_packed_array<143 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.conversion <{node_id = 183 : i64, semantic_type = !talos.ranged_packed_array<143 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}> attributes {folded_constant = "144'h1", is_implicit = true, is_signed = false} {
                    talos.sv.expression.conversion <{node_id = 184 : i64, semantic_type = !talos.ranged_packed_array<143 : 0 x !talos.integral<1, true, false, 0 : 0, logic>>}> attributes {folded_constant = "144'sd1", is_implicit = true, is_signed = true} {
                      talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 185 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                      }
                    }
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 186 : i64}> {
                talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "$monitor", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 187 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s10.$root::@s14.top::@s15.top}> attributes {is_signed = false} {
                  talos.sv.expression.element_select <{node_id = 188 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, logic>}> attributes {is_signed = false} {
                    talos.sv.expression.element_select <{node_id = 189 : i64, semantic_type = !talos.ranged_packed_array<143 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}> attributes {is_signed = false} {
                      talos.sv.expression.named_value <{node_id = 190 : i64, referenced_path = "top.ka", referenced_symbol = @s10.$root::@s14.top::@s15.top::@s81.ka, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.ranged_packed_array<143 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>>}> attributes {is_signed = false} {
                      }
                      talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 191 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                      }
                    }
                    talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 192 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                    }
                  }
                  talos.sv.expression.member_access <{node_id = 193 : i64, referenced_path = ".a", referenced_symbol = @s10.$root::@s11::@s106::@s107.a, semantic_type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}> attributes {field_ordinal = 0 : i64, is_signed = false, member_name = "a", packed_offset = 98 : i64} {
                    talos.sv.expression.element_select <{node_id = 194 : i64, semantic_type = !talos.source_aggregate<"$unit", true, false, false, false, false, false, 101, 101, 101, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 98 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<97 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}]>}> attributes {is_signed = false} {
                      talos.sv.expression.named_value <{node_id = 195 : i64, referenced_path = "top.kl", referenced_symbol = @s10.$root::@s14.top::@s15.top::@s91.kl, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.source_aggregate<"$unit", true, false, false, false, false, false, 101, 101, 101, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 98 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<97 : 0 x !talos.integral<1, false, false, 0 : 0, logic>>}]>>}> attributes {is_signed = false} {
                      }
                      talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 196 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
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

