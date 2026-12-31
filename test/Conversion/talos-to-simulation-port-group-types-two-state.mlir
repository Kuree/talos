// RUN: talos-opt %s --talos-sim-prepare=optimize-input-nets=true | FileCheck %s

// Two-state version of port-group-types: a wire port can become a variable
// unless its group is forced or monitored (IEEE 1800-2023 10.6.2, 21.2.3).
// CHECK-DAG: simulation.net.decl [[BIT:[0-9]+]] {{.*}}hierarchy "t.f1"
// CHECK-DAG: simulation.net.decl [[BYTE:[0-9]+]] {{.*}}hierarchy "t.f8"
// CHECK-DAG: simulation.net.decl [[WORD:[0-9]+]] {{.*}}hierarchy "t.f65"
// CHECK-DAG: simulation.net.decl [[WIDE:[0-9]+]] {{.*}}hierarchy "t.f144"
// CHECK-DAG: simulation.net.decl [[REC:[0-9]+]] {{.*}}hierarchy "t.fr"
// CHECK-DAG: simulation.net.decl [[UNI:[0-9]+]] {{.*}}hierarchy "t.fu"
// CHECK-DAG: simulation.net.decl [[ARR:[0-9]+]] {{.*}}hierarchy "t.fa"
// CHECK-DAG: simulation.net.decl [[LIST:[0-9]+]] {{.*}}hierarchy "t.fl"
// CHECK-DAG: simulation.port.decl {{.*}}source [[BIT]] net = true {{.*}}hierarchy "t.u.f1"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "t.u.k1"
// CHECK-DAG: simulation.port.decl {{.*}}source [[BYTE]] net = true {{.*}}hierarchy "t.u.f8"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "t.u.k8"
// CHECK-DAG: simulation.port.decl {{.*}}source [[WORD]] net = true {{.*}}hierarchy "t.u.f65"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "t.u.k65"
// CHECK-DAG: simulation.port.decl {{.*}}source [[WIDE]] net = true {{.*}}hierarchy "t.u.f144"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "t.u.k144"
// CHECK-DAG: simulation.port.decl {{.*}}source [[REC]] net = true {{.*}}hierarchy "t.u.fr"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "t.u.kr"
// CHECK-DAG: simulation.port.decl {{.*}}source [[UNI]] net = true {{.*}}hierarchy "t.u.fu"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "t.u.ku"
// CHECK-DAG: simulation.port.decl {{.*}}source [[ARR]] net = true {{.*}}hierarchy "t.u.fa"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "t.u.ka"
// CHECK-DAG: simulation.port.decl {{.*}}source [[LIST]] net = true {{.*}}hierarchy "t.u.fl"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "t.u.kl"
// CHECK-DAG: simulation.port.decl {{.*}}net = false {{.*}}hierarchy "t.u.fw"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "t.u.kw"

!l1 = !talos.integral<1, false, false, 0 : 0, logic>
!l3 = !talos.ranged_packed_array<2 : 0 x !l1>
!l8 = !talos.ranged_packed_array<7 : 0 x !l1>
!l65 = !talos.ranged_packed_array<64 : 0 x !l1>
!l98 = !talos.ranged_packed_array<97 : 0 x !l1>
!l144 = !talos.ranged_packed_array<143 : 0 x !l1>
!i32 = !talos.integral<32, true, false, 31 : 0, int>
!rec = !talos.source_aggregate<"$unit", true, false, false, false, false, false, 101, 101, 101, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 98 : i64, type = !l3}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, type = !l98}]>
!uni = !talos.source_aggregate<"$unit", true, true, false, false, false, false, 8, 8, 8, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, type = !l8}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, type = !l8}]>
!arr = !talos.ranged_unpacked_array<0 : 1 x !l144>
!list = !talos.ranged_unpacked_array<0 : 1 x !rec>
module {
  talos.sv.symbol.root @r <{node_id = 0 : i64}> {
    talos.sv.symbol.instance @t <{node_id = 1 : i64}> {
      talos.sv.symbol.instance_body @b <{hierarchical_name = "t", node_id = 2 : i64}> {
        talos.sv.type.packed_struct_type @trec <{node_id = 3 : i64, semantic_type = !rec}> { talos.sv.symbol.field @fa_f <{bit_offset = 98 : i64, field_index = 0 : i64, node_id = 4 : i64, semantic_type = !l3}> {} }
        talos.sv.symbol.net @f1 <{hierarchical_name = "t.f1", is_implicit = false, net_kind = 1 : i32, node_id = 10 : i64, semantic_type = !l1}> {}
        talos.sv.symbol.net @k1 <{hierarchical_name = "t.k1", is_implicit = false, net_kind = 1 : i32, node_id = 11 : i64, semantic_type = !l1}> {}
        talos.sv.symbol.net @f8 <{hierarchical_name = "t.f8", is_implicit = false, net_kind = 1 : i32, node_id = 12 : i64, semantic_type = !l8}> {}
        talos.sv.symbol.net @k8 <{hierarchical_name = "t.k8", is_implicit = false, net_kind = 1 : i32, node_id = 13 : i64, semantic_type = !l8}> {}
        talos.sv.symbol.net @f65 <{hierarchical_name = "t.f65", is_implicit = false, net_kind = 1 : i32, node_id = 14 : i64, semantic_type = !l65}> {}
        talos.sv.symbol.net @k65 <{hierarchical_name = "t.k65", is_implicit = false, net_kind = 1 : i32, node_id = 15 : i64, semantic_type = !l65}> {}
        talos.sv.symbol.net @f144 <{hierarchical_name = "t.f144", is_implicit = false, net_kind = 1 : i32, node_id = 16 : i64, semantic_type = !l144}> {}
        talos.sv.symbol.net @k144 <{hierarchical_name = "t.k144", is_implicit = false, net_kind = 1 : i32, node_id = 17 : i64, semantic_type = !l144}> {}
        talos.sv.symbol.net @fr <{hierarchical_name = "t.fr", is_implicit = false, net_kind = 1 : i32, node_id = 18 : i64, semantic_type = !rec}> {}
        talos.sv.symbol.net @kr <{hierarchical_name = "t.kr", is_implicit = false, net_kind = 1 : i32, node_id = 19 : i64, semantic_type = !rec}> {}
        talos.sv.symbol.net @fu <{hierarchical_name = "t.fu", is_implicit = false, net_kind = 1 : i32, node_id = 20 : i64, semantic_type = !uni}> {}
        talos.sv.symbol.net @ku <{hierarchical_name = "t.ku", is_implicit = false, net_kind = 1 : i32, node_id = 21 : i64, semantic_type = !uni}> {}
        talos.sv.symbol.net @fa <{hierarchical_name = "t.fa", is_implicit = false, net_kind = 1 : i32, node_id = 22 : i64, semantic_type = !arr}> {}
        talos.sv.symbol.net @ka <{hierarchical_name = "t.ka", is_implicit = false, net_kind = 1 : i32, node_id = 23 : i64, semantic_type = !arr}> {}
        talos.sv.symbol.net @fl <{hierarchical_name = "t.fl", is_implicit = false, net_kind = 1 : i32, node_id = 24 : i64, semantic_type = !list}> {}
        talos.sv.symbol.net @kl <{hierarchical_name = "t.kl", is_implicit = false, net_kind = 1 : i32, node_id = 25 : i64, semantic_type = !list}> {}
        talos.sv.symbol.variable @v <{hierarchical_name = "t.v", node_id = 26 : i64, semantic_type = !l144}> {}
        // Free (f*) and forced/monitored (k*) input ports of each type.
        talos.sv.symbol.instance @u <{hierarchical_name = "t.u", node_id = 30 : i64}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 0 : i64, formal_path = "t.u.f1", formal_symbol = @fp1, formal_type = !l1, internal_path = "t.u.f1", is_ansi = true, is_net = true, node_id = 31 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} { talos.sv.expression.named_value <{node_id = 32 : i64, referenced_path = "t.f1", referenced_symbol = @f1, semantic_type = !l1}> {} }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 1 : i64, formal_path = "t.u.k1", formal_symbol = @kp1, formal_type = !l1, internal_path = "t.u.k1", is_ansi = true, is_net = true, node_id = 33 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} { talos.sv.expression.named_value <{node_id = 34 : i64, referenced_path = "t.k1", referenced_symbol = @k1, semantic_type = !l1}> {} }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 2 : i64, formal_path = "t.u.f8", formal_symbol = @fp8, formal_type = !l8, internal_path = "t.u.f8", is_ansi = true, is_net = true, node_id = 35 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} { talos.sv.expression.named_value <{node_id = 36 : i64, referenced_path = "t.f8", referenced_symbol = @f8, semantic_type = !l8}> {} }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 3 : i64, formal_path = "t.u.k8", formal_symbol = @kp8, formal_type = !l8, internal_path = "t.u.k8", is_ansi = true, is_net = true, node_id = 37 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} { talos.sv.expression.named_value <{node_id = 38 : i64, referenced_path = "t.k8", referenced_symbol = @k8, semantic_type = !l8}> {} }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 4 : i64, formal_path = "t.u.f65", formal_symbol = @fp65, formal_type = !l65, internal_path = "t.u.f65", is_ansi = true, is_net = true, node_id = 39 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} { talos.sv.expression.named_value <{node_id = 40 : i64, referenced_path = "t.f65", referenced_symbol = @f65, semantic_type = !l65}> {} }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 5 : i64, formal_path = "t.u.k65", formal_symbol = @kp65, formal_type = !l65, internal_path = "t.u.k65", is_ansi = true, is_net = true, node_id = 41 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} { talos.sv.expression.named_value <{node_id = 42 : i64, referenced_path = "t.k65", referenced_symbol = @k65, semantic_type = !l65}> {} }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 6 : i64, formal_path = "t.u.f144", formal_symbol = @fp144, formal_type = !l144, internal_path = "t.u.f144", is_ansi = true, is_net = true, node_id = 43 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} { talos.sv.expression.named_value <{node_id = 44 : i64, referenced_path = "t.f144", referenced_symbol = @f144, semantic_type = !l144}> {} }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 7 : i64, formal_path = "t.u.k144", formal_symbol = @kp144, formal_type = !l144, internal_path = "t.u.k144", is_ansi = true, is_net = true, node_id = 45 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} { talos.sv.expression.named_value <{node_id = 46 : i64, referenced_path = "t.k144", referenced_symbol = @k144, semantic_type = !l144}> {} }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 8 : i64, formal_path = "t.u.fr", formal_symbol = @fpr, formal_type = !rec, internal_path = "t.u.fr", is_ansi = true, is_net = true, node_id = 47 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} { talos.sv.expression.named_value <{node_id = 48 : i64, referenced_path = "t.fr", referenced_symbol = @fr, semantic_type = !rec}> {} }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 9 : i64, formal_path = "t.u.kr", formal_symbol = @kpr, formal_type = !rec, internal_path = "t.u.kr", is_ansi = true, is_net = true, node_id = 49 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} { talos.sv.expression.named_value <{node_id = 50 : i64, referenced_path = "t.kr", referenced_symbol = @kr, semantic_type = !rec}> {} }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 10 : i64, formal_path = "t.u.fu", formal_symbol = @fpu, formal_type = !uni, internal_path = "t.u.fu", is_ansi = true, is_net = true, node_id = 51 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} { talos.sv.expression.named_value <{node_id = 52 : i64, referenced_path = "t.fu", referenced_symbol = @fu, semantic_type = !uni}> {} }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 11 : i64, formal_path = "t.u.ku", formal_symbol = @kpu, formal_type = !uni, internal_path = "t.u.ku", is_ansi = true, is_net = true, node_id = 53 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} { talos.sv.expression.named_value <{node_id = 54 : i64, referenced_path = "t.ku", referenced_symbol = @ku, semantic_type = !uni}> {} }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 12 : i64, formal_path = "t.u.fa", formal_symbol = @fpa, formal_type = !arr, internal_path = "t.u.fa", is_ansi = true, is_net = true, node_id = 55 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} { talos.sv.expression.named_value <{node_id = 56 : i64, referenced_path = "t.fa", referenced_symbol = @fa, semantic_type = !arr}> {} }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 13 : i64, formal_path = "t.u.ka", formal_symbol = @kpa, formal_type = !arr, internal_path = "t.u.ka", is_ansi = true, is_net = true, node_id = 57 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} { talos.sv.expression.named_value <{node_id = 58 : i64, referenced_path = "t.ka", referenced_symbol = @ka, semantic_type = !arr}> {} }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 14 : i64, formal_path = "t.u.fl", formal_symbol = @fpl, formal_type = !list, internal_path = "t.u.fl", is_ansi = true, is_net = true, node_id = 59 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} { talos.sv.expression.named_value <{node_id = 60 : i64, referenced_path = "t.fl", referenced_symbol = @fl, semantic_type = !list}> {} }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 15 : i64, formal_path = "t.u.kl", formal_symbol = @kpl, formal_type = !list, internal_path = "t.u.kl", is_ansi = true, is_net = true, node_id = 61 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} { talos.sv.expression.named_value <{node_id = 62 : i64, referenced_path = "t.kl", referenced_symbol = @kl, semantic_type = !list}> {} }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 16 : i64, formal_path = "t.u.fw", formal_symbol = @fpw, formal_type = !l144, internal_path = "t.u.fw", is_ansi = true, is_net = true, node_id = 63 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} { talos.sv.expression.named_value <{node_id = 64 : i64, referenced_path = "t.v", referenced_symbol = @v, semantic_type = !l144}> {} }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 17 : i64, formal_path = "t.u.kw", formal_symbol = @kpw, formal_type = !l144, internal_path = "t.u.kw", is_ansi = true, is_net = true, node_id = 65 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} { talos.sv.expression.named_value <{node_id = 66 : i64, referenced_path = "t.v", referenced_symbol = @v, semantic_type = !l144}> {} }
          talos.sv.symbol.instance_body @ub <{hierarchical_name = "t.u", node_id = 69 : i64}> {
            talos.sv.symbol.port @fp1 <{direction = 0 : i32, node_id = 70 : i64, semantic_type = !l1}> {}
            talos.sv.symbol.net @fn1 <{hierarchical_name = "t.u.f1", is_implicit = false, net_kind = 1 : i32, node_id = 71 : i64, semantic_type = !l1}> attributes {inferred_input_net} {}
            talos.sv.symbol.port @kp1 <{direction = 0 : i32, node_id = 72 : i64, semantic_type = !l1}> {}
            talos.sv.symbol.net @kn1 <{hierarchical_name = "t.u.k1", is_implicit = false, net_kind = 1 : i32, node_id = 73 : i64, semantic_type = !l1}> attributes {inferred_input_net} {}
            talos.sv.symbol.port @fp8 <{direction = 0 : i32, node_id = 74 : i64, semantic_type = !l8}> {}
            talos.sv.symbol.net @fn8 <{hierarchical_name = "t.u.f8", is_implicit = false, net_kind = 1 : i32, node_id = 75 : i64, semantic_type = !l8}> attributes {inferred_input_net} {}
            talos.sv.symbol.port @kp8 <{direction = 0 : i32, node_id = 76 : i64, semantic_type = !l8}> {}
            talos.sv.symbol.net @kn8 <{hierarchical_name = "t.u.k8", is_implicit = false, net_kind = 1 : i32, node_id = 77 : i64, semantic_type = !l8}> attributes {inferred_input_net} {}
            talos.sv.symbol.port @fp65 <{direction = 0 : i32, node_id = 78 : i64, semantic_type = !l65}> {}
            talos.sv.symbol.net @fn65 <{hierarchical_name = "t.u.f65", is_implicit = false, net_kind = 1 : i32, node_id = 79 : i64, semantic_type = !l65}> attributes {inferred_input_net} {}
            talos.sv.symbol.port @kp65 <{direction = 0 : i32, node_id = 80 : i64, semantic_type = !l65}> {}
            talos.sv.symbol.net @kn65 <{hierarchical_name = "t.u.k65", is_implicit = false, net_kind = 1 : i32, node_id = 81 : i64, semantic_type = !l65}> attributes {inferred_input_net} {}
            talos.sv.symbol.port @fp144 <{direction = 0 : i32, node_id = 82 : i64, semantic_type = !l144}> {}
            talos.sv.symbol.net @fn144 <{hierarchical_name = "t.u.f144", is_implicit = false, net_kind = 1 : i32, node_id = 83 : i64, semantic_type = !l144}> attributes {inferred_input_net} {}
            talos.sv.symbol.port @kp144 <{direction = 0 : i32, node_id = 84 : i64, semantic_type = !l144}> {}
            talos.sv.symbol.net @kn144 <{hierarchical_name = "t.u.k144", is_implicit = false, net_kind = 1 : i32, node_id = 85 : i64, semantic_type = !l144}> attributes {inferred_input_net} {}
            talos.sv.symbol.port @fpr <{direction = 0 : i32, node_id = 86 : i64, semantic_type = !rec}> {}
            talos.sv.symbol.net @fnr <{hierarchical_name = "t.u.fr", is_implicit = false, net_kind = 1 : i32, node_id = 87 : i64, semantic_type = !rec}> attributes {inferred_input_net} {}
            talos.sv.symbol.port @kpr <{direction = 0 : i32, node_id = 88 : i64, semantic_type = !rec}> {}
            talos.sv.symbol.net @knr <{hierarchical_name = "t.u.kr", is_implicit = false, net_kind = 1 : i32, node_id = 89 : i64, semantic_type = !rec}> attributes {inferred_input_net} {}
            talos.sv.symbol.port @fpu <{direction = 0 : i32, node_id = 90 : i64, semantic_type = !uni}> {}
            talos.sv.symbol.net @fnu <{hierarchical_name = "t.u.fu", is_implicit = false, net_kind = 1 : i32, node_id = 91 : i64, semantic_type = !uni}> attributes {inferred_input_net} {}
            talos.sv.symbol.port @kpu <{direction = 0 : i32, node_id = 92 : i64, semantic_type = !uni}> {}
            talos.sv.symbol.net @knu <{hierarchical_name = "t.u.ku", is_implicit = false, net_kind = 1 : i32, node_id = 93 : i64, semantic_type = !uni}> attributes {inferred_input_net} {}
            talos.sv.symbol.port @fpa <{direction = 0 : i32, node_id = 94 : i64, semantic_type = !arr}> {}
            talos.sv.symbol.net @fna <{hierarchical_name = "t.u.fa", is_implicit = false, net_kind = 1 : i32, node_id = 95 : i64, semantic_type = !arr}> attributes {inferred_input_net} {}
            talos.sv.symbol.port @kpa <{direction = 0 : i32, node_id = 96 : i64, semantic_type = !arr}> {}
            talos.sv.symbol.net @kna <{hierarchical_name = "t.u.ka", is_implicit = false, net_kind = 1 : i32, node_id = 97 : i64, semantic_type = !arr}> attributes {inferred_input_net} {}
            talos.sv.symbol.port @fpl <{direction = 0 : i32, node_id = 98 : i64, semantic_type = !list}> {}
            talos.sv.symbol.net @fnl <{hierarchical_name = "t.u.fl", is_implicit = false, net_kind = 1 : i32, node_id = 99 : i64, semantic_type = !list}> attributes {inferred_input_net} {}
            talos.sv.symbol.port @kpl <{direction = 0 : i32, node_id = 100 : i64, semantic_type = !list}> {}
            talos.sv.symbol.net @knl <{hierarchical_name = "t.u.kl", is_implicit = false, net_kind = 1 : i32, node_id = 101 : i64, semantic_type = !list}> attributes {inferred_input_net} {}
            talos.sv.symbol.port @fpw <{direction = 0 : i32, node_id = 102 : i64, semantic_type = !l144}> {}
            talos.sv.symbol.net @fnw <{hierarchical_name = "t.u.fw", is_implicit = false, net_kind = 1 : i32, node_id = 103 : i64, semantic_type = !l144}> {}
            talos.sv.symbol.port @kpw <{direction = 0 : i32, node_id = 104 : i64, semantic_type = !l144}> {}
            talos.sv.symbol.net @knw <{hierarchical_name = "t.u.kw", is_implicit = false, net_kind = 1 : i32, node_id = 105 : i64, semantic_type = !l144}> {}
          }
        }
        talos.sv.symbol.procedural_block @init <{hierarchical_name = "t", node_id = 110 : i64, procedure_kind = 0 : i32}> {
          talos.sv.statement.list <{node_id = 111 : i64}> {
            talos.sv.statement.procedural_assign <{is_force = true, node_id = 112 : i64}> { talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 113 : i64, semantic_type = !l1}> { talos.sv.expression.named_value <{node_id = 114 : i64, referenced_path = "t.k1", referenced_symbol = @k1, semantic_type = !l1}> {} talos.sv.expression.integer_literal <{constant_value = "1'b1", node_id = 115 : i64, semantic_type = !l1}> {} } }
            talos.sv.statement.procedural_assign <{is_force = true, node_id = 116 : i64}> { talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 117 : i64, semantic_type = !l8}> { talos.sv.expression.named_value <{node_id = 118 : i64, referenced_path = "t.k8", referenced_symbol = @k8, semantic_type = !l8}> {} talos.sv.expression.integer_literal <{constant_value = "8'd1", node_id = 119 : i64, semantic_type = !l8}> {} } }
            talos.sv.statement.procedural_assign <{is_force = true, node_id = 120 : i64}> { talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 121 : i64, semantic_type = !l65}> { talos.sv.expression.named_value <{node_id = 122 : i64, referenced_path = "t.k65", referenced_symbol = @k65, semantic_type = !l65}> {} talos.sv.expression.integer_literal <{constant_value = "65'h1", node_id = 123 : i64, semantic_type = !l65}> {} } }
            talos.sv.statement.procedural_assign <{is_force = true, node_id = 124 : i64}> { talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 125 : i64, semantic_type = !l144}> { talos.sv.expression.named_value <{node_id = 126 : i64, referenced_path = "t.k144", referenced_symbol = @k144, semantic_type = !l144}> {} talos.sv.expression.integer_literal <{constant_value = "144'h1", node_id = 127 : i64, semantic_type = !l144}> {} } }
            talos.sv.statement.procedural_assign <{is_force = true, node_id = 128 : i64}> { talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 129 : i64, semantic_type = !rec}> { talos.sv.expression.named_value <{node_id = 130 : i64, referenced_path = "t.kr", referenced_symbol = @kr, semantic_type = !rec}> {} talos.sv.expression.integer_literal <{constant_value = "101'h1", node_id = 131 : i64, semantic_type = !rec}> {} } }
            talos.sv.statement.procedural_assign <{is_force = true, node_id = 132 : i64}> { talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 133 : i64, semantic_type = !uni}> { talos.sv.expression.named_value <{node_id = 134 : i64, referenced_path = "t.ku", referenced_symbol = @ku, semantic_type = !uni}> {} talos.sv.expression.integer_literal <{constant_value = "8'd1", node_id = 135 : i64, semantic_type = !uni}> {} } }
            talos.sv.statement.procedural_assign <{is_force = true, node_id = 136 : i64}> { talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 137 : i64, semantic_type = !l144}> { talos.sv.expression.hierarchical_value <{node_id = 138 : i64, referenced_path = "t.u.kw", referenced_symbol = @knw, semantic_type = !l144}> {} talos.sv.expression.integer_literal <{constant_value = "144'h1", node_id = 139 : i64, semantic_type = !l144}> {} } }
            talos.sv.statement.expression_statement <{node_id = 140 : i64}> {
              talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "$monitor", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 141 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32}> {
                talos.sv.expression.element_select <{node_id = 142 : i64, semantic_type = !l1}> {
                  talos.sv.expression.element_select <{node_id = 143 : i64, semantic_type = !l144}> { talos.sv.expression.named_value <{node_id = 144 : i64, referenced_path = "t.ka", referenced_symbol = @ka, semantic_type = !arr}> {} talos.sv.expression.integer_literal <{constant_value = "0", node_id = 145 : i64, semantic_type = !i32}> {} }
                  talos.sv.expression.integer_literal <{constant_value = "1", node_id = 146 : i64, semantic_type = !i32}> {}
                }
                talos.sv.expression.member_access <{node_id = 147 : i64, referenced_path = ".a", referenced_symbol = @fa_f, semantic_type = !l3}> {
                  talos.sv.expression.element_select <{node_id = 148 : i64, semantic_type = !rec}> { talos.sv.expression.named_value <{node_id = 149 : i64, referenced_path = "t.kl", referenced_symbol = @kl, semantic_type = !list}> {} talos.sv.expression.integer_literal <{constant_value = "1", node_id = 150 : i64, semantic_type = !i32}> {} }
                }
              }
            }
          }
        }
      }
    }
  }
}
