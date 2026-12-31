// RUN: talos-opt %s --lower-talos-to-sim=opt-level=0 | FileCheck %s

// SDF INTERCONNECT and PORT delays hold for input ports of every packed type
// (IEEE 1800-2023 32.4.4, 7.2.1, 7.3.1, 7.4.1): structs (s), unions (u) and
// arrays (v) with four or two states and 40, 100 and 200 bits. Each port has its
// own delay (3n), error limit (2n) and reject limit (n) at the start. A call
// during the simulation finds the registration of each port, and for a net also
// the port that drives it. Input is4_40 is driven by output os4_40.
// Each full-range select carries a timing row, low bit and width before
// the banks. Only net loads need a strength-preserving connection.

!s2_100 = !talos.source_aggregate<"$unit", true, false, false, false, false, false, 100, 100, 100, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 8 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<91 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}]>
!s2_200 = !talos.source_aggregate<"$unit", true, false, false, false, false, false, 200, 200, 200, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 8 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<191 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}]>
!s2_40 = !talos.source_aggregate<"$unit", true, false, false, false, false, false, 40, 40, 40, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 8 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}]>
!s4_100 = !talos.source_aggregate<"$unit", true, false, false, false, true, false, 100, 100, 100, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 8 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<91 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}]>
!s4_200 = !talos.source_aggregate<"$unit", true, false, false, false, true, false, 200, 200, 200, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 8 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<191 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}]>
!s4_40 = !talos.source_aggregate<"$unit", true, false, false, false, true, false, 40, 40, 40, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 8 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}]>
!u2_100 = !talos.source_aggregate<"$unit", true, true, false, false, false, false, 100, 100, 100, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<99 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<24 : 0 x !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>}]>
!u2_200 = !talos.source_aggregate<"$unit", true, true, false, false, false, false, 200, 200, 200, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<199 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<49 : 0 x !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>}]>
!u2_40 = !talos.source_aggregate<"$unit", true, true, false, false, false, false, 40, 40, 40, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<39 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<9 : 0 x !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>}]>
!u4_100 = !talos.source_aggregate<"$unit", true, true, false, false, true, false, 100, 100, 100, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<99 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<24 : 0 x !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>>}]>
!u4_200 = !talos.source_aggregate<"$unit", true, true, false, false, true, false, 200, 200, 200, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<199 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<49 : 0 x !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>>}]>
!u4_40 = !talos.source_aggregate<"$unit", true, true, false, false, true, false, 40, 40, 40, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<39 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<9 : 0 x !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>>}]>
!v2_100 = !talos.ranged_packed_array<24 : 0 x !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>
!v2_200 = !talos.ranged_packed_array<49 : 0 x !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>
!v2_40 = !talos.ranged_packed_array<9 : 0 x !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>
!v4_100 = !talos.ranged_packed_array<24 : 0 x !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>>
!v4_200 = !talos.ranged_packed_array<49 : 0 x !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>>
!v4_40 = !talos.ranged_packed_array<9 : 0 x !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>>
#d1 = array<i64: 0, 0, 40, 3000000, 3000000, 3000000, 3000000, 3000000, 3000000, 3000000, 3000000, 3000000, 3000000, 3000000, 3000000, 1000000, 1000000, 1000000, 1000000, 1000000, 1000000, 1000000, 1000000, 1000000, 1000000, 1000000, 1000000, 2000000, 2000000, 2000000, 2000000, 2000000, 2000000, 2000000, 2000000, 2000000, 2000000, 2000000, 2000000>
#d2 = array<i64: 2, 0, 40, 6000000, 6000000, 6000000, 6000000, 6000000, 6000000, 6000000, 6000000, 6000000, 6000000, 6000000, 6000000, 2000000, 2000000, 2000000, 2000000, 2000000, 2000000, 2000000, 2000000, 2000000, 2000000, 2000000, 2000000, 4000000, 4000000, 4000000, 4000000, 4000000, 4000000, 4000000, 4000000, 4000000, 4000000, 4000000, 4000000>
#d3 = array<i64: 4, 0, 40, 9000000, 9000000, 9000000, 9000000, 9000000, 9000000, 9000000, 9000000, 9000000, 9000000, 9000000, 9000000, 3000000, 3000000, 3000000, 3000000, 3000000, 3000000, 3000000, 3000000, 3000000, 3000000, 3000000, 3000000, 6000000, 6000000, 6000000, 6000000, 6000000, 6000000, 6000000, 6000000, 6000000, 6000000, 6000000, 6000000>
#d4 = array<i64: 6, 0, 100, 12000000, 12000000, 12000000, 12000000, 12000000, 12000000, 12000000, 12000000, 12000000, 12000000, 12000000, 12000000, 4000000, 4000000, 4000000, 4000000, 4000000, 4000000, 4000000, 4000000, 4000000, 4000000, 4000000, 4000000, 8000000, 8000000, 8000000, 8000000, 8000000, 8000000, 8000000, 8000000, 8000000, 8000000, 8000000, 8000000>
#d5 = array<i64: 8, 0, 100, 15000000, 15000000, 15000000, 15000000, 15000000, 15000000, 15000000, 15000000, 15000000, 15000000, 15000000, 15000000, 5000000, 5000000, 5000000, 5000000, 5000000, 5000000, 5000000, 5000000, 5000000, 5000000, 5000000, 5000000, 10000000, 10000000, 10000000, 10000000, 10000000, 10000000, 10000000, 10000000, 10000000, 10000000, 10000000, 10000000>
#d6 = array<i64: 10, 0, 100, 18000000, 18000000, 18000000, 18000000, 18000000, 18000000, 18000000, 18000000, 18000000, 18000000, 18000000, 18000000, 6000000, 6000000, 6000000, 6000000, 6000000, 6000000, 6000000, 6000000, 6000000, 6000000, 6000000, 6000000, 12000000, 12000000, 12000000, 12000000, 12000000, 12000000, 12000000, 12000000, 12000000, 12000000, 12000000, 12000000>
#d7 = array<i64: 12, 0, 200, 21000000, 21000000, 21000000, 21000000, 21000000, 21000000, 21000000, 21000000, 21000000, 21000000, 21000000, 21000000, 7000000, 7000000, 7000000, 7000000, 7000000, 7000000, 7000000, 7000000, 7000000, 7000000, 7000000, 7000000, 14000000, 14000000, 14000000, 14000000, 14000000, 14000000, 14000000, 14000000, 14000000, 14000000, 14000000, 14000000>
#d8 = array<i64: 14, 0, 200, 24000000, 24000000, 24000000, 24000000, 24000000, 24000000, 24000000, 24000000, 24000000, 24000000, 24000000, 24000000, 8000000, 8000000, 8000000, 8000000, 8000000, 8000000, 8000000, 8000000, 8000000, 8000000, 8000000, 8000000, 16000000, 16000000, 16000000, 16000000, 16000000, 16000000, 16000000, 16000000, 16000000, 16000000, 16000000, 16000000>
#d9 = array<i64: 16, 0, 200, 27000000, 27000000, 27000000, 27000000, 27000000, 27000000, 27000000, 27000000, 27000000, 27000000, 27000000, 27000000, 9000000, 9000000, 9000000, 9000000, 9000000, 9000000, 9000000, 9000000, 9000000, 9000000, 9000000, 9000000, 18000000, 18000000, 18000000, 18000000, 18000000, 18000000, 18000000, 18000000, 18000000, 18000000, 18000000, 18000000>
#d10 = array<i64: 18, 0, 40, 30000000, 30000000, 30000000, 30000000, 30000000, 30000000, 30000000, 30000000, 30000000, 30000000, 30000000, 30000000, 10000000, 10000000, 10000000, 10000000, 10000000, 10000000, 10000000, 10000000, 10000000, 10000000, 10000000, 10000000, 20000000, 20000000, 20000000, 20000000, 20000000, 20000000, 20000000, 20000000, 20000000, 20000000, 20000000, 20000000>
#d11 = array<i64: 20, 0, 40, 33000000, 33000000, 33000000, 33000000, 33000000, 33000000, 33000000, 33000000, 33000000, 33000000, 33000000, 33000000, 11000000, 11000000, 11000000, 11000000, 11000000, 11000000, 11000000, 11000000, 11000000, 11000000, 11000000, 11000000, 22000000, 22000000, 22000000, 22000000, 22000000, 22000000, 22000000, 22000000, 22000000, 22000000, 22000000, 22000000>
#d12 = array<i64: 22, 0, 40, 36000000, 36000000, 36000000, 36000000, 36000000, 36000000, 36000000, 36000000, 36000000, 36000000, 36000000, 36000000, 12000000, 12000000, 12000000, 12000000, 12000000, 12000000, 12000000, 12000000, 12000000, 12000000, 12000000, 12000000, 24000000, 24000000, 24000000, 24000000, 24000000, 24000000, 24000000, 24000000, 24000000, 24000000, 24000000, 24000000>
#d13 = array<i64: 24, 0, 100, 39000000, 39000000, 39000000, 39000000, 39000000, 39000000, 39000000, 39000000, 39000000, 39000000, 39000000, 39000000, 13000000, 13000000, 13000000, 13000000, 13000000, 13000000, 13000000, 13000000, 13000000, 13000000, 13000000, 13000000, 26000000, 26000000, 26000000, 26000000, 26000000, 26000000, 26000000, 26000000, 26000000, 26000000, 26000000, 26000000>
#d14 = array<i64: 26, 0, 100, 42000000, 42000000, 42000000, 42000000, 42000000, 42000000, 42000000, 42000000, 42000000, 42000000, 42000000, 42000000, 14000000, 14000000, 14000000, 14000000, 14000000, 14000000, 14000000, 14000000, 14000000, 14000000, 14000000, 14000000, 28000000, 28000000, 28000000, 28000000, 28000000, 28000000, 28000000, 28000000, 28000000, 28000000, 28000000, 28000000>
#d15 = array<i64: 28, 0, 100, 45000000, 45000000, 45000000, 45000000, 45000000, 45000000, 45000000, 45000000, 45000000, 45000000, 45000000, 45000000, 15000000, 15000000, 15000000, 15000000, 15000000, 15000000, 15000000, 15000000, 15000000, 15000000, 15000000, 15000000, 30000000, 30000000, 30000000, 30000000, 30000000, 30000000, 30000000, 30000000, 30000000, 30000000, 30000000, 30000000>
#d16 = array<i64: 30, 0, 200, 48000000, 48000000, 48000000, 48000000, 48000000, 48000000, 48000000, 48000000, 48000000, 48000000, 48000000, 48000000, 16000000, 16000000, 16000000, 16000000, 16000000, 16000000, 16000000, 16000000, 16000000, 16000000, 16000000, 16000000, 32000000, 32000000, 32000000, 32000000, 32000000, 32000000, 32000000, 32000000, 32000000, 32000000, 32000000, 32000000>
#d17 = array<i64: 32, 0, 200, 51000000, 51000000, 51000000, 51000000, 51000000, 51000000, 51000000, 51000000, 51000000, 51000000, 51000000, 51000000, 17000000, 17000000, 17000000, 17000000, 17000000, 17000000, 17000000, 17000000, 17000000, 17000000, 17000000, 17000000, 34000000, 34000000, 34000000, 34000000, 34000000, 34000000, 34000000, 34000000, 34000000, 34000000, 34000000, 34000000>
#d18 = array<i64: 34, 0, 200, 54000000, 54000000, 54000000, 54000000, 54000000, 54000000, 54000000, 54000000, 54000000, 54000000, 54000000, 54000000, 18000000, 18000000, 18000000, 18000000, 18000000, 18000000, 18000000, 18000000, 18000000, 18000000, 18000000, 18000000, 36000000, 36000000, 36000000, 36000000, 36000000, 36000000, 36000000, 36000000, 36000000, 36000000, 36000000, 36000000>

// CHECK-COUNT-9: simulation.net.pass.decl {{.*}}directed = true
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
// CHECK-SAME: 1 6:is2_400 1 1 1 0 0 0 1 0 1 2 1 6:os2_401

module {
  talos.sv.symbol.definition @s0.load <{definition_kind = 0 : i32, hierarchical_name = "load", name = "load", node_id = 0 : i64}> {
  }
  talos.sv.symbol.definition @s1.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 1 : i64}> {
  }
  talos.sv.symbol.root @s2.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 2 : i64}> attributes {sdf_table = "2 1 100 100 2 3:top3:top1000000 1000000 5:top.l4:load1000000 1000000 0 0 36 1 6:is4_400 1 1 1 0 0 0 0 0 0 1 6:os4_401 1 0 0 0 0 0 0 0 0 1 6:iu4_400 1 1 1 0 0 0 0 0 0 1 6:ou4_401 1 0 0 0 0 0 0 0 0 1 6:iv4_400 1 1 1 0 0 0 0 0 0 1 6:ov4_401 1 0 0 0 0 0 0 0 0 1 7:is4_1000 1 1 1 0 0 0 0 0 0 1 7:os4_1001 1 0 0 0 0 0 0 0 0 1 7:iu4_1000 1 1 1 0 0 0 0 0 0 1 7:ou4_1001 1 0 0 0 0 0 0 0 0 1 7:iv4_1000 1 1 1 0 0 0 0 0 0 1 7:ov4_1001 1 0 0 0 0 0 0 0 0 1 7:is4_2000 1 1 1 0 0 0 0 0 0 1 7:os4_2001 1 0 0 0 0 0 0 0 0 1 7:iu4_2000 1 1 1 0 0 0 0 0 0 1 7:ou4_2001 1 0 0 0 0 0 0 0 0 1 7:iv4_2000 1 1 1 0 0 0 0 0 0 1 7:ov4_2001 1 0 0 0 0 0 0 0 0 1 6:is2_400 1 1 1 0 0 0 0 0 0 1 6:os2_401 1 0 0 0 0 0 0 0 0 1 6:iu2_400 1 1 1 0 0 0 0 0 0 1 6:ou2_401 1 0 0 0 0 0 0 0 0 1 6:iv2_400 1 1 1 0 0 0 0 0 0 1 6:ov2_401 1 0 0 0 0 0 0 0 0 1 7:is2_1000 1 1 1 0 0 0 0 0 0 1 7:os2_1001 1 0 0 0 0 0 0 0 0 1 7:iu2_1000 1 1 1 0 0 0 0 0 0 1 7:ou2_1001 1 0 0 0 0 0 0 0 0 1 7:iv2_1000 1 1 1 0 0 0 0 0 0 1 7:ov2_1001 1 0 0 0 0 0 0 0 0 1 7:is2_2000 1 1 1 0 0 0 0 0 0 1 7:os2_2001 1 0 0 0 0 0 0 0 0 1 7:iu2_2000 1 1 1 0 0 0 0 0 0 1 7:ou2_2001 1 0 0 0 0 0 0 0 0 1 7:iv2_2000 1 1 1 0 0 0 0 0 0 1 7:ov2_2001 1 0 0 0 0 0 0 0 0 0 1 0 1 1 0:1 0 0 0 0 0 "} {
    talos.sv.symbol.compilation_unit @s3 <{hierarchical_name = "$unit", node_id = 3 : i64}> attributes {simulation.vpi_definition_name = "$unit", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s22.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 22 : i64, referenced_path = "top", referenced_symbol = @s1.top}> {
      talos.sv.symbol.instance_body @s23.top <{hierarchical_name = "top", name = "top", node_id = 23 : i64}> attributes {simulation.vpi_definition_name = "top", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.net @s24.ns4_40 <{hierarchical_name = "top.ns4_40", is_implicit = false, name = "ns4_40", net_kind = 1 : i32, node_id = 24 : i64, semantic_type = !s4_40}> {
        }
        talos.sv.symbol.net @s25.nu4_40 <{hierarchical_name = "top.nu4_40", is_implicit = false, name = "nu4_40", net_kind = 1 : i32, node_id = 25 : i64, semantic_type = !u4_40}> {
        }
        talos.sv.symbol.net @s26.nv4_40 <{hierarchical_name = "top.nv4_40", is_implicit = false, name = "nv4_40", net_kind = 1 : i32, node_id = 26 : i64, semantic_type = !v4_40}> {
        }
        talos.sv.symbol.net @s27.ns4_100 <{hierarchical_name = "top.ns4_100", is_implicit = false, name = "ns4_100", net_kind = 1 : i32, node_id = 27 : i64, semantic_type = !s4_100}> {
        }
        talos.sv.symbol.net @s28.nu4_100 <{hierarchical_name = "top.nu4_100", is_implicit = false, name = "nu4_100", net_kind = 1 : i32, node_id = 28 : i64, semantic_type = !u4_100}> {
        }
        talos.sv.symbol.net @s29.nv4_100 <{hierarchical_name = "top.nv4_100", is_implicit = false, name = "nv4_100", net_kind = 1 : i32, node_id = 29 : i64, semantic_type = !v4_100}> {
        }
        talos.sv.symbol.net @s30.ns4_200 <{hierarchical_name = "top.ns4_200", is_implicit = false, name = "ns4_200", net_kind = 1 : i32, node_id = 30 : i64, semantic_type = !s4_200}> {
        }
        talos.sv.symbol.net @s31.nu4_200 <{hierarchical_name = "top.nu4_200", is_implicit = false, name = "nu4_200", net_kind = 1 : i32, node_id = 31 : i64, semantic_type = !u4_200}> {
        }
        talos.sv.symbol.net @s32.nv4_200 <{hierarchical_name = "top.nv4_200", is_implicit = false, name = "nv4_200", net_kind = 1 : i32, node_id = 32 : i64, semantic_type = !v4_200}> {
        }
        talos.sv.symbol.variable @s33.ns2_40 <{hierarchical_name = "top.ns2_40", lifetime = 1 : i32, name = "ns2_40", node_id = 33 : i64, semantic_type = !s2_40}> {
        }
        talos.sv.symbol.variable @s34.nu2_40 <{hierarchical_name = "top.nu2_40", lifetime = 1 : i32, name = "nu2_40", node_id = 34 : i64, semantic_type = !u2_40}> {
        }
        talos.sv.symbol.variable @s35.nv2_40 <{hierarchical_name = "top.nv2_40", lifetime = 1 : i32, name = "nv2_40", node_id = 35 : i64, semantic_type = !v2_40}> {
        }
        talos.sv.symbol.variable @s36.ns2_100 <{hierarchical_name = "top.ns2_100", lifetime = 1 : i32, name = "ns2_100", node_id = 36 : i64, semantic_type = !s2_100}> {
        }
        talos.sv.symbol.variable @s37.nu2_100 <{hierarchical_name = "top.nu2_100", lifetime = 1 : i32, name = "nu2_100", node_id = 37 : i64, semantic_type = !u2_100}> {
        }
        talos.sv.symbol.variable @s38.nv2_100 <{hierarchical_name = "top.nv2_100", lifetime = 1 : i32, name = "nv2_100", node_id = 38 : i64, semantic_type = !v2_100}> {
        }
        talos.sv.symbol.variable @s39.ns2_200 <{hierarchical_name = "top.ns2_200", lifetime = 1 : i32, name = "ns2_200", node_id = 39 : i64, semantic_type = !s2_200}> {
        }
        talos.sv.symbol.variable @s40.nu2_200 <{hierarchical_name = "top.nu2_200", lifetime = 1 : i32, name = "nu2_200", node_id = 40 : i64, semantic_type = !u2_200}> {
        }
        talos.sv.symbol.variable @s41.nv2_200 <{hierarchical_name = "top.nv2_200", lifetime = 1 : i32, name = "nv2_200", node_id = 41 : i64, semantic_type = !v2_200}> {
        }
        talos.sv.symbol.instance @s42.l <{hierarchical_name = "top.l", is_uninstantiated = false, name = "l", node_id = 42 : i64, referenced_path = "load", referenced_symbol = @s0.load}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "is4_40", formal_ordinal = 0 : i64, formal_path = "top.l.is4_40", formal_symbol = @s2.$root::@s22.top::@s23.top::@s42.l::@s43.load::@s44.is4_40, formal_type = !s4_40, internal_path = "top.l.is4_40", internal_symbol = @s2.$root::@s22.top::@s23.top::@s42.l::@s43.load::@s45.is4_40, is_ansi = true, is_net = true, node_id = 43 : i64, provenance = 1 : i32}> attributes {driven_only_by_input_port, sdf_interconnect = #d1, sdf_row = 0 : i32} {
          } {
            talos.sv.expression.named_value <{node_id = 44 : i64, referenced_path = "top.ns4_40", referenced_symbol = @s2.$root::@s22.top::@s23.top::@s24.ns4_40, semantic_type = !s4_40}> {
            }
          }
          talos.sv.port.connection <{actual_is_constant = false, direction = 1 : i32, formal_name = "os4_40", formal_ordinal = 1 : i64, formal_path = "top.l.os4_40", formal_symbol = @s2.$root::@s22.top::@s23.top::@s42.l::@s43.load::@s46.os4_40, formal_type = !s4_40, internal_path = "top.l.os4_40", internal_symbol = @s2.$root::@s22.top::@s23.top::@s42.l::@s43.load::@s47.os4_40, is_ansi = true, is_net = true, node_id = 45 : i64, provenance = 1 : i32}> attributes {sdf_row = 1 : i32} {
          } {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 46 : i64, semantic_type = !s4_40}> {
              talos.sv.expression.named_value <{node_id = 47 : i64, referenced_path = "top.ns4_40", referenced_symbol = @s2.$root::@s22.top::@s23.top::@s24.ns4_40, semantic_type = !s4_40}> {
              }
              talos.sv.expression.empty_argument <{node_id = 48 : i64, semantic_type = !s4_40}> {
              }
            }
          }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "iu4_40", formal_ordinal = 2 : i64, formal_path = "top.l.iu4_40", formal_symbol = @s2.$root::@s22.top::@s23.top::@s42.l::@s43.load::@s48.iu4_40, formal_type = !u4_40, internal_path = "top.l.iu4_40", internal_symbol = @s2.$root::@s22.top::@s23.top::@s42.l::@s43.load::@s49.iu4_40, is_ansi = true, is_net = true, node_id = 49 : i64, provenance = 1 : i32}> attributes {driven_only_by_input_port, sdf_interconnect = #d2, sdf_row = 2 : i32} {
          } {
            talos.sv.expression.named_value <{node_id = 50 : i64, referenced_path = "top.nu4_40", referenced_symbol = @s2.$root::@s22.top::@s23.top::@s25.nu4_40, semantic_type = !u4_40}> {
            }
          }
          talos.sv.port.connection <{actual_is_constant = false, direction = 1 : i32, formal_name = "ou4_40", formal_ordinal = 3 : i64, formal_path = "top.l.ou4_40", formal_symbol = @s2.$root::@s22.top::@s23.top::@s42.l::@s43.load::@s50.ou4_40, formal_type = !u4_40, internal_path = "top.l.ou4_40", internal_symbol = @s2.$root::@s22.top::@s23.top::@s42.l::@s43.load::@s51.ou4_40, is_ansi = true, is_net = true, node_id = 51 : i64, provenance = 1 : i32}> attributes {sdf_row = 3 : i32} {
          } {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 52 : i64, semantic_type = !u4_40}> {
              talos.sv.expression.named_value <{node_id = 53 : i64, referenced_path = "top.nu4_40", referenced_symbol = @s2.$root::@s22.top::@s23.top::@s25.nu4_40, semantic_type = !u4_40}> {
              }
              talos.sv.expression.empty_argument <{node_id = 54 : i64, semantic_type = !u4_40}> {
              }
            }
          }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "iv4_40", formal_ordinal = 4 : i64, formal_path = "top.l.iv4_40", formal_symbol = @s2.$root::@s22.top::@s23.top::@s42.l::@s43.load::@s52.iv4_40, formal_type = !v4_40, internal_path = "top.l.iv4_40", internal_symbol = @s2.$root::@s22.top::@s23.top::@s42.l::@s43.load::@s53.iv4_40, is_ansi = true, is_net = true, node_id = 55 : i64, provenance = 1 : i32}> attributes {driven_only_by_input_port, sdf_interconnect = #d3, sdf_row = 4 : i32} {
          } {
            talos.sv.expression.named_value <{node_id = 56 : i64, referenced_path = "top.nv4_40", referenced_symbol = @s2.$root::@s22.top::@s23.top::@s26.nv4_40, semantic_type = !v4_40}> {
            }
          }
          talos.sv.port.connection <{actual_is_constant = false, direction = 1 : i32, formal_name = "ov4_40", formal_ordinal = 5 : i64, formal_path = "top.l.ov4_40", formal_symbol = @s2.$root::@s22.top::@s23.top::@s42.l::@s43.load::@s54.ov4_40, formal_type = !v4_40, internal_path = "top.l.ov4_40", internal_symbol = @s2.$root::@s22.top::@s23.top::@s42.l::@s43.load::@s55.ov4_40, is_ansi = true, is_net = true, node_id = 57 : i64, provenance = 1 : i32}> attributes {sdf_row = 5 : i32} {
          } {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 58 : i64, semantic_type = !v4_40}> {
              talos.sv.expression.named_value <{node_id = 59 : i64, referenced_path = "top.nv4_40", referenced_symbol = @s2.$root::@s22.top::@s23.top::@s26.nv4_40, semantic_type = !v4_40}> {
              }
              talos.sv.expression.empty_argument <{node_id = 60 : i64, semantic_type = !v4_40}> {
              }
            }
          }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "is4_100", formal_ordinal = 6 : i64, formal_path = "top.l.is4_100", formal_symbol = @s2.$root::@s22.top::@s23.top::@s42.l::@s43.load::@s56.is4_100, formal_type = !s4_100, internal_path = "top.l.is4_100", internal_symbol = @s2.$root::@s22.top::@s23.top::@s42.l::@s43.load::@s57.is4_100, is_ansi = true, is_net = true, node_id = 61 : i64, provenance = 1 : i32}> attributes {driven_only_by_input_port, sdf_interconnect = #d4, sdf_row = 6 : i32} {
          } {
            talos.sv.expression.named_value <{node_id = 62 : i64, referenced_path = "top.ns4_100", referenced_symbol = @s2.$root::@s22.top::@s23.top::@s27.ns4_100, semantic_type = !s4_100}> {
            }
          }
          talos.sv.port.connection <{actual_is_constant = false, direction = 1 : i32, formal_name = "os4_100", formal_ordinal = 7 : i64, formal_path = "top.l.os4_100", formal_symbol = @s2.$root::@s22.top::@s23.top::@s42.l::@s43.load::@s58.os4_100, formal_type = !s4_100, internal_path = "top.l.os4_100", internal_symbol = @s2.$root::@s22.top::@s23.top::@s42.l::@s43.load::@s59.os4_100, is_ansi = true, is_net = true, node_id = 63 : i64, provenance = 1 : i32}> attributes {sdf_row = 7 : i32} {
          } {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 64 : i64, semantic_type = !s4_100}> {
              talos.sv.expression.named_value <{node_id = 65 : i64, referenced_path = "top.ns4_100", referenced_symbol = @s2.$root::@s22.top::@s23.top::@s27.ns4_100, semantic_type = !s4_100}> {
              }
              talos.sv.expression.empty_argument <{node_id = 66 : i64, semantic_type = !s4_100}> {
              }
            }
          }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "iu4_100", formal_ordinal = 8 : i64, formal_path = "top.l.iu4_100", formal_symbol = @s2.$root::@s22.top::@s23.top::@s42.l::@s43.load::@s60.iu4_100, formal_type = !u4_100, internal_path = "top.l.iu4_100", internal_symbol = @s2.$root::@s22.top::@s23.top::@s42.l::@s43.load::@s61.iu4_100, is_ansi = true, is_net = true, node_id = 67 : i64, provenance = 1 : i32}> attributes {driven_only_by_input_port, sdf_interconnect = #d5, sdf_row = 8 : i32} {
          } {
            talos.sv.expression.named_value <{node_id = 68 : i64, referenced_path = "top.nu4_100", referenced_symbol = @s2.$root::@s22.top::@s23.top::@s28.nu4_100, semantic_type = !u4_100}> {
            }
          }
          talos.sv.port.connection <{actual_is_constant = false, direction = 1 : i32, formal_name = "ou4_100", formal_ordinal = 9 : i64, formal_path = "top.l.ou4_100", formal_symbol = @s2.$root::@s22.top::@s23.top::@s42.l::@s43.load::@s62.ou4_100, formal_type = !u4_100, internal_path = "top.l.ou4_100", internal_symbol = @s2.$root::@s22.top::@s23.top::@s42.l::@s43.load::@s63.ou4_100, is_ansi = true, is_net = true, node_id = 69 : i64, provenance = 1 : i32}> attributes {sdf_row = 9 : i32} {
          } {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 70 : i64, semantic_type = !u4_100}> {
              talos.sv.expression.named_value <{node_id = 71 : i64, referenced_path = "top.nu4_100", referenced_symbol = @s2.$root::@s22.top::@s23.top::@s28.nu4_100, semantic_type = !u4_100}> {
              }
              talos.sv.expression.empty_argument <{node_id = 72 : i64, semantic_type = !u4_100}> {
              }
            }
          }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "iv4_100", formal_ordinal = 10 : i64, formal_path = "top.l.iv4_100", formal_symbol = @s2.$root::@s22.top::@s23.top::@s42.l::@s43.load::@s64.iv4_100, formal_type = !v4_100, internal_path = "top.l.iv4_100", internal_symbol = @s2.$root::@s22.top::@s23.top::@s42.l::@s43.load::@s65.iv4_100, is_ansi = true, is_net = true, node_id = 73 : i64, provenance = 1 : i32}> attributes {driven_only_by_input_port, sdf_interconnect = #d6, sdf_row = 10 : i32} {
          } {
            talos.sv.expression.named_value <{node_id = 74 : i64, referenced_path = "top.nv4_100", referenced_symbol = @s2.$root::@s22.top::@s23.top::@s29.nv4_100, semantic_type = !v4_100}> {
            }
          }
          talos.sv.port.connection <{actual_is_constant = false, direction = 1 : i32, formal_name = "ov4_100", formal_ordinal = 11 : i64, formal_path = "top.l.ov4_100", formal_symbol = @s2.$root::@s22.top::@s23.top::@s42.l::@s43.load::@s66.ov4_100, formal_type = !v4_100, internal_path = "top.l.ov4_100", internal_symbol = @s2.$root::@s22.top::@s23.top::@s42.l::@s43.load::@s67.ov4_100, is_ansi = true, is_net = true, node_id = 75 : i64, provenance = 1 : i32}> attributes {sdf_row = 11 : i32} {
          } {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 76 : i64, semantic_type = !v4_100}> {
              talos.sv.expression.named_value <{node_id = 77 : i64, referenced_path = "top.nv4_100", referenced_symbol = @s2.$root::@s22.top::@s23.top::@s29.nv4_100, semantic_type = !v4_100}> {
              }
              talos.sv.expression.empty_argument <{node_id = 78 : i64, semantic_type = !v4_100}> {
              }
            }
          }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "is4_200", formal_ordinal = 12 : i64, formal_path = "top.l.is4_200", formal_symbol = @s2.$root::@s22.top::@s23.top::@s42.l::@s43.load::@s68.is4_200, formal_type = !s4_200, internal_path = "top.l.is4_200", internal_symbol = @s2.$root::@s22.top::@s23.top::@s42.l::@s43.load::@s69.is4_200, is_ansi = true, is_net = true, node_id = 79 : i64, provenance = 1 : i32}> attributes {driven_only_by_input_port, sdf_interconnect = #d7, sdf_row = 12 : i32} {
          } {
            talos.sv.expression.named_value <{node_id = 80 : i64, referenced_path = "top.ns4_200", referenced_symbol = @s2.$root::@s22.top::@s23.top::@s30.ns4_200, semantic_type = !s4_200}> {
            }
          }
          talos.sv.port.connection <{actual_is_constant = false, direction = 1 : i32, formal_name = "os4_200", formal_ordinal = 13 : i64, formal_path = "top.l.os4_200", formal_symbol = @s2.$root::@s22.top::@s23.top::@s42.l::@s43.load::@s70.os4_200, formal_type = !s4_200, internal_path = "top.l.os4_200", internal_symbol = @s2.$root::@s22.top::@s23.top::@s42.l::@s43.load::@s71.os4_200, is_ansi = true, is_net = true, node_id = 81 : i64, provenance = 1 : i32}> attributes {sdf_row = 13 : i32} {
          } {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 82 : i64, semantic_type = !s4_200}> {
              talos.sv.expression.named_value <{node_id = 83 : i64, referenced_path = "top.ns4_200", referenced_symbol = @s2.$root::@s22.top::@s23.top::@s30.ns4_200, semantic_type = !s4_200}> {
              }
              talos.sv.expression.empty_argument <{node_id = 84 : i64, semantic_type = !s4_200}> {
              }
            }
          }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "iu4_200", formal_ordinal = 14 : i64, formal_path = "top.l.iu4_200", formal_symbol = @s2.$root::@s22.top::@s23.top::@s42.l::@s43.load::@s72.iu4_200, formal_type = !u4_200, internal_path = "top.l.iu4_200", internal_symbol = @s2.$root::@s22.top::@s23.top::@s42.l::@s43.load::@s73.iu4_200, is_ansi = true, is_net = true, node_id = 85 : i64, provenance = 1 : i32}> attributes {driven_only_by_input_port, sdf_interconnect = #d8, sdf_row = 14 : i32} {
          } {
            talos.sv.expression.named_value <{node_id = 86 : i64, referenced_path = "top.nu4_200", referenced_symbol = @s2.$root::@s22.top::@s23.top::@s31.nu4_200, semantic_type = !u4_200}> {
            }
          }
          talos.sv.port.connection <{actual_is_constant = false, direction = 1 : i32, formal_name = "ou4_200", formal_ordinal = 15 : i64, formal_path = "top.l.ou4_200", formal_symbol = @s2.$root::@s22.top::@s23.top::@s42.l::@s43.load::@s74.ou4_200, formal_type = !u4_200, internal_path = "top.l.ou4_200", internal_symbol = @s2.$root::@s22.top::@s23.top::@s42.l::@s43.load::@s75.ou4_200, is_ansi = true, is_net = true, node_id = 87 : i64, provenance = 1 : i32}> attributes {sdf_row = 15 : i32} {
          } {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 88 : i64, semantic_type = !u4_200}> {
              talos.sv.expression.named_value <{node_id = 89 : i64, referenced_path = "top.nu4_200", referenced_symbol = @s2.$root::@s22.top::@s23.top::@s31.nu4_200, semantic_type = !u4_200}> {
              }
              talos.sv.expression.empty_argument <{node_id = 90 : i64, semantic_type = !u4_200}> {
              }
            }
          }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "iv4_200", formal_ordinal = 16 : i64, formal_path = "top.l.iv4_200", formal_symbol = @s2.$root::@s22.top::@s23.top::@s42.l::@s43.load::@s76.iv4_200, formal_type = !v4_200, internal_path = "top.l.iv4_200", internal_symbol = @s2.$root::@s22.top::@s23.top::@s42.l::@s43.load::@s77.iv4_200, is_ansi = true, is_net = true, node_id = 91 : i64, provenance = 1 : i32}> attributes {driven_only_by_input_port, sdf_interconnect = #d9, sdf_row = 16 : i32} {
          } {
            talos.sv.expression.named_value <{node_id = 92 : i64, referenced_path = "top.nv4_200", referenced_symbol = @s2.$root::@s22.top::@s23.top::@s32.nv4_200, semantic_type = !v4_200}> {
            }
          }
          talos.sv.port.connection <{actual_is_constant = false, direction = 1 : i32, formal_name = "ov4_200", formal_ordinal = 17 : i64, formal_path = "top.l.ov4_200", formal_symbol = @s2.$root::@s22.top::@s23.top::@s42.l::@s43.load::@s78.ov4_200, formal_type = !v4_200, internal_path = "top.l.ov4_200", internal_symbol = @s2.$root::@s22.top::@s23.top::@s42.l::@s43.load::@s79.ov4_200, is_ansi = true, is_net = true, node_id = 93 : i64, provenance = 1 : i32}> attributes {sdf_row = 17 : i32} {
          } {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 94 : i64, semantic_type = !v4_200}> {
              talos.sv.expression.named_value <{node_id = 95 : i64, referenced_path = "top.nv4_200", referenced_symbol = @s2.$root::@s22.top::@s23.top::@s32.nv4_200, semantic_type = !v4_200}> {
              }
              talos.sv.expression.empty_argument <{node_id = 96 : i64, semantic_type = !v4_200}> {
              }
            }
          }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "is2_40", formal_ordinal = 18 : i64, formal_path = "top.l.is2_40", formal_symbol = @s2.$root::@s22.top::@s23.top::@s42.l::@s43.load::@s80.is2_40, formal_type = !s2_40, internal_path = "top.l.is2_40", internal_symbol = @s2.$root::@s22.top::@s23.top::@s42.l::@s43.load::@s81.is2_40, is_ansi = true, is_net = false, node_id = 97 : i64, provenance = 1 : i32}> attributes {sdf_interconnect = #d10, sdf_row = 18 : i32} {
          } {
            talos.sv.expression.named_value <{node_id = 98 : i64, referenced_path = "top.ns2_40", referenced_symbol = @s2.$root::@s22.top::@s23.top::@s33.ns2_40, semantic_type = !s2_40}> {
            }
          }
          talos.sv.port.connection <{actual_is_constant = false, direction = 1 : i32, formal_name = "os2_40", formal_ordinal = 19 : i64, formal_path = "top.l.os2_40", formal_symbol = @s2.$root::@s22.top::@s23.top::@s42.l::@s43.load::@s82.os2_40, formal_type = !s2_40, internal_path = "top.l.os2_40", internal_symbol = @s2.$root::@s22.top::@s23.top::@s42.l::@s43.load::@s83.os2_40, is_ansi = true, is_net = false, node_id = 99 : i64, provenance = 1 : i32}> attributes {sdf_row = 19 : i32} {
          } {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 100 : i64, semantic_type = !s2_40}> {
              talos.sv.expression.named_value <{node_id = 101 : i64, referenced_path = "top.ns2_40", referenced_symbol = @s2.$root::@s22.top::@s23.top::@s33.ns2_40, semantic_type = !s2_40}> {
              }
              talos.sv.expression.empty_argument <{node_id = 102 : i64, semantic_type = !s2_40}> {
              }
            }
          }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "iu2_40", formal_ordinal = 20 : i64, formal_path = "top.l.iu2_40", formal_symbol = @s2.$root::@s22.top::@s23.top::@s42.l::@s43.load::@s84.iu2_40, formal_type = !u2_40, internal_path = "top.l.iu2_40", internal_symbol = @s2.$root::@s22.top::@s23.top::@s42.l::@s43.load::@s85.iu2_40, is_ansi = true, is_net = false, node_id = 103 : i64, provenance = 1 : i32}> attributes {sdf_interconnect = #d11, sdf_row = 20 : i32} {
          } {
            talos.sv.expression.named_value <{node_id = 104 : i64, referenced_path = "top.nu2_40", referenced_symbol = @s2.$root::@s22.top::@s23.top::@s34.nu2_40, semantic_type = !u2_40}> {
            }
          }
          talos.sv.port.connection <{actual_is_constant = false, direction = 1 : i32, formal_name = "ou2_40", formal_ordinal = 21 : i64, formal_path = "top.l.ou2_40", formal_symbol = @s2.$root::@s22.top::@s23.top::@s42.l::@s43.load::@s86.ou2_40, formal_type = !u2_40, internal_path = "top.l.ou2_40", internal_symbol = @s2.$root::@s22.top::@s23.top::@s42.l::@s43.load::@s87.ou2_40, is_ansi = true, is_net = false, node_id = 105 : i64, provenance = 1 : i32}> attributes {sdf_row = 21 : i32} {
          } {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 106 : i64, semantic_type = !u2_40}> {
              talos.sv.expression.named_value <{node_id = 107 : i64, referenced_path = "top.nu2_40", referenced_symbol = @s2.$root::@s22.top::@s23.top::@s34.nu2_40, semantic_type = !u2_40}> {
              }
              talos.sv.expression.empty_argument <{node_id = 108 : i64, semantic_type = !u2_40}> {
              }
            }
          }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "iv2_40", formal_ordinal = 22 : i64, formal_path = "top.l.iv2_40", formal_symbol = @s2.$root::@s22.top::@s23.top::@s42.l::@s43.load::@s88.iv2_40, formal_type = !v2_40, internal_path = "top.l.iv2_40", internal_symbol = @s2.$root::@s22.top::@s23.top::@s42.l::@s43.load::@s89.iv2_40, is_ansi = true, is_net = false, node_id = 109 : i64, provenance = 1 : i32}> attributes {sdf_interconnect = #d12, sdf_row = 22 : i32} {
          } {
            talos.sv.expression.named_value <{node_id = 110 : i64, referenced_path = "top.nv2_40", referenced_symbol = @s2.$root::@s22.top::@s23.top::@s35.nv2_40, semantic_type = !v2_40}> {
            }
          }
          talos.sv.port.connection <{actual_is_constant = false, direction = 1 : i32, formal_name = "ov2_40", formal_ordinal = 23 : i64, formal_path = "top.l.ov2_40", formal_symbol = @s2.$root::@s22.top::@s23.top::@s42.l::@s43.load::@s90.ov2_40, formal_type = !v2_40, internal_path = "top.l.ov2_40", internal_symbol = @s2.$root::@s22.top::@s23.top::@s42.l::@s43.load::@s91.ov2_40, is_ansi = true, is_net = false, node_id = 111 : i64, provenance = 1 : i32}> attributes {sdf_row = 23 : i32} {
          } {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 112 : i64, semantic_type = !v2_40}> {
              talos.sv.expression.named_value <{node_id = 113 : i64, referenced_path = "top.nv2_40", referenced_symbol = @s2.$root::@s22.top::@s23.top::@s35.nv2_40, semantic_type = !v2_40}> {
              }
              talos.sv.expression.empty_argument <{node_id = 114 : i64, semantic_type = !v2_40}> {
              }
            }
          }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "is2_100", formal_ordinal = 24 : i64, formal_path = "top.l.is2_100", formal_symbol = @s2.$root::@s22.top::@s23.top::@s42.l::@s43.load::@s92.is2_100, formal_type = !s2_100, internal_path = "top.l.is2_100", internal_symbol = @s2.$root::@s22.top::@s23.top::@s42.l::@s43.load::@s93.is2_100, is_ansi = true, is_net = false, node_id = 115 : i64, provenance = 1 : i32}> attributes {sdf_interconnect = #d13, sdf_row = 24 : i32} {
          } {
            talos.sv.expression.named_value <{node_id = 116 : i64, referenced_path = "top.ns2_100", referenced_symbol = @s2.$root::@s22.top::@s23.top::@s36.ns2_100, semantic_type = !s2_100}> {
            }
          }
          talos.sv.port.connection <{actual_is_constant = false, direction = 1 : i32, formal_name = "os2_100", formal_ordinal = 25 : i64, formal_path = "top.l.os2_100", formal_symbol = @s2.$root::@s22.top::@s23.top::@s42.l::@s43.load::@s94.os2_100, formal_type = !s2_100, internal_path = "top.l.os2_100", internal_symbol = @s2.$root::@s22.top::@s23.top::@s42.l::@s43.load::@s95.os2_100, is_ansi = true, is_net = false, node_id = 117 : i64, provenance = 1 : i32}> attributes {sdf_row = 25 : i32} {
          } {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 118 : i64, semantic_type = !s2_100}> {
              talos.sv.expression.named_value <{node_id = 119 : i64, referenced_path = "top.ns2_100", referenced_symbol = @s2.$root::@s22.top::@s23.top::@s36.ns2_100, semantic_type = !s2_100}> {
              }
              talos.sv.expression.empty_argument <{node_id = 120 : i64, semantic_type = !s2_100}> {
              }
            }
          }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "iu2_100", formal_ordinal = 26 : i64, formal_path = "top.l.iu2_100", formal_symbol = @s2.$root::@s22.top::@s23.top::@s42.l::@s43.load::@s96.iu2_100, formal_type = !u2_100, internal_path = "top.l.iu2_100", internal_symbol = @s2.$root::@s22.top::@s23.top::@s42.l::@s43.load::@s97.iu2_100, is_ansi = true, is_net = false, node_id = 121 : i64, provenance = 1 : i32}> attributes {sdf_interconnect = #d14, sdf_row = 26 : i32} {
          } {
            talos.sv.expression.named_value <{node_id = 122 : i64, referenced_path = "top.nu2_100", referenced_symbol = @s2.$root::@s22.top::@s23.top::@s37.nu2_100, semantic_type = !u2_100}> {
            }
          }
          talos.sv.port.connection <{actual_is_constant = false, direction = 1 : i32, formal_name = "ou2_100", formal_ordinal = 27 : i64, formal_path = "top.l.ou2_100", formal_symbol = @s2.$root::@s22.top::@s23.top::@s42.l::@s43.load::@s98.ou2_100, formal_type = !u2_100, internal_path = "top.l.ou2_100", internal_symbol = @s2.$root::@s22.top::@s23.top::@s42.l::@s43.load::@s99.ou2_100, is_ansi = true, is_net = false, node_id = 123 : i64, provenance = 1 : i32}> attributes {sdf_row = 27 : i32} {
          } {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 124 : i64, semantic_type = !u2_100}> {
              talos.sv.expression.named_value <{node_id = 125 : i64, referenced_path = "top.nu2_100", referenced_symbol = @s2.$root::@s22.top::@s23.top::@s37.nu2_100, semantic_type = !u2_100}> {
              }
              talos.sv.expression.empty_argument <{node_id = 126 : i64, semantic_type = !u2_100}> {
              }
            }
          }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "iv2_100", formal_ordinal = 28 : i64, formal_path = "top.l.iv2_100", formal_symbol = @s2.$root::@s22.top::@s23.top::@s42.l::@s43.load::@s100.iv2_100, formal_type = !v2_100, internal_path = "top.l.iv2_100", internal_symbol = @s2.$root::@s22.top::@s23.top::@s42.l::@s43.load::@s101.iv2_100, is_ansi = true, is_net = false, node_id = 127 : i64, provenance = 1 : i32}> attributes {sdf_interconnect = #d15, sdf_row = 28 : i32} {
          } {
            talos.sv.expression.named_value <{node_id = 128 : i64, referenced_path = "top.nv2_100", referenced_symbol = @s2.$root::@s22.top::@s23.top::@s38.nv2_100, semantic_type = !v2_100}> {
            }
          }
          talos.sv.port.connection <{actual_is_constant = false, direction = 1 : i32, formal_name = "ov2_100", formal_ordinal = 29 : i64, formal_path = "top.l.ov2_100", formal_symbol = @s2.$root::@s22.top::@s23.top::@s42.l::@s43.load::@s102.ov2_100, formal_type = !v2_100, internal_path = "top.l.ov2_100", internal_symbol = @s2.$root::@s22.top::@s23.top::@s42.l::@s43.load::@s103.ov2_100, is_ansi = true, is_net = false, node_id = 129 : i64, provenance = 1 : i32}> attributes {sdf_row = 29 : i32} {
          } {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 130 : i64, semantic_type = !v2_100}> {
              talos.sv.expression.named_value <{node_id = 131 : i64, referenced_path = "top.nv2_100", referenced_symbol = @s2.$root::@s22.top::@s23.top::@s38.nv2_100, semantic_type = !v2_100}> {
              }
              talos.sv.expression.empty_argument <{node_id = 132 : i64, semantic_type = !v2_100}> {
              }
            }
          }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "is2_200", formal_ordinal = 30 : i64, formal_path = "top.l.is2_200", formal_symbol = @s2.$root::@s22.top::@s23.top::@s42.l::@s43.load::@s104.is2_200, formal_type = !s2_200, internal_path = "top.l.is2_200", internal_symbol = @s2.$root::@s22.top::@s23.top::@s42.l::@s43.load::@s105.is2_200, is_ansi = true, is_net = false, node_id = 133 : i64, provenance = 1 : i32}> attributes {sdf_interconnect = #d16, sdf_row = 30 : i32} {
          } {
            talos.sv.expression.named_value <{node_id = 134 : i64, referenced_path = "top.ns2_200", referenced_symbol = @s2.$root::@s22.top::@s23.top::@s39.ns2_200, semantic_type = !s2_200}> {
            }
          }
          talos.sv.port.connection <{actual_is_constant = false, direction = 1 : i32, formal_name = "os2_200", formal_ordinal = 31 : i64, formal_path = "top.l.os2_200", formal_symbol = @s2.$root::@s22.top::@s23.top::@s42.l::@s43.load::@s106.os2_200, formal_type = !s2_200, internal_path = "top.l.os2_200", internal_symbol = @s2.$root::@s22.top::@s23.top::@s42.l::@s43.load::@s107.os2_200, is_ansi = true, is_net = false, node_id = 135 : i64, provenance = 1 : i32}> attributes {sdf_row = 31 : i32} {
          } {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 136 : i64, semantic_type = !s2_200}> {
              talos.sv.expression.named_value <{node_id = 137 : i64, referenced_path = "top.ns2_200", referenced_symbol = @s2.$root::@s22.top::@s23.top::@s39.ns2_200, semantic_type = !s2_200}> {
              }
              talos.sv.expression.empty_argument <{node_id = 138 : i64, semantic_type = !s2_200}> {
              }
            }
          }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "iu2_200", formal_ordinal = 32 : i64, formal_path = "top.l.iu2_200", formal_symbol = @s2.$root::@s22.top::@s23.top::@s42.l::@s43.load::@s108.iu2_200, formal_type = !u2_200, internal_path = "top.l.iu2_200", internal_symbol = @s2.$root::@s22.top::@s23.top::@s42.l::@s43.load::@s109.iu2_200, is_ansi = true, is_net = false, node_id = 139 : i64, provenance = 1 : i32}> attributes {sdf_interconnect = #d17, sdf_row = 32 : i32} {
          } {
            talos.sv.expression.named_value <{node_id = 140 : i64, referenced_path = "top.nu2_200", referenced_symbol = @s2.$root::@s22.top::@s23.top::@s40.nu2_200, semantic_type = !u2_200}> {
            }
          }
          talos.sv.port.connection <{actual_is_constant = false, direction = 1 : i32, formal_name = "ou2_200", formal_ordinal = 33 : i64, formal_path = "top.l.ou2_200", formal_symbol = @s2.$root::@s22.top::@s23.top::@s42.l::@s43.load::@s110.ou2_200, formal_type = !u2_200, internal_path = "top.l.ou2_200", internal_symbol = @s2.$root::@s22.top::@s23.top::@s42.l::@s43.load::@s111.ou2_200, is_ansi = true, is_net = false, node_id = 141 : i64, provenance = 1 : i32}> attributes {sdf_row = 33 : i32} {
          } {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 142 : i64, semantic_type = !u2_200}> {
              talos.sv.expression.named_value <{node_id = 143 : i64, referenced_path = "top.nu2_200", referenced_symbol = @s2.$root::@s22.top::@s23.top::@s40.nu2_200, semantic_type = !u2_200}> {
              }
              talos.sv.expression.empty_argument <{node_id = 144 : i64, semantic_type = !u2_200}> {
              }
            }
          }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "iv2_200", formal_ordinal = 34 : i64, formal_path = "top.l.iv2_200", formal_symbol = @s2.$root::@s22.top::@s23.top::@s42.l::@s43.load::@s112.iv2_200, formal_type = !v2_200, internal_path = "top.l.iv2_200", internal_symbol = @s2.$root::@s22.top::@s23.top::@s42.l::@s43.load::@s113.iv2_200, is_ansi = true, is_net = false, node_id = 145 : i64, provenance = 1 : i32}> attributes {sdf_interconnect = #d18, sdf_row = 34 : i32} {
          } {
            talos.sv.expression.named_value <{node_id = 146 : i64, referenced_path = "top.nv2_200", referenced_symbol = @s2.$root::@s22.top::@s23.top::@s41.nv2_200, semantic_type = !v2_200}> {
            }
          }
          talos.sv.port.connection <{actual_is_constant = false, direction = 1 : i32, formal_name = "ov2_200", formal_ordinal = 35 : i64, formal_path = "top.l.ov2_200", formal_symbol = @s2.$root::@s22.top::@s23.top::@s42.l::@s43.load::@s114.ov2_200, formal_type = !v2_200, internal_path = "top.l.ov2_200", internal_symbol = @s2.$root::@s22.top::@s23.top::@s42.l::@s43.load::@s115.ov2_200, is_ansi = true, is_net = false, node_id = 147 : i64, provenance = 1 : i32}> attributes {sdf_row = 35 : i32} {
          } {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 148 : i64, semantic_type = !v2_200}> {
              talos.sv.expression.named_value <{node_id = 149 : i64, referenced_path = "top.nv2_200", referenced_symbol = @s2.$root::@s22.top::@s23.top::@s41.nv2_200, semantic_type = !v2_200}> {
              }
              talos.sv.expression.empty_argument <{node_id = 150 : i64, semantic_type = !v2_200}> {
              }
            }
          }
          talos.sv.symbol.instance_body @s43.load <{hierarchical_name = "top.l", name = "load", node_id = 151 : i64}> attributes {simulation.vpi_definition_name = "load", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.port @s44.is4_40 <{direction = 0 : i32, hierarchical_name = "top.l.is4_40", name = "is4_40", node_id = 152 : i64, semantic_type = !s4_40}> {
            }
            talos.sv.symbol.net @s45.is4_40 <{hierarchical_name = "top.l.is4_40", is_implicit = false, name = "is4_40", net_kind = 1 : i32, node_id = 153 : i64, semantic_type = !s4_40}> {
            }
            talos.sv.symbol.port @s46.os4_40 <{direction = 1 : i32, hierarchical_name = "top.l.os4_40", name = "os4_40", node_id = 154 : i64, semantic_type = !s4_40}> {
            }
            talos.sv.symbol.net @s47.os4_40 <{hierarchical_name = "top.l.os4_40", is_implicit = false, name = "os4_40", net_kind = 1 : i32, node_id = 155 : i64, semantic_type = !s4_40}> {
            }
            talos.sv.symbol.port @s48.iu4_40 <{direction = 0 : i32, hierarchical_name = "top.l.iu4_40", name = "iu4_40", node_id = 156 : i64, semantic_type = !u4_40}> {
            }
            talos.sv.symbol.net @s49.iu4_40 <{hierarchical_name = "top.l.iu4_40", is_implicit = false, name = "iu4_40", net_kind = 1 : i32, node_id = 157 : i64, semantic_type = !u4_40}> {
            }
            talos.sv.symbol.port @s50.ou4_40 <{direction = 1 : i32, hierarchical_name = "top.l.ou4_40", name = "ou4_40", node_id = 158 : i64, semantic_type = !u4_40}> {
            }
            talos.sv.symbol.net @s51.ou4_40 <{hierarchical_name = "top.l.ou4_40", is_implicit = false, name = "ou4_40", net_kind = 1 : i32, node_id = 159 : i64, semantic_type = !u4_40}> {
            }
            talos.sv.symbol.port @s52.iv4_40 <{direction = 0 : i32, hierarchical_name = "top.l.iv4_40", name = "iv4_40", node_id = 160 : i64, semantic_type = !v4_40}> {
            }
            talos.sv.symbol.net @s53.iv4_40 <{hierarchical_name = "top.l.iv4_40", is_implicit = false, name = "iv4_40", net_kind = 1 : i32, node_id = 161 : i64, semantic_type = !v4_40}> {
            }
            talos.sv.symbol.port @s54.ov4_40 <{direction = 1 : i32, hierarchical_name = "top.l.ov4_40", name = "ov4_40", node_id = 162 : i64, semantic_type = !v4_40}> {
            }
            talos.sv.symbol.net @s55.ov4_40 <{hierarchical_name = "top.l.ov4_40", is_implicit = false, name = "ov4_40", net_kind = 1 : i32, node_id = 163 : i64, semantic_type = !v4_40}> {
            }
            talos.sv.symbol.port @s56.is4_100 <{direction = 0 : i32, hierarchical_name = "top.l.is4_100", name = "is4_100", node_id = 164 : i64, semantic_type = !s4_100}> {
            }
            talos.sv.symbol.net @s57.is4_100 <{hierarchical_name = "top.l.is4_100", is_implicit = false, name = "is4_100", net_kind = 1 : i32, node_id = 165 : i64, semantic_type = !s4_100}> {
            }
            talos.sv.symbol.port @s58.os4_100 <{direction = 1 : i32, hierarchical_name = "top.l.os4_100", name = "os4_100", node_id = 166 : i64, semantic_type = !s4_100}> {
            }
            talos.sv.symbol.net @s59.os4_100 <{hierarchical_name = "top.l.os4_100", is_implicit = false, name = "os4_100", net_kind = 1 : i32, node_id = 167 : i64, semantic_type = !s4_100}> {
            }
            talos.sv.symbol.port @s60.iu4_100 <{direction = 0 : i32, hierarchical_name = "top.l.iu4_100", name = "iu4_100", node_id = 168 : i64, semantic_type = !u4_100}> {
            }
            talos.sv.symbol.net @s61.iu4_100 <{hierarchical_name = "top.l.iu4_100", is_implicit = false, name = "iu4_100", net_kind = 1 : i32, node_id = 169 : i64, semantic_type = !u4_100}> {
            }
            talos.sv.symbol.port @s62.ou4_100 <{direction = 1 : i32, hierarchical_name = "top.l.ou4_100", name = "ou4_100", node_id = 170 : i64, semantic_type = !u4_100}> {
            }
            talos.sv.symbol.net @s63.ou4_100 <{hierarchical_name = "top.l.ou4_100", is_implicit = false, name = "ou4_100", net_kind = 1 : i32, node_id = 171 : i64, semantic_type = !u4_100}> {
            }
            talos.sv.symbol.port @s64.iv4_100 <{direction = 0 : i32, hierarchical_name = "top.l.iv4_100", name = "iv4_100", node_id = 172 : i64, semantic_type = !v4_100}> {
            }
            talos.sv.symbol.net @s65.iv4_100 <{hierarchical_name = "top.l.iv4_100", is_implicit = false, name = "iv4_100", net_kind = 1 : i32, node_id = 173 : i64, semantic_type = !v4_100}> {
            }
            talos.sv.symbol.port @s66.ov4_100 <{direction = 1 : i32, hierarchical_name = "top.l.ov4_100", name = "ov4_100", node_id = 174 : i64, semantic_type = !v4_100}> {
            }
            talos.sv.symbol.net @s67.ov4_100 <{hierarchical_name = "top.l.ov4_100", is_implicit = false, name = "ov4_100", net_kind = 1 : i32, node_id = 175 : i64, semantic_type = !v4_100}> {
            }
            talos.sv.symbol.port @s68.is4_200 <{direction = 0 : i32, hierarchical_name = "top.l.is4_200", name = "is4_200", node_id = 176 : i64, semantic_type = !s4_200}> {
            }
            talos.sv.symbol.net @s69.is4_200 <{hierarchical_name = "top.l.is4_200", is_implicit = false, name = "is4_200", net_kind = 1 : i32, node_id = 177 : i64, semantic_type = !s4_200}> {
            }
            talos.sv.symbol.port @s70.os4_200 <{direction = 1 : i32, hierarchical_name = "top.l.os4_200", name = "os4_200", node_id = 178 : i64, semantic_type = !s4_200}> {
            }
            talos.sv.symbol.net @s71.os4_200 <{hierarchical_name = "top.l.os4_200", is_implicit = false, name = "os4_200", net_kind = 1 : i32, node_id = 179 : i64, semantic_type = !s4_200}> {
            }
            talos.sv.symbol.port @s72.iu4_200 <{direction = 0 : i32, hierarchical_name = "top.l.iu4_200", name = "iu4_200", node_id = 180 : i64, semantic_type = !u4_200}> {
            }
            talos.sv.symbol.net @s73.iu4_200 <{hierarchical_name = "top.l.iu4_200", is_implicit = false, name = "iu4_200", net_kind = 1 : i32, node_id = 181 : i64, semantic_type = !u4_200}> {
            }
            talos.sv.symbol.port @s74.ou4_200 <{direction = 1 : i32, hierarchical_name = "top.l.ou4_200", name = "ou4_200", node_id = 182 : i64, semantic_type = !u4_200}> {
            }
            talos.sv.symbol.net @s75.ou4_200 <{hierarchical_name = "top.l.ou4_200", is_implicit = false, name = "ou4_200", net_kind = 1 : i32, node_id = 183 : i64, semantic_type = !u4_200}> {
            }
            talos.sv.symbol.port @s76.iv4_200 <{direction = 0 : i32, hierarchical_name = "top.l.iv4_200", name = "iv4_200", node_id = 184 : i64, semantic_type = !v4_200}> {
            }
            talos.sv.symbol.net @s77.iv4_200 <{hierarchical_name = "top.l.iv4_200", is_implicit = false, name = "iv4_200", net_kind = 1 : i32, node_id = 185 : i64, semantic_type = !v4_200}> {
            }
            talos.sv.symbol.port @s78.ov4_200 <{direction = 1 : i32, hierarchical_name = "top.l.ov4_200", name = "ov4_200", node_id = 186 : i64, semantic_type = !v4_200}> {
            }
            talos.sv.symbol.net @s79.ov4_200 <{hierarchical_name = "top.l.ov4_200", is_implicit = false, name = "ov4_200", net_kind = 1 : i32, node_id = 187 : i64, semantic_type = !v4_200}> {
            }
            talos.sv.symbol.port @s80.is2_40 <{direction = 0 : i32, hierarchical_name = "top.l.is2_40", name = "is2_40", node_id = 188 : i64, semantic_type = !s2_40}> {
            }
            talos.sv.symbol.variable @s81.is2_40 <{hierarchical_name = "top.l.is2_40", lifetime = 1 : i32, name = "is2_40", node_id = 189 : i64, semantic_type = !s2_40}> {
            }
            talos.sv.symbol.port @s82.os2_40 <{direction = 1 : i32, hierarchical_name = "top.l.os2_40", name = "os2_40", node_id = 190 : i64, semantic_type = !s2_40}> {
            }
            talos.sv.symbol.variable @s83.os2_40 <{hierarchical_name = "top.l.os2_40", lifetime = 1 : i32, name = "os2_40", node_id = 191 : i64, semantic_type = !s2_40}> {
            }
            talos.sv.symbol.port @s84.iu2_40 <{direction = 0 : i32, hierarchical_name = "top.l.iu2_40", name = "iu2_40", node_id = 192 : i64, semantic_type = !u2_40}> {
            }
            talos.sv.symbol.variable @s85.iu2_40 <{hierarchical_name = "top.l.iu2_40", lifetime = 1 : i32, name = "iu2_40", node_id = 193 : i64, semantic_type = !u2_40}> {
            }
            talos.sv.symbol.port @s86.ou2_40 <{direction = 1 : i32, hierarchical_name = "top.l.ou2_40", name = "ou2_40", node_id = 194 : i64, semantic_type = !u2_40}> {
            }
            talos.sv.symbol.variable @s87.ou2_40 <{hierarchical_name = "top.l.ou2_40", lifetime = 1 : i32, name = "ou2_40", node_id = 195 : i64, semantic_type = !u2_40}> {
            }
            talos.sv.symbol.port @s88.iv2_40 <{direction = 0 : i32, hierarchical_name = "top.l.iv2_40", name = "iv2_40", node_id = 196 : i64, semantic_type = !v2_40}> {
            }
            talos.sv.symbol.variable @s89.iv2_40 <{hierarchical_name = "top.l.iv2_40", lifetime = 1 : i32, name = "iv2_40", node_id = 197 : i64, semantic_type = !v2_40}> {
            }
            talos.sv.symbol.port @s90.ov2_40 <{direction = 1 : i32, hierarchical_name = "top.l.ov2_40", name = "ov2_40", node_id = 198 : i64, semantic_type = !v2_40}> {
            }
            talos.sv.symbol.variable @s91.ov2_40 <{hierarchical_name = "top.l.ov2_40", lifetime = 1 : i32, name = "ov2_40", node_id = 199 : i64, semantic_type = !v2_40}> {
            }
            talos.sv.symbol.port @s92.is2_100 <{direction = 0 : i32, hierarchical_name = "top.l.is2_100", name = "is2_100", node_id = 200 : i64, semantic_type = !s2_100}> {
            }
            talos.sv.symbol.variable @s93.is2_100 <{hierarchical_name = "top.l.is2_100", lifetime = 1 : i32, name = "is2_100", node_id = 201 : i64, semantic_type = !s2_100}> {
            }
            talos.sv.symbol.port @s94.os2_100 <{direction = 1 : i32, hierarchical_name = "top.l.os2_100", name = "os2_100", node_id = 202 : i64, semantic_type = !s2_100}> {
            }
            talos.sv.symbol.variable @s95.os2_100 <{hierarchical_name = "top.l.os2_100", lifetime = 1 : i32, name = "os2_100", node_id = 203 : i64, semantic_type = !s2_100}> {
            }
            talos.sv.symbol.port @s96.iu2_100 <{direction = 0 : i32, hierarchical_name = "top.l.iu2_100", name = "iu2_100", node_id = 204 : i64, semantic_type = !u2_100}> {
            }
            talos.sv.symbol.variable @s97.iu2_100 <{hierarchical_name = "top.l.iu2_100", lifetime = 1 : i32, name = "iu2_100", node_id = 205 : i64, semantic_type = !u2_100}> {
            }
            talos.sv.symbol.port @s98.ou2_100 <{direction = 1 : i32, hierarchical_name = "top.l.ou2_100", name = "ou2_100", node_id = 206 : i64, semantic_type = !u2_100}> {
            }
            talos.sv.symbol.variable @s99.ou2_100 <{hierarchical_name = "top.l.ou2_100", lifetime = 1 : i32, name = "ou2_100", node_id = 207 : i64, semantic_type = !u2_100}> {
            }
            talos.sv.symbol.port @s100.iv2_100 <{direction = 0 : i32, hierarchical_name = "top.l.iv2_100", name = "iv2_100", node_id = 208 : i64, semantic_type = !v2_100}> {
            }
            talos.sv.symbol.variable @s101.iv2_100 <{hierarchical_name = "top.l.iv2_100", lifetime = 1 : i32, name = "iv2_100", node_id = 209 : i64, semantic_type = !v2_100}> {
            }
            talos.sv.symbol.port @s102.ov2_100 <{direction = 1 : i32, hierarchical_name = "top.l.ov2_100", name = "ov2_100", node_id = 210 : i64, semantic_type = !v2_100}> {
            }
            talos.sv.symbol.variable @s103.ov2_100 <{hierarchical_name = "top.l.ov2_100", lifetime = 1 : i32, name = "ov2_100", node_id = 211 : i64, semantic_type = !v2_100}> {
            }
            talos.sv.symbol.port @s104.is2_200 <{direction = 0 : i32, hierarchical_name = "top.l.is2_200", name = "is2_200", node_id = 212 : i64, semantic_type = !s2_200}> {
            }
            talos.sv.symbol.variable @s105.is2_200 <{hierarchical_name = "top.l.is2_200", lifetime = 1 : i32, name = "is2_200", node_id = 213 : i64, semantic_type = !s2_200}> {
            }
            talos.sv.symbol.port @s106.os2_200 <{direction = 1 : i32, hierarchical_name = "top.l.os2_200", name = "os2_200", node_id = 214 : i64, semantic_type = !s2_200}> {
            }
            talos.sv.symbol.variable @s107.os2_200 <{hierarchical_name = "top.l.os2_200", lifetime = 1 : i32, name = "os2_200", node_id = 215 : i64, semantic_type = !s2_200}> {
            }
            talos.sv.symbol.port @s108.iu2_200 <{direction = 0 : i32, hierarchical_name = "top.l.iu2_200", name = "iu2_200", node_id = 216 : i64, semantic_type = !u2_200}> {
            }
            talos.sv.symbol.variable @s109.iu2_200 <{hierarchical_name = "top.l.iu2_200", lifetime = 1 : i32, name = "iu2_200", node_id = 217 : i64, semantic_type = !u2_200}> {
            }
            talos.sv.symbol.port @s110.ou2_200 <{direction = 1 : i32, hierarchical_name = "top.l.ou2_200", name = "ou2_200", node_id = 218 : i64, semantic_type = !u2_200}> {
            }
            talos.sv.symbol.variable @s111.ou2_200 <{hierarchical_name = "top.l.ou2_200", lifetime = 1 : i32, name = "ou2_200", node_id = 219 : i64, semantic_type = !u2_200}> {
            }
            talos.sv.symbol.port @s112.iv2_200 <{direction = 0 : i32, hierarchical_name = "top.l.iv2_200", name = "iv2_200", node_id = 220 : i64, semantic_type = !v2_200}> {
            }
            talos.sv.symbol.variable @s113.iv2_200 <{hierarchical_name = "top.l.iv2_200", lifetime = 1 : i32, name = "iv2_200", node_id = 221 : i64, semantic_type = !v2_200}> {
            }
            talos.sv.symbol.port @s114.ov2_200 <{direction = 1 : i32, hierarchical_name = "top.l.ov2_200", name = "ov2_200", node_id = 222 : i64, semantic_type = !v2_200}> {
            }
            talos.sv.symbol.variable @s115.ov2_200 <{hierarchical_name = "top.l.ov2_200", lifetime = 1 : i32, name = "ov2_200", node_id = 223 : i64, semantic_type = !v2_200}> {
            }
          }
        }
        talos.sv.symbol.procedural_block @s116 <{hierarchical_name = "top", node_id = 224 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.timed <{node_id = 225 : i64}> {
            talos.sv.timing.delay <{node_id = 226 : i64}> {
              talos.sv.expression.integer_literal <{constant_value = "4", is_declared_unsized = true, node_id = 227 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
              }
            }
            talos.sv.statement.expression_statement <{node_id = 228 : i64}> {
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$sdf_annotate", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 229 : i64, sdf_runtime = {call = 0 : i32, log = ""}, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s2.$root::@s22.top::@s23.top}> {
                talos.sv.expression.string_literal <{constant_value = "t.sdf", node_id = 230 : i64, semantic_type = !talos.ranged_packed_array<39 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> {
                }
              }
            }
          }
        }
      }
    }
  }
}
