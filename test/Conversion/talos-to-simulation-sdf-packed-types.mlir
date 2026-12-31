// RUN: talos-opt %s --lower-talos-to-sim=opt-level=0 | FileCheck %s

// SDF INTERCONNECT and PORT delays hold for input ports of every packed type
// (IEEE 1800-2023 32.4.4, 7.2.1, 7.3.1, 7.4.1): structs (s), unions (u) and
// arrays (v) with four or two states and 40, 100 and 200 bits. Each port has
// delay 3n, error limit 2n and reject limit n. A late $sdf_annotate call finds
// each port's registration and, for nets, its driving output port (os4_40,
// ou4_40, ov4_40). Only net loads get a directed pass switch.

!b = !talos.integral<1, false, false, 0 : 0, bit>
!l = !talos.integral<1, false, true, 0 : 0, logic>
!s4_40 = !talos.source_aggregate<"$unit", true, false, false, false, true, false, 40, 40, 40, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 8 : i64, type = !talos.ranged_packed_array<31 : 0 x !l>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, type = !talos.ranged_packed_array<7 : 0 x !l>}]>
!s4_100 = !talos.source_aggregate<"$unit", true, false, false, false, true, false, 100, 100, 100, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 8 : i64, type = !talos.ranged_packed_array<91 : 0 x !l>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, type = !talos.ranged_packed_array<7 : 0 x !l>}]>
!s4_200 = !talos.source_aggregate<"$unit", true, false, false, false, true, false, 200, 200, 200, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 8 : i64, type = !talos.ranged_packed_array<191 : 0 x !l>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, type = !talos.ranged_packed_array<7 : 0 x !l>}]>
!s2_40 = !talos.source_aggregate<"$unit", true, false, false, false, false, false, 40, 40, 40, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 8 : i64, type = !talos.ranged_packed_array<31 : 0 x !b>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, type = !talos.ranged_packed_array<7 : 0 x !b>}]>
!s2_100 = !talos.source_aggregate<"$unit", true, false, false, false, false, false, 100, 100, 100, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 8 : i64, type = !talos.ranged_packed_array<91 : 0 x !b>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, type = !talos.ranged_packed_array<7 : 0 x !b>}]>
!s2_200 = !talos.source_aggregate<"$unit", true, false, false, false, false, false, 200, 200, 200, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 8 : i64, type = !talos.ranged_packed_array<191 : 0 x !b>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, type = !talos.ranged_packed_array<7 : 0 x !b>}]>
!u4_40 = !talos.source_aggregate<"$unit", true, true, false, false, true, false, 40, 40, 40, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, type = !talos.ranged_packed_array<39 : 0 x !l>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, type = !talos.ranged_packed_array<9 : 0 x !talos.ranged_packed_array<3 : 0 x !l>>}]>
!u4_100 = !talos.source_aggregate<"$unit", true, true, false, false, true, false, 100, 100, 100, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, type = !talos.ranged_packed_array<99 : 0 x !l>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, type = !talos.ranged_packed_array<24 : 0 x !talos.ranged_packed_array<3 : 0 x !l>>}]>
!u4_200 = !talos.source_aggregate<"$unit", true, true, false, false, true, false, 200, 200, 200, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, type = !talos.ranged_packed_array<199 : 0 x !l>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, type = !talos.ranged_packed_array<49 : 0 x !talos.ranged_packed_array<3 : 0 x !l>>}]>
!u2_40 = !talos.source_aggregate<"$unit", true, true, false, false, false, false, 40, 40, 40, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, type = !talos.ranged_packed_array<39 : 0 x !b>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, type = !talos.ranged_packed_array<9 : 0 x !talos.ranged_packed_array<3 : 0 x !b>>}]>
!u2_100 = !talos.source_aggregate<"$unit", true, true, false, false, false, false, 100, 100, 100, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, type = !talos.ranged_packed_array<99 : 0 x !b>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, type = !talos.ranged_packed_array<24 : 0 x !talos.ranged_packed_array<3 : 0 x !b>>}]>
!u2_200 = !talos.source_aggregate<"$unit", true, true, false, false, false, false, 200, 200, 200, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, type = !talos.ranged_packed_array<199 : 0 x !b>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, type = !talos.ranged_packed_array<49 : 0 x !talos.ranged_packed_array<3 : 0 x !b>>}]>
!v4_40 = !talos.ranged_packed_array<9 : 0 x !talos.ranged_packed_array<3 : 0 x !l>>
!v4_100 = !talos.ranged_packed_array<24 : 0 x !talos.ranged_packed_array<3 : 0 x !l>>
!v4_200 = !talos.ranged_packed_array<49 : 0 x !talos.ranged_packed_array<3 : 0 x !l>>
!v2_40 = !talos.ranged_packed_array<9 : 0 x !talos.ranged_packed_array<3 : 0 x !b>>
!v2_100 = !talos.ranged_packed_array<24 : 0 x !talos.ranged_packed_array<3 : 0 x !b>>
!v2_200 = !talos.ranged_packed_array<49 : 0 x !talos.ranged_packed_array<3 : 0 x !b>>
#d1 = array<i64: 0, 0, 40, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2>
#d2 = array<i64: 2, 0, 40, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4>
#d3 = array<i64: 4, 0, 40, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6>
#d4 = array<i64: 7, 0, 100, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8>
#d5 = array<i64: 8, 0, 100, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10>
#d6 = array<i64: 9, 0, 100, 18, 18, 18, 18, 18, 18, 18, 18, 18, 18, 18, 18, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12>
#d7 = array<i64: 10, 0, 200, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14>
#d8 = array<i64: 11, 0, 200, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16>
#d9 = array<i64: 12, 0, 200, 27, 27, 27, 27, 27, 27, 27, 27, 27, 27, 27, 27, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 18, 18, 18, 18, 18, 18, 18, 18, 18, 18, 18, 18>
#d10 = array<i64: 6, 0, 40, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20>
#d11 = array<i64: 13, 0, 40, 33, 33, 33, 33, 33, 33, 33, 33, 33, 33, 33, 33, 11, 11, 11, 11, 11, 11, 11, 11, 11, 11, 11, 11, 22, 22, 22, 22, 22, 22, 22, 22, 22, 22, 22, 22>
#d12 = array<i64: 14, 0, 40, 36, 36, 36, 36, 36, 36, 36, 36, 36, 36, 36, 36, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24>
#d13 = array<i64: 15, 0, 100, 39, 39, 39, 39, 39, 39, 39, 39, 39, 39, 39, 39, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26>
#d14 = array<i64: 16, 0, 100, 42, 42, 42, 42, 42, 42, 42, 42, 42, 42, 42, 42, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28>
#d15 = array<i64: 17, 0, 100, 45, 45, 45, 45, 45, 45, 45, 45, 45, 45, 45, 45, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30>
#d16 = array<i64: 18, 0, 200, 48, 48, 48, 48, 48, 48, 48, 48, 48, 48, 48, 48, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 32, 32, 32, 32, 32, 32, 32, 32, 32, 32, 32, 32>
#d17 = array<i64: 19, 0, 200, 51, 51, 51, 51, 51, 51, 51, 51, 51, 51, 51, 51, 17, 17, 17, 17, 17, 17, 17, 17, 17, 17, 17, 17, 34, 34, 34, 34, 34, 34, 34, 34, 34, 34, 34, 34>
#d18 = array<i64: 20, 0, 200, 54, 54, 54, 54, 54, 54, 54, 54, 54, 54, 54, 54, 18, 18, 18, 18, 18, 18, 18, 18, 18, 18, 18, 18, 36, 36, 36, 36, 36, 36, 36, 36, 36, 36, 36, 36>

// CHECK-COUNT-9: simulation.net.pass.decl {{.*}}directed = true
// CHECK-NOT: simulation.net.pass.decl
// CHECK: procedural.register {{.*}}delays = array<i64: 39, {{.*}}output_width = 100 : i64, pulse_error = array<i64: 26, {{.*}}pulse_reject = array<i64: 13, {{.*}} : !simulation.ref<!simulation.packed_struct<{{.*}}<91 : 0 x i1>
// CHECK: procedural.register {{.*}}delays = array<i64: 48, {{.*}}output_width = 200 : i64, pulse_error = array<i64: 32, {{.*}}pulse_reject = array<i64: 16, {{.*}} : !simulation.ref<!simulation.packed_struct<{{.*}}<191 : 0 x i1>
// CHECK: procedural.register {{.*}}delays = array<i64: 30, {{.*}}output_width = 40 : i64, pulse_error = array<i64: 20, {{.*}}pulse_reject = array<i64: 10, {{.*}} : !simulation.ref<!simulation.packed_struct<{{.*}}<31 : 0 x i1>
// CHECK: procedural.register {{.*}}delays = array<i64: 12, {{.*}}output_width = 100 : i64, pulse_error = array<i64: 8, {{.*}}pulse_reject = array<i64: 4, {{.*}} : !simulation.net<!simulation.packed_struct<{{.*}}<91 : 0 x !simulation.logic<1>>
// CHECK: procedural.register {{.*}}delays = array<i64: 21, {{.*}}output_width = 200 : i64, pulse_error = array<i64: 14, {{.*}}pulse_reject = array<i64: 7, {{.*}} : !simulation.net<!simulation.packed_struct<{{.*}}<191 : 0 x !simulation.logic<1>>
// CHECK: procedural.register {{.*}}delays = array<i64: 3, {{.*}}output_width = 40 : i64, pulse_error = array<i64: 2, {{.*}}pulse_reject = array<i64: 1, {{.*}} : !simulation.net<!simulation.packed_struct<{{.*}}<31 : 0 x !simulation.logic<1>>
// CHECK: procedural.register {{.*}}delays = array<i64: 42, {{.*}}output_width = 100 : i64, pulse_error = array<i64: 28, {{.*}}pulse_reject = array<i64: 14, {{.*}} : !simulation.ref<!simulation.packed_union<{{.*}}<99 : 0 x i1>
// CHECK: procedural.register {{.*}}delays = array<i64: 51, {{.*}}output_width = 200 : i64, pulse_error = array<i64: 34, {{.*}}pulse_reject = array<i64: 17, {{.*}} : !simulation.ref<!simulation.packed_union<{{.*}}<199 : 0 x i1>
// CHECK: procedural.register {{.*}}delays = array<i64: 33, {{.*}}output_width = 40 : i64, pulse_error = array<i64: 22, {{.*}}pulse_reject = array<i64: 11, {{.*}} : !simulation.ref<!simulation.packed_union<{{.*}}<39 : 0 x i1>
// CHECK: procedural.register {{.*}}delays = array<i64: 15, {{.*}}output_width = 100 : i64, pulse_error = array<i64: 10, {{.*}}pulse_reject = array<i64: 5, {{.*}} : !simulation.net<!simulation.packed_union<{{.*}}<99 : 0 x !simulation.logic<1>>
// CHECK: procedural.register {{.*}}delays = array<i64: 24, {{.*}}output_width = 200 : i64, pulse_error = array<i64: 16, {{.*}}pulse_reject = array<i64: 8, {{.*}} : !simulation.net<!simulation.packed_union<{{.*}}<199 : 0 x !simulation.logic<1>>
// CHECK: procedural.register {{.*}}delays = array<i64: 6, {{.*}}output_width = 40 : i64, pulse_error = array<i64: 4, {{.*}}pulse_reject = array<i64: 2, {{.*}} : !simulation.net<!simulation.packed_union<{{.*}}<39 : 0 x !simulation.logic<1>>
// CHECK: procedural.register {{.*}}delays = array<i64: 45, {{.*}}output_width = 100 : i64, pulse_error = array<i64: 30, {{.*}}pulse_reject = array<i64: 15, {{.*}} : !simulation.ref<!simulation.packed_array<24 : 0 x !simulation.packed_array<3 : 0 x i1>>
// CHECK: procedural.register {{.*}}delays = array<i64: 54, {{.*}}output_width = 200 : i64, pulse_error = array<i64: 36, {{.*}}pulse_reject = array<i64: 18, {{.*}} : !simulation.ref<!simulation.packed_array<49 : 0 x !simulation.packed_array<3 : 0 x i1>>
// CHECK: procedural.register {{.*}}delays = array<i64: 36, {{.*}}output_width = 40 : i64, pulse_error = array<i64: 24, {{.*}}pulse_reject = array<i64: 12, {{.*}} : !simulation.ref<!simulation.packed_array<9 : 0 x !simulation.packed_array<3 : 0 x i1>>
// CHECK: procedural.register {{.*}}delays = array<i64: 18, {{.*}}output_width = 100 : i64, pulse_error = array<i64: 12, {{.*}}pulse_reject = array<i64: 6, {{.*}} : !simulation.net<!simulation.packed_array<24 : 0 x !simulation.packed_array<3 : 0 x !simulation.logic<1>>>
// CHECK: procedural.register {{.*}}delays = array<i64: 27, {{.*}}output_width = 200 : i64, pulse_error = array<i64: 18, {{.*}}pulse_reject = array<i64: 9, {{.*}} : !simulation.net<!simulation.packed_array<49 : 0 x !simulation.packed_array<3 : 0 x !simulation.logic<1>>>
// CHECK: procedural.register {{.*}}delays = array<i64: 9, {{.*}}output_width = 40 : i64, pulse_error = array<i64: 6, {{.*}}pulse_reject = array<i64: 3, {{.*}} : !simulation.net<!simulation.packed_array<9 : 0 x !simulation.packed_array<3 : 0 x !simulation.logic<1>>>
// CHECK-NOT: procedural.register
// CHECK: sdf_annotate {{.*}}1 6:is4_400 1 1 1 0 1 1 1 0 0 0 1 5 1 6:os4_401
// CHECK-SAME: 1 6:iu4_400 1 1 1 0 1 3 1 0 0 0 1 11 1 6:ou4_401
// CHECK-SAME: 1 6:iv4_400 1 1 1 0 1 5 1 0 0 0 1 17 1 6:ov4_401
// CHECK-SAME: 1 6:is2_400 1 1 1 0 0 0 1 0 1 2 0

module {
  talos.sv.symbol.root @r <{node_id = 1 : i64}> attributes {sdf_table = "2 1 100 100 2 3:top3:top1 1 5:top.l4:load1 1 0 0 7 1 6:is4_400 1 1 1 0 0 0 0 0 0 1 6:os4_401 1 0 0 0 0 0 0 0 0 1 6:iu4_400 1 1 1 0 0 0 0 0 0 1 6:ou4_401 1 0 0 0 0 0 0 0 0 1 6:iv4_400 1 1 1 0 0 0 0 0 0 1 6:ov4_401 1 0 0 0 0 0 0 0 0 1 6:is2_400 1 1 1 0 0 0 0 0 0 0 1 0 1 1 0:1 0 0 0 0 0 "} {
    talos.sv.symbol.instance @t <{node_id = 2 : i64}> {
      talos.sv.symbol.instance_body @tb <{name = "top", node_id = 3 : i64}> attributes {time_precision_fs = 1 : i64, time_unit_fs = 1 : i64} {
        talos.sv.symbol.net @ns4_40 <{hierarchical_name = "top.ns4_40", is_implicit = false, net_kind = 1 : i32, node_id = 10 : i64, semantic_type = !s4_40}> {}
        talos.sv.symbol.net @nu4_40 <{hierarchical_name = "top.nu4_40", is_implicit = false, net_kind = 1 : i32, node_id = 11 : i64, semantic_type = !u4_40}> {}
        talos.sv.symbol.net @nv4_40 <{hierarchical_name = "top.nv4_40", is_implicit = false, net_kind = 1 : i32, node_id = 12 : i64, semantic_type = !v4_40}> {}
        talos.sv.symbol.net @ns4_100 <{hierarchical_name = "top.ns4_100", is_implicit = false, net_kind = 1 : i32, node_id = 13 : i64, semantic_type = !s4_100}> {}
        talos.sv.symbol.net @nu4_100 <{hierarchical_name = "top.nu4_100", is_implicit = false, net_kind = 1 : i32, node_id = 14 : i64, semantic_type = !u4_100}> {}
        talos.sv.symbol.net @nv4_100 <{hierarchical_name = "top.nv4_100", is_implicit = false, net_kind = 1 : i32, node_id = 15 : i64, semantic_type = !v4_100}> {}
        talos.sv.symbol.net @ns4_200 <{hierarchical_name = "top.ns4_200", is_implicit = false, net_kind = 1 : i32, node_id = 16 : i64, semantic_type = !s4_200}> {}
        talos.sv.symbol.net @nu4_200 <{hierarchical_name = "top.nu4_200", is_implicit = false, net_kind = 1 : i32, node_id = 17 : i64, semantic_type = !u4_200}> {}
        talos.sv.symbol.net @nv4_200 <{hierarchical_name = "top.nv4_200", is_implicit = false, net_kind = 1 : i32, node_id = 18 : i64, semantic_type = !v4_200}> {}
        talos.sv.symbol.variable @ns2_40 <{lifetime = 1 : i32, name = "ns2_40", node_id = 19 : i64, semantic_type = !s2_40}> {}
        talos.sv.symbol.variable @nu2_40 <{lifetime = 1 : i32, name = "nu2_40", node_id = 20 : i64, semantic_type = !u2_40}> {}
        talos.sv.symbol.variable @nv2_40 <{lifetime = 1 : i32, name = "nv2_40", node_id = 21 : i64, semantic_type = !v2_40}> {}
        talos.sv.symbol.variable @ns2_100 <{lifetime = 1 : i32, name = "ns2_100", node_id = 22 : i64, semantic_type = !s2_100}> {}
        talos.sv.symbol.variable @nu2_100 <{lifetime = 1 : i32, name = "nu2_100", node_id = 23 : i64, semantic_type = !u2_100}> {}
        talos.sv.symbol.variable @nv2_100 <{lifetime = 1 : i32, name = "nv2_100", node_id = 24 : i64, semantic_type = !v2_100}> {}
        talos.sv.symbol.variable @ns2_200 <{lifetime = 1 : i32, name = "ns2_200", node_id = 25 : i64, semantic_type = !s2_200}> {}
        talos.sv.symbol.variable @nu2_200 <{lifetime = 1 : i32, name = "nu2_200", node_id = 26 : i64, semantic_type = !u2_200}> {}
        talos.sv.symbol.variable @nv2_200 <{lifetime = 1 : i32, name = "nv2_200", node_id = 27 : i64, semantic_type = !v2_200}> {}
        talos.sv.symbol.instance @l <{name = "l", node_id = 28 : i64}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 0 : i64, formal_path = "top.l.is4_40", formal_symbol = @r::@t::@tb::@l::@lb::@p0, formal_type = !s4_40, internal_path = "top.l.is4_40", is_ansi = true, is_net = true, node_id = 30 : i64, provenance = 1 : i32}> attributes {sdf_interconnect = #d1, sdf_row = 0 : i32} {} {
            talos.sv.expression.named_value <{node_id = 31 : i64, referenced_path = "top.ns4_40", referenced_symbol = @r::@t::@tb::@ns4_40, semantic_type = !s4_40}> {}
          }
          talos.sv.port.connection <{actual_is_constant = false, direction = 1 : i32, formal_ordinal = 1 : i64, formal_path = "top.l.os4_40", formal_symbol = @r::@t::@tb::@l::@lb::@p1, formal_type = !s4_40, internal_path = "top.l.os4_40", is_ansi = true, is_net = true, node_id = 32 : i64, provenance = 1 : i32}> attributes {sdf_row = 1 : i32} {} {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 33 : i64, semantic_type = !s4_40}> {
              talos.sv.expression.named_value <{node_id = 34 : i64, referenced_path = "top.ns4_40", referenced_symbol = @r::@t::@tb::@ns4_40, semantic_type = !s4_40}> {}
              talos.sv.expression.empty_argument <{node_id = 35 : i64, semantic_type = !s4_40}> {}
            }
          }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 2 : i64, formal_path = "top.l.iu4_40", formal_symbol = @r::@t::@tb::@l::@lb::@p2, formal_type = !u4_40, internal_path = "top.l.iu4_40", is_ansi = true, is_net = true, node_id = 36 : i64, provenance = 1 : i32}> attributes {sdf_interconnect = #d2, sdf_row = 2 : i32} {} {
            talos.sv.expression.named_value <{node_id = 37 : i64, referenced_path = "top.nu4_40", referenced_symbol = @r::@t::@tb::@nu4_40, semantic_type = !u4_40}> {}
          }
          talos.sv.port.connection <{actual_is_constant = false, direction = 1 : i32, formal_ordinal = 3 : i64, formal_path = "top.l.ou4_40", formal_symbol = @r::@t::@tb::@l::@lb::@p3, formal_type = !u4_40, internal_path = "top.l.ou4_40", is_ansi = true, is_net = true, node_id = 38 : i64, provenance = 1 : i32}> attributes {sdf_row = 3 : i32} {} {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 39 : i64, semantic_type = !u4_40}> {
              talos.sv.expression.named_value <{node_id = 40 : i64, referenced_path = "top.nu4_40", referenced_symbol = @r::@t::@tb::@nu4_40, semantic_type = !u4_40}> {}
              talos.sv.expression.empty_argument <{node_id = 41 : i64, semantic_type = !u4_40}> {}
            }
          }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 4 : i64, formal_path = "top.l.iv4_40", formal_symbol = @r::@t::@tb::@l::@lb::@p4, formal_type = !v4_40, internal_path = "top.l.iv4_40", is_ansi = true, is_net = true, node_id = 42 : i64, provenance = 1 : i32}> attributes {sdf_interconnect = #d3, sdf_row = 4 : i32} {} {
            talos.sv.expression.named_value <{node_id = 43 : i64, referenced_path = "top.nv4_40", referenced_symbol = @r::@t::@tb::@nv4_40, semantic_type = !v4_40}> {}
          }
          talos.sv.port.connection <{actual_is_constant = false, direction = 1 : i32, formal_ordinal = 5 : i64, formal_path = "top.l.ov4_40", formal_symbol = @r::@t::@tb::@l::@lb::@p5, formal_type = !v4_40, internal_path = "top.l.ov4_40", is_ansi = true, is_net = true, node_id = 44 : i64, provenance = 1 : i32}> attributes {sdf_row = 5 : i32} {} {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 45 : i64, semantic_type = !v4_40}> {
              talos.sv.expression.named_value <{node_id = 46 : i64, referenced_path = "top.nv4_40", referenced_symbol = @r::@t::@tb::@nv4_40, semantic_type = !v4_40}> {}
              talos.sv.expression.empty_argument <{node_id = 47 : i64, semantic_type = !v4_40}> {}
            }
          }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 6 : i64, formal_path = "top.l.is4_100", formal_symbol = @r::@t::@tb::@l::@lb::@p6, formal_type = !s4_100, internal_path = "top.l.is4_100", is_ansi = true, is_net = true, node_id = 48 : i64, provenance = 1 : i32}> attributes {sdf_interconnect = #d4} {} {
            talos.sv.expression.named_value <{node_id = 49 : i64, referenced_path = "top.ns4_100", referenced_symbol = @r::@t::@tb::@ns4_100, semantic_type = !s4_100}> {}
          }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 7 : i64, formal_path = "top.l.iu4_100", formal_symbol = @r::@t::@tb::@l::@lb::@p7, formal_type = !u4_100, internal_path = "top.l.iu4_100", is_ansi = true, is_net = true, node_id = 50 : i64, provenance = 1 : i32}> attributes {sdf_interconnect = #d5} {} {
            talos.sv.expression.named_value <{node_id = 51 : i64, referenced_path = "top.nu4_100", referenced_symbol = @r::@t::@tb::@nu4_100, semantic_type = !u4_100}> {}
          }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 8 : i64, formal_path = "top.l.iv4_100", formal_symbol = @r::@t::@tb::@l::@lb::@p8, formal_type = !v4_100, internal_path = "top.l.iv4_100", is_ansi = true, is_net = true, node_id = 52 : i64, provenance = 1 : i32}> attributes {sdf_interconnect = #d6} {} {
            talos.sv.expression.named_value <{node_id = 53 : i64, referenced_path = "top.nv4_100", referenced_symbol = @r::@t::@tb::@nv4_100, semantic_type = !v4_100}> {}
          }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 9 : i64, formal_path = "top.l.is4_200", formal_symbol = @r::@t::@tb::@l::@lb::@p9, formal_type = !s4_200, internal_path = "top.l.is4_200", is_ansi = true, is_net = true, node_id = 54 : i64, provenance = 1 : i32}> attributes {sdf_interconnect = #d7} {} {
            talos.sv.expression.named_value <{node_id = 55 : i64, referenced_path = "top.ns4_200", referenced_symbol = @r::@t::@tb::@ns4_200, semantic_type = !s4_200}> {}
          }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 10 : i64, formal_path = "top.l.iu4_200", formal_symbol = @r::@t::@tb::@l::@lb::@p10, formal_type = !u4_200, internal_path = "top.l.iu4_200", is_ansi = true, is_net = true, node_id = 56 : i64, provenance = 1 : i32}> attributes {sdf_interconnect = #d8} {} {
            talos.sv.expression.named_value <{node_id = 57 : i64, referenced_path = "top.nu4_200", referenced_symbol = @r::@t::@tb::@nu4_200, semantic_type = !u4_200}> {}
          }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 11 : i64, formal_path = "top.l.iv4_200", formal_symbol = @r::@t::@tb::@l::@lb::@p11, formal_type = !v4_200, internal_path = "top.l.iv4_200", is_ansi = true, is_net = true, node_id = 58 : i64, provenance = 1 : i32}> attributes {sdf_interconnect = #d9} {} {
            talos.sv.expression.named_value <{node_id = 59 : i64, referenced_path = "top.nv4_200", referenced_symbol = @r::@t::@tb::@nv4_200, semantic_type = !v4_200}> {}
          }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 12 : i64, formal_path = "top.l.is2_40", formal_symbol = @r::@t::@tb::@l::@lb::@p12, formal_type = !s2_40, internal_path = "top.l.is2_40", is_ansi = true, is_net = false, node_id = 60 : i64, provenance = 1 : i32}> attributes {sdf_interconnect = #d10, sdf_row = 6 : i32} {} {
            talos.sv.expression.named_value <{node_id = 61 : i64, referenced_path = "top.ns2_40", referenced_symbol = @r::@t::@tb::@ns2_40, semantic_type = !s2_40}> {}
          }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 13 : i64, formal_path = "top.l.iu2_40", formal_symbol = @r::@t::@tb::@l::@lb::@p13, formal_type = !u2_40, internal_path = "top.l.iu2_40", is_ansi = true, is_net = false, node_id = 62 : i64, provenance = 1 : i32}> attributes {sdf_interconnect = #d11} {} {
            talos.sv.expression.named_value <{node_id = 63 : i64, referenced_path = "top.nu2_40", referenced_symbol = @r::@t::@tb::@nu2_40, semantic_type = !u2_40}> {}
          }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 14 : i64, formal_path = "top.l.iv2_40", formal_symbol = @r::@t::@tb::@l::@lb::@p14, formal_type = !v2_40, internal_path = "top.l.iv2_40", is_ansi = true, is_net = false, node_id = 64 : i64, provenance = 1 : i32}> attributes {sdf_interconnect = #d12} {} {
            talos.sv.expression.named_value <{node_id = 65 : i64, referenced_path = "top.nv2_40", referenced_symbol = @r::@t::@tb::@nv2_40, semantic_type = !v2_40}> {}
          }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 15 : i64, formal_path = "top.l.is2_100", formal_symbol = @r::@t::@tb::@l::@lb::@p15, formal_type = !s2_100, internal_path = "top.l.is2_100", is_ansi = true, is_net = false, node_id = 66 : i64, provenance = 1 : i32}> attributes {sdf_interconnect = #d13} {} {
            talos.sv.expression.named_value <{node_id = 67 : i64, referenced_path = "top.ns2_100", referenced_symbol = @r::@t::@tb::@ns2_100, semantic_type = !s2_100}> {}
          }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 16 : i64, formal_path = "top.l.iu2_100", formal_symbol = @r::@t::@tb::@l::@lb::@p16, formal_type = !u2_100, internal_path = "top.l.iu2_100", is_ansi = true, is_net = false, node_id = 68 : i64, provenance = 1 : i32}> attributes {sdf_interconnect = #d14} {} {
            talos.sv.expression.named_value <{node_id = 69 : i64, referenced_path = "top.nu2_100", referenced_symbol = @r::@t::@tb::@nu2_100, semantic_type = !u2_100}> {}
          }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 17 : i64, formal_path = "top.l.iv2_100", formal_symbol = @r::@t::@tb::@l::@lb::@p17, formal_type = !v2_100, internal_path = "top.l.iv2_100", is_ansi = true, is_net = false, node_id = 70 : i64, provenance = 1 : i32}> attributes {sdf_interconnect = #d15} {} {
            talos.sv.expression.named_value <{node_id = 71 : i64, referenced_path = "top.nv2_100", referenced_symbol = @r::@t::@tb::@nv2_100, semantic_type = !v2_100}> {}
          }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 18 : i64, formal_path = "top.l.is2_200", formal_symbol = @r::@t::@tb::@l::@lb::@p18, formal_type = !s2_200, internal_path = "top.l.is2_200", is_ansi = true, is_net = false, node_id = 72 : i64, provenance = 1 : i32}> attributes {sdf_interconnect = #d16} {} {
            talos.sv.expression.named_value <{node_id = 73 : i64, referenced_path = "top.ns2_200", referenced_symbol = @r::@t::@tb::@ns2_200, semantic_type = !s2_200}> {}
          }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 19 : i64, formal_path = "top.l.iu2_200", formal_symbol = @r::@t::@tb::@l::@lb::@p19, formal_type = !u2_200, internal_path = "top.l.iu2_200", is_ansi = true, is_net = false, node_id = 74 : i64, provenance = 1 : i32}> attributes {sdf_interconnect = #d17} {} {
            talos.sv.expression.named_value <{node_id = 75 : i64, referenced_path = "top.nu2_200", referenced_symbol = @r::@t::@tb::@nu2_200, semantic_type = !u2_200}> {}
          }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 20 : i64, formal_path = "top.l.iv2_200", formal_symbol = @r::@t::@tb::@l::@lb::@p20, formal_type = !v2_200, internal_path = "top.l.iv2_200", is_ansi = true, is_net = false, node_id = 76 : i64, provenance = 1 : i32}> attributes {sdf_interconnect = #d18} {} {
            talos.sv.expression.named_value <{node_id = 77 : i64, referenced_path = "top.nv2_200", referenced_symbol = @r::@t::@tb::@nv2_200, semantic_type = !v2_200}> {}
          }
          talos.sv.symbol.instance_body @lb <{name = "load", node_id = 80 : i64}> attributes {time_precision_fs = 1 : i64, time_unit_fs = 1 : i64} {
            talos.sv.symbol.port @p0 <{direction = 0 : i32, node_id = 81 : i64}> {}
            talos.sv.symbol.net @n0 <{hierarchical_name = "top.l.is4_40", is_implicit = false, net_kind = 1 : i32, node_id = 82 : i64, semantic_type = !s4_40}> {}
            talos.sv.symbol.port @p1 <{direction = 1 : i32, node_id = 83 : i64}> {}
            talos.sv.symbol.net @n1 <{hierarchical_name = "top.l.os4_40", is_implicit = false, net_kind = 1 : i32, node_id = 84 : i64, semantic_type = !s4_40}> {}
            talos.sv.symbol.port @p2 <{direction = 0 : i32, node_id = 85 : i64}> {}
            talos.sv.symbol.net @n2 <{hierarchical_name = "top.l.iu4_40", is_implicit = false, net_kind = 1 : i32, node_id = 86 : i64, semantic_type = !u4_40}> {}
            talos.sv.symbol.port @p3 <{direction = 1 : i32, node_id = 87 : i64}> {}
            talos.sv.symbol.net @n3 <{hierarchical_name = "top.l.ou4_40", is_implicit = false, net_kind = 1 : i32, node_id = 88 : i64, semantic_type = !u4_40}> {}
            talos.sv.symbol.port @p4 <{direction = 0 : i32, node_id = 89 : i64}> {}
            talos.sv.symbol.net @n4 <{hierarchical_name = "top.l.iv4_40", is_implicit = false, net_kind = 1 : i32, node_id = 90 : i64, semantic_type = !v4_40}> {}
            talos.sv.symbol.port @p5 <{direction = 1 : i32, node_id = 91 : i64}> {}
            talos.sv.symbol.net @n5 <{hierarchical_name = "top.l.ov4_40", is_implicit = false, net_kind = 1 : i32, node_id = 92 : i64, semantic_type = !v4_40}> {}
            talos.sv.symbol.port @p6 <{direction = 0 : i32, node_id = 93 : i64}> {}
            talos.sv.symbol.net @n6 <{hierarchical_name = "top.l.is4_100", is_implicit = false, net_kind = 1 : i32, node_id = 94 : i64, semantic_type = !s4_100}> {}
            talos.sv.symbol.port @p7 <{direction = 0 : i32, node_id = 95 : i64}> {}
            talos.sv.symbol.net @n7 <{hierarchical_name = "top.l.iu4_100", is_implicit = false, net_kind = 1 : i32, node_id = 96 : i64, semantic_type = !u4_100}> {}
            talos.sv.symbol.port @p8 <{direction = 0 : i32, node_id = 97 : i64}> {}
            talos.sv.symbol.net @n8 <{hierarchical_name = "top.l.iv4_100", is_implicit = false, net_kind = 1 : i32, node_id = 98 : i64, semantic_type = !v4_100}> {}
            talos.sv.symbol.port @p9 <{direction = 0 : i32, node_id = 99 : i64}> {}
            talos.sv.symbol.net @n9 <{hierarchical_name = "top.l.is4_200", is_implicit = false, net_kind = 1 : i32, node_id = 100 : i64, semantic_type = !s4_200}> {}
            talos.sv.symbol.port @p10 <{direction = 0 : i32, node_id = 101 : i64}> {}
            talos.sv.symbol.net @n10 <{hierarchical_name = "top.l.iu4_200", is_implicit = false, net_kind = 1 : i32, node_id = 102 : i64, semantic_type = !u4_200}> {}
            talos.sv.symbol.port @p11 <{direction = 0 : i32, node_id = 103 : i64}> {}
            talos.sv.symbol.net @n11 <{hierarchical_name = "top.l.iv4_200", is_implicit = false, net_kind = 1 : i32, node_id = 104 : i64, semantic_type = !v4_200}> {}
            talos.sv.symbol.port @p12 <{direction = 0 : i32, node_id = 105 : i64}> {}
            talos.sv.symbol.variable @v12 <{hierarchical_name = "top.l.is2_40", lifetime = 1 : i32, node_id = 106 : i64, semantic_type = !s2_40}> {}
            talos.sv.symbol.port @p13 <{direction = 0 : i32, node_id = 107 : i64}> {}
            talos.sv.symbol.variable @v13 <{hierarchical_name = "top.l.iu2_40", lifetime = 1 : i32, node_id = 108 : i64, semantic_type = !u2_40}> {}
            talos.sv.symbol.port @p14 <{direction = 0 : i32, node_id = 109 : i64}> {}
            talos.sv.symbol.variable @v14 <{hierarchical_name = "top.l.iv2_40", lifetime = 1 : i32, node_id = 110 : i64, semantic_type = !v2_40}> {}
            talos.sv.symbol.port @p15 <{direction = 0 : i32, node_id = 111 : i64}> {}
            talos.sv.symbol.variable @v15 <{hierarchical_name = "top.l.is2_100", lifetime = 1 : i32, node_id = 112 : i64, semantic_type = !s2_100}> {}
            talos.sv.symbol.port @p16 <{direction = 0 : i32, node_id = 113 : i64}> {}
            talos.sv.symbol.variable @v16 <{hierarchical_name = "top.l.iu2_100", lifetime = 1 : i32, node_id = 114 : i64, semantic_type = !u2_100}> {}
            talos.sv.symbol.port @p17 <{direction = 0 : i32, node_id = 115 : i64}> {}
            talos.sv.symbol.variable @v17 <{hierarchical_name = "top.l.iv2_100", lifetime = 1 : i32, node_id = 116 : i64, semantic_type = !v2_100}> {}
            talos.sv.symbol.port @p18 <{direction = 0 : i32, node_id = 117 : i64}> {}
            talos.sv.symbol.variable @v18 <{hierarchical_name = "top.l.is2_200", lifetime = 1 : i32, node_id = 118 : i64, semantic_type = !s2_200}> {}
            talos.sv.symbol.port @p19 <{direction = 0 : i32, node_id = 119 : i64}> {}
            talos.sv.symbol.variable @v19 <{hierarchical_name = "top.l.iu2_200", lifetime = 1 : i32, node_id = 120 : i64, semantic_type = !u2_200}> {}
            talos.sv.symbol.port @p20 <{direction = 0 : i32, node_id = 121 : i64}> {}
            talos.sv.symbol.variable @v20 <{hierarchical_name = "top.l.iv2_200", lifetime = 1 : i32, node_id = 122 : i64, semantic_type = !v2_200}> {}
          }
        }
        talos.sv.symbol.procedural_block @pb <{hierarchical_name = "top", node_id = 130 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1 : i64, time_unit_fs = 1 : i64} {
          talos.sv.statement.timed <{node_id = 131 : i64}> {
            talos.sv.timing.delay <{node_id = 132 : i64}> {
              talos.sv.expression.integer_literal <{constant_value = "4", node_id = 133 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
            }
            talos.sv.statement.expression_statement <{node_id = 134 : i64}> {
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$sdf_annotate", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 135 : i64, sdf_runtime = {call = 0 : i32, log = ""}, semantic_type = !talos.void, subroutine_kind = 1 : i32}> {
                talos.sv.expression.string_literal <{constant_value = "t.sdf", node_id = 136 : i64, semantic_type = !talos.ranged_packed_array<39 : 0 x !b>}> {}
              }
            }
          }
        }
      }
    }
  }
}
