// RUN: talos-opt %s --split-input-file --pass-pipeline='builtin.module(simulation.design(test-talos-redundant-wakeups))' -o /dev/null 2>&1 | FileCheck %s
// RUN: talos-opt %s --split-input-file --pass-pipeline='builtin.module(simulation.design(test-talos-redundant-wakeups{values-observed=true}))' -o /dev/null 2>&1 | FileCheck %s --check-prefix=SEEN

// IEEE 1800-2023 9.2.2.2.1, 9.4.2, 10.3.3, 16.5.1, 23.3.3.7: each process
// waits for a variable it never reads (storage 1). Extra runs can be dropped
// only when the process body, bit slices, and observers allow it. Storage 0 is
// the input.
!c = !simulation.context
!p = !simulation.process
!r = !simulation.ref<i8>
!r1 = !simulation.ref<i1>
!r16 = !simulation.ref<i16>
!r100 = !simulation.ref<i100>
!f = !simulation.ref<f64>
!l8 = !simulation.logic<8>
!n = !simulation.net<!l8>
!d = !simulation.driver<!l8>
!u = !simulation.unpacked_union<fields = [
  #simulation.field<name = "byte", type = i8, ordinal = 0, packedOffset = 0>,
  #simulation.field<name = "word", type = i32, ordinal = 1, packedOffset = 0>], isTagged = false>

module {
  simulation.design @reasons {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i8 design
    simulation.storage.decl 1 in 0 : i8 design
    simulation.storage.decl 2 in 0 : i8 design
    simulation.storage.decl 3 in 0 : i8 design
    simulation.storage.decl 4 in 0 : i8 design
    simulation.storage.decl 5 in 0 : i8 design
    simulation.storage.decl 6 in 0 : i8 design
    simulation.storage.decl 7 in 0 : i8 design
    simulation.storage.decl 8 in 0 : i8 design
    simulation.storage.decl 9 in 0 : i8 design
    simulation.storage.decl 10 in 0 : i8 design
    simulation.storage.decl 11 in 0 : i8 design
    simulation.storage.decl 12 in 0 : i8 design
    simulation.storage.decl 13 in 0 : i8 design
    simulation.storage.decl 14 in 0 : i8 design
    simulation.storage.decl 15 in 0 : f64 design
    simulation.storage.decl 16 in 0 : i1 design
    simulation.storage.decl 17 in 0 : i8 design
    simulation.storage.decl 18 in 0 : i8 design
    simulation.storage.decl 19 in 0 : i8 design
    simulation.storage.decl 20 in 0 : i8 design
    simulation.storage.decl 21 in 0 : i8 design
    simulation.storage.decl 22 in 0 : !u design
    simulation.storage.decl 23 in 0 : i8 design
    simulation.storage.decl 24 in 0 : i100 design
    simulation.storage.decl 25 in 0 : i16 design
    simulation.storage.decl 26 in 0 : i8 design
    simulation.storage.decl 27 in 0 : i16 design
    simulation.storage.decl 28 in 0 : i8 design
    simulation.storage.decl 29 in 0 : i16 design
    simulation.net.decl 0 in 0 : !l8 design
    simulation.net.decl 1 in 0 : !l8 design <{propagation_delays = array<i64: 5, 5, 5>}>
    simulation.net.decl 2 in 0 : !l8 design
    simulation.net.decl 3 in 0 : !l8 design
    simulation.net.connect.decl 0 in 0 2[0] to 3[0] width 8 reversed = false
    simulation.driver.decl 0 in 0 drives 0 : !l8 design
    simulation.driver.decl 1 in 0 drives 1 : !l8 design
    simulation.driver.decl 2 in 0 drives 2 : !l8 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "r"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "a"
    simulation.code_unit.decl 3 in 0 always_latch hierarchy "a"
    simulation.code_unit.decl 4 in 0 always hierarchy "a"
    simulation.code_unit.decl 5 in 0 always_comb hierarchy "a"
    simulation.code_unit.decl 6 in 0 initial hierarchy "a"
    simulation.code_unit.decl 7 in 0 always_comb hierarchy "a"
    simulation.code_unit.decl 8 in 0 always_comb hierarchy "a"
    simulation.code_unit.decl 9 in 0 always_comb hierarchy "a"
    simulation.code_unit.decl 10 in 0 always_comb hierarchy "a"
    simulation.code_unit.decl 11 in 0 continuous hierarchy "a"
    simulation.code_unit.decl 12 in 0 always_comb hierarchy "a"
    simulation.code_unit.decl 13 in 0 always_comb hierarchy "a"
    simulation.code_unit.decl 14 in 0 always_comb hierarchy "a"
    simulation.code_unit.decl 15 in 0 always_comb hierarchy "a"
    simulation.code_unit.decl 16 in 0 always_comb hierarchy "a"
    simulation.code_unit.decl 17 in 0 always_comb hierarchy "a"
    simulation.code_unit.decl 18 in 0 continuous hierarchy "a"
    simulation.code_unit.decl 19 in 0 continuous hierarchy "a"
    simulation.code_unit.decl 20 in 0 always_comb hierarchy "a"
    simulation.code_unit.decl 21 in 0 always_comb hierarchy "a"
    simulation.code_unit.decl 22 in 0 always_comb hierarchy "a"
    simulation.code_unit.decl 23 in 0 always_comb hierarchy "a"
    simulation.code_unit.decl 24 in 0 always_comb hierarchy "a"
    simulation.code_unit.decl 25 in 0 always_comb hierarchy "a"
    simulation.code_unit.decl 28 in 0 always_comb hierarchy "a"
    simulation.code_unit.decl 29 in 0 always_comb hierarchy "a"
    simulation.code_unit.decl 30 in 0 always_comb hierarchy "a"
    simulation.code_unit.decl 31 in 0 always_comb hierarchy "a"
    simulation.code_unit.decl 32 in 0 always_comb hierarchy "a"
    simulation.code_unit.decl 33 in 0 always_comb hierarchy "a"
    simulation.code_unit.decl 34 in 0 always_comb hierarchy "a"
    simulation.code_unit.decl 35 in 0 always_comb hierarchy "a"
    simulation.func @root(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %k7 = arith.constant 7 : i8
      %k1 = arith.constant 1 : i8
      %o3 = simulation.context.storage %c[3] : !r
      simulation.ref.store %k7 to %o3 : i8, !r
      %p0 = simulation.spawn @plain(%c) : !c -> !p
      %p1 = simulation.spawn @held(%c) : !c -> !p
      %p2 = simulation.spawn @waits_first(%c) : !c -> !p
      %p3 = simulation.spawn @writes_two(%c) : !c -> !p
      %p4 = simulation.spawn @obs(%c) : !c -> !p
      %p5 = simulation.spawn @counter(%c) : !c -> !p
      %p6 = simulation.spawn @unwaited(%c) : !c -> !p
      %p7 = simulation.spawn @bit_parts(%c) : !c -> !p
      %p8 = simulation.spawn @sampled(%c) : !c -> !p
      %p9 = simulation.spawn @two_waits(%c) : !c -> !p
      %p10 = simulation.spawn @counts_runs(%c) : !c -> !p
      %p11 = simulation.spawn @union_input(%c) : !c -> !p
      %p12 = simulation.spawn @time(%c) : !c -> !p
      %p13 = simulation.spawn @assign_drive(%c) : !c -> !p
      %p14 = simulation.spawn @twice(%c) : !c -> !p
      %p15 = simulation.spawn @twice_quiet(%c) : !c -> !p
      %p16 = simulation.spawn @follower(%c) : !c -> !p
      %p17 = simulation.spawn @twice_chain(%c) : !c -> !p
      %p18 = simulation.spawn @twice_link(%c) : !c -> !p
      %p19 = simulation.spawn @real_target(%c) : !c -> !p
      %p20 = simulation.spawn @drive_delayed(%c) : !c -> !p
      %p21 = simulation.spawn @drive_connected(%c) : !c -> !p
      %p22 = simulation.spawn @shared(%c, %k1) : !c, i8 -> !p
      %p23 = simulation.spawn @shared(%c, %k7) : !c, i8 -> !p
      %p25 = simulation.spawn @low(%c) : !c -> !p
      %p26 = simulation.spawn @high(%c) : !c -> !p
      %p27 = simulation.spawn @both(%c) : !c -> !p
      %p28 = simulation.spawn @low_quiet(%c) : !c -> !p
      %p29 = simulation.spawn @high_quiet(%c) : !c -> !p
      %p30 = simulation.spawn @both_quiet(%c) : !c -> !p
      %p31 = simulation.spawn @low_alone(%c) : !c -> !p
      %p32 = simulation.spawn @high_seen(%c) : !c -> !p
      %p33 = simulation.spawn @awaited(%c) : !c -> !p
      simulation.suspend.await %p33 to ^end
    ^end:
      simulation.return
    }
    // Plain always_comb; storing then reloading own temporary is not an input.
    // CHECK: @plain: 0[0+8]
    // SEEN: @plain: 0[0+8]
    simulation.func private @plain(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
      %a = simulation.context.storage %c[0] : !r
      %u = simulation.context.storage %c[1] : !r
      %t = simulation.context.storage %c[8] : !r
      %o = simulation.context.storage %c[2] : !r
      cf.br ^b
    ^b:
      %v = simulation.ref.load %a : !r -> i8
      simulation.ref.store %v to %t : i8, !r
      %v2 = simulation.ref.load %t : !r -> i8
      simulation.ref.store %v2 to %o : i8, !r
      simulation.suspend.any %a, %u edges [0, 0] to ^b : !r, !r
    }
    // Latch initialized by root: a run storing nothing leaves the equal value.
    // CHECK: @held: 0[0+8]
    simulation.func private @held(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 6 : i32, code_unit_id = 3 : i64}> {
      %a = simulation.context.storage %c[0] : !r
      %u = simulation.context.storage %c[1] : !r
      %o = simulation.context.storage %c[3] : !r
      %z = arith.constant 0 : i8
      cf.br ^b
    ^b:
      %v = simulation.ref.load %a : !r -> i8
      %w = arith.cmpi ne, %v, %z : i8
      cf.cond_br %w, ^s, ^w
    ^s:
      simulation.ref.store %v to %o : i8, !r
      cf.br ^w
    ^w:
      simulation.suspend.any %a, %u edges [0, 0] to ^b : !r, !r
    }
    // CHECK: @waits_first: keep, not a combinational process
    simulation.func private @waits_first(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 4 : i64}> {
      %a = simulation.context.storage %c[0] : !r
      %u = simulation.context.storage %c[1] : !r
      %o = simulation.context.storage %c[4] : !r
      cf.br ^w
    ^w:
      simulation.suspend.any %a, %u edges [0, 0] to ^b : !r, !r
    ^b:
      %v = simulation.ref.load %a : !r -> i8
      simulation.ref.store %v to %o : i8, !r
      cf.br ^w
    }
    // CHECK: @writes_two: keep, another writer
    simulation.func private @writes_two(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 5 : i64}> {
      %a = simulation.context.storage %c[0] : !r
      %u = simulation.context.storage %c[1] : !r
      %o = simulation.context.storage %c[5] : !r
      cf.br ^b
    ^b:
      %v = simulation.ref.load %a : !r -> i8
      simulation.ref.store %v to %o : i8, !r
      simulation.suspend.any %a, %u edges [0, 0] to ^b : !r, !r
    }
    // Non-comb writer/observers: writer(5), sampled_read(20), posedge(16),
    // change(14, 26, 29[8+8]).
    simulation.func private @obs(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 1 : i32, code_unit_id = 6 : i64}> {
      %o5 = simulation.context.storage %c[5] : !r
      %k1 = arith.constant 1 : i8
      simulation.ref.store %k1 to %o5 : i8, !r
      %o20 = simulation.context.storage %c[20] : !r
      %sr = simulation.assert.sampled_read %c from %o20 : (!c, !r) -> i8
      %o16 = simulation.context.storage %c[16] : !r1
      simulation.suspend.edge posedge %o16 to ^b1 : !r1
    ^b1:
      %o14 = simulation.context.storage %c[14] : !r
      simulation.suspend.change %o14 to ^b2 : !r
    ^b2:
      %o26 = simulation.context.storage %c[26] : !r
      simulation.suspend.change %o26 to ^b3 : !r
    ^b3:
      %p29 = simulation.context.storage %c[29] : !r16
      %hi = simulation.ref.extract %p29 from 8 : !r16 -> !r
      simulation.suspend.change %hi to ^end : !r
    ^end:
      simulation.return
    }
    // CHECK: @counter: keep, reads what it writes
    simulation.func private @counter(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 7 : i64}> {
      %u = simulation.context.storage %c[1] : !r
      %o = simulation.context.storage %c[6] : !r
      %k1 = arith.constant 1 : i8
      cf.br ^b
    ^b:
      %v = simulation.ref.load %o : !r -> i8
      %n = arith.addi %v, %k1 : i8
      simulation.ref.store %n to %o : i8, !r
      simulation.suspend.change %u to ^b : !r
    }
    // CHECK: @unwaited: keep, reads what it does not wait for
    simulation.func private @unwaited(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 8 : i64}> {
      %a = simulation.context.storage %c[0] : !r
      %u = simulation.context.storage %c[1] : !r
      %o = simulation.context.storage %c[7] : !r
      cf.br ^b
    ^b:
      %v = simulation.ref.load %a : !r -> i8
      simulation.ref.store %v to %o : i8, !r
      simulation.suspend.change %u to ^b : !r
    }
    // Bit slices: bits 4..5 of i8 (0) and bits 70..77 of i100 (24).
    // CHECK: @bit_parts: 0[4+2] 24[70+8]
    simulation.func private @bit_parts(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 9 : i64}> {
      %a = simulation.context.storage %c[0] : !r
      %w = simulation.context.storage %c[24] : !r100
      %o = simulation.context.storage %c[19] : !r
      %c4 = arith.constant 4 : i8
      %c70 = arith.constant 70 : i100
      cf.br ^b
    ^b:
      %v = simulation.ref.load %a : !r -> i8
      %s = arith.shrui %v, %c4 : i8
      %p = arith.trunci %s : i8 to i2
      %e = arith.extui %p : i2 to i8
      %wv = simulation.ref.load %w : !r100 -> i100
      %ws = arith.shrui %wv, %c70 : i100
      %wb = arith.trunci %ws : i100 to i8
      %m = arith.xori %e, %wb : i8
      simulation.ref.store %m to %o : i8, !r
      simulation.suspend.any %a, %w edges [0, 0] to ^b : !r, !r100
    }
    // Sampled read sees the preponed value (IEEE 1800-2023 16.5.1).
    // CHECK: @sampled: 0[0+8]
    simulation.func private @sampled(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 22 : i64}> {
      %a = simulation.context.storage %c[0] : !r
      %u = simulation.context.storage %c[1] : !r
      %o = simulation.context.storage %c[20] : !r
      %z = arith.constant 0 : i8
      cf.br ^b
    ^b:
      simulation.ref.store %z to %o : i8, !r
      %v = simulation.ref.load %a : !r -> i8
      simulation.ref.store %v to %o : i8, !r
      simulation.suspend.any %a, %u edges [0, 0] to ^b : !r, !r
    }
    // CHECK: @two_waits: keep, not a single wait for changes
    simulation.func private @two_waits(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 23 : i64}> {
      %a = simulation.context.storage %c[0] : !r
      %u = simulation.context.storage %c[1] : !r
      cf.br ^b
    ^b:
      simulation.suspend.change %a to ^s : !r
    ^s:
      simulation.suspend.change %u to ^b : !r
    }
    // CHECK: @counts_runs: keep, no equal runs at time zero and later
    simulation.func private @counts_runs(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 24 : i64}> {
      %u = simulation.context.storage %c[1] : !r
      %o = simulation.context.storage %c[21] : !r
      %k1 = arith.constant 1 : i8
      cf.br ^b(%k1 : i8)
    ^b(%k: i8):
      simulation.ref.store %k to %o : i8, !r
      %n = arith.addi %k, %k1 : i8
      simulation.suspend.change %u to ^b(%n : i8) : !r
    }
    // CHECK: @union_input: keep, reads an object without fixed bits
    simulation.func private @union_input(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 25 : i64}> {
      %un = simulation.context.storage %c[22] : !simulation.ref<!u>
      %u = simulation.context.storage %c[1] : !r
      %o = simulation.context.storage %c[23] : !r
      cf.br ^b
    ^b:
      %m = simulation.ref.subelement %un[[0]] : !simulation.ref<!u> -> !r
      %v = simulation.ref.load %m : !r -> i8
      simulation.ref.store %v to %o : i8, !r
      simulation.suspend.any %un, %u edges [0, 0] to ^b : !simulation.ref<!u>, !r
    }
    // CHECK: @time: keep, does more than assign signals
    simulation.func private @time(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 10 : i64}> {
      %u = simulation.context.storage %c[1] : !r
      %o = simulation.context.storage %c[9] : !r
      cf.br ^b
    ^b:
      %t = simulation.time.now %c
      %v = arith.trunci %t : i64 to i8
      simulation.ref.store %v to %o : i8, !r
      simulation.suspend.change %u to ^b : !r
    }
    // Continuous assign to variable and undelayed net.
    // CHECK: @assign_drive: 0[0+8]
    simulation.func private @assign_drive(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 7 : i32, code_unit_id = 11 : i64}> {
      %a = simulation.context.storage %c[0] : !r
      %u = simulation.context.storage %c[1] : !r
      %o = simulation.context.storage %c[10] : !r
      %d = simulation.context.driver %c[0] : !d
      cf.br ^b
    ^b:
      %v = simulation.ref.load %a : !r -> i8
      simulation.ref.store %v to %o : i8, !r
      %l = simulation.logic.from_bits %v : i8 -> !l8
      simulation.driver.drive %d = %l : !d, !l8
      simulation.suspend.any %a, %u edges [0, 0] to ^b : !r, !r
    }
    // CHECK: @twice: keep, an intermediate value can be seen
    simulation.func private @twice(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 12 : i64}> {
      %a = simulation.context.storage %c[0] : !r
      %u = simulation.context.storage %c[1] : !r
      %o = simulation.context.storage %c[16] : !r1
      %z = arith.constant false
      cf.br ^b
    ^b:
      simulation.ref.store %z to %o : i1, !r1
      %v = simulation.ref.load %a : !r -> i8
      %b = arith.trunci %v : i8 to i1
      simulation.ref.store %b to %o : i1, !r1
      simulation.suspend.any %a, %u edges [0, 0] to ^b : !r, !r
    }
    // CHECK: @twice_quiet: 0[0+8]
    // SEEN: @twice_quiet: keep, an intermediate value can be seen
    simulation.func private @twice_quiet(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 13 : i64}> {
      %a = simulation.context.storage %c[0] : !r
      %u = simulation.context.storage %c[1] : !r
      %o = simulation.context.storage %c[11] : !r
      %z = arith.constant 0 : i8
      cf.br ^b
    ^b:
      simulation.ref.store %z to %o : i8, !r
      %v = simulation.ref.load %a : !r -> i8
      simulation.ref.store %v to %o : i8, !r
      simulation.suspend.any %a, %u edges [0, 0] to ^b : !r, !r
    }
    // CHECK: @follower: 11[0+8]
    simulation.func private @follower(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 14 : i64}> {
      %a = simulation.context.storage %c[11] : !r
      %o = simulation.context.storage %c[12] : !r
      cf.br ^b
    ^b:
      %v = simulation.ref.load %a : !r -> i8
      simulation.ref.store %v to %o : i8, !r
      simulation.suspend.change %a to ^b : !r
    }
    // CHECK: @twice_chain: keep, an intermediate value can be seen
    simulation.func private @twice_chain(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 15 : i64}> {
      %a = simulation.context.storage %c[0] : !r
      %u = simulation.context.storage %c[1] : !r
      %o = simulation.context.storage %c[13] : !r
      %z = arith.constant 0 : i8
      cf.br ^b
    ^b:
      simulation.ref.store %z to %o : i8, !r
      %v = simulation.ref.load %a : !r -> i8
      simulation.ref.store %v to %o : i8, !r
      simulation.suspend.any %a, %u edges [0, 0] to ^b : !r, !r
    }
    // CHECK: @twice_link: keep, an intermediate value can be seen
    simulation.func private @twice_link(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 16 : i64}> {
      %a = simulation.context.storage %c[13] : !r
      %o = simulation.context.storage %c[14] : !r
      %z = arith.constant 0 : i8
      cf.br ^b
    ^b:
      simulation.ref.store %z to %o : i8, !r
      %v = simulation.ref.load %a : !r -> i8
      simulation.ref.store %v to %o : i8, !r
      simulation.suspend.change %a to ^b : !r
    }
    // NaN is not equal to itself.
    // CHECK: @real_target: keep, writes an object without fixed bits
    simulation.func private @real_target(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 17 : i64}> {
      %a = simulation.context.storage %c[0] : !r
      %u = simulation.context.storage %c[1] : !r
      %o = simulation.context.storage %c[15] : !f
      cf.br ^b
    ^b:
      %v = simulation.ref.load %a : !r -> i8
      %r = arith.uitofp %v : i8 to f64
      simulation.ref.store %r to %o : f64, !f
      simulation.suspend.any %a, %u edges [0, 0] to ^b : !r, !r
    }
    // CHECK: @drive_delayed: keep, does more than assign signals
    simulation.func private @drive_delayed(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 7 : i32, code_unit_id = 18 : i64}> {
      %a = simulation.context.storage %c[0] : !r
      %u = simulation.context.storage %c[1] : !r
      %d = simulation.context.driver %c[1] : !d
      cf.br ^b
    ^b:
      %v = simulation.ref.load %a : !r -> i8
      %l = simulation.logic.from_bits %v : i8 -> !l8
      simulation.driver.drive %d = %l : !d, !l8
      simulation.suspend.any %a, %u edges [0, 0] to ^b : !r, !r
    }
    // CHECK: @drive_connected: keep, reads what it writes
    simulation.func private @drive_connected(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 7 : i32, code_unit_id = 19 : i64}> {
      %a = simulation.context.net %c[3] : !n
      %u = simulation.context.storage %c[1] : !r
      %d = simulation.context.driver %c[2] : !d
      cf.br ^b
    ^b:
      %v = simulation.net.read %a : !n -> !l8
      simulation.driver.drive %d = %v : !d, !l8
      simulation.suspend.any %a, %u edges [0, 0] to ^b : !n, !r
    }
    // CHECK: @shared: keep, not started exactly once
    simulation.func private @shared(%c: !c {simulation.capture_kind = 0 : i32}, %v: i8 {simulation.capture_kind = 1 : i32}) <{entry_kind = 4 : i32, code_unit_id = 20 : i64}> {
      %u = simulation.context.storage %c[1] : !r
      %o = simulation.context.storage %c[17] : !r
      cf.br ^b
    ^b:
      simulation.ref.store %v to %o : i8, !r
      simulation.suspend.change %u to ^b : !r
    }
    // CHECK: @awaited: keep, not started exactly once
    simulation.func private @awaited(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 21 : i64}> {
      %a = simulation.context.storage %c[0] : !r
      %u = simulation.context.storage %c[1] : !r
      %o = simulation.context.storage %c[18] : !r
      cf.br ^b
    ^b:
      %v = simulation.ref.load %a : !r -> i8
      simulation.ref.store %v to %o : i8, !r
      simulation.suspend.any %a, %u edges [0, 0] to ^b : !r, !r
    }
    // Disjoint parts of one i16 variable: seen through waiter (low/high/both),
    // quiet follower (low_quiet/high_quiet/both_quiet), and single seen part.
    // CHECK: @low: keep, an intermediate value can be seen
    simulation.func private @low(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 28 : i64}> {
      %a = simulation.context.storage %c[0] : !r
      %u = simulation.context.storage %c[1] : !r
      %p = simulation.context.storage %c[25] : !r16
      %o = simulation.ref.extract %p from 0 : !r16 -> !r
      %z = arith.constant 0 : i8
      cf.br ^b
    ^b:
      simulation.ref.store %z to %o : i8, !r
      %v = simulation.ref.load %a : !r -> i8
      simulation.ref.store %v to %o : i8, !r
      simulation.suspend.any %a, %u edges [0, 0] to ^b : !r, !r
    }
    // CHECK: @high: keep, an intermediate value can be seen
    simulation.func private @high(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 29 : i64}> {
      %a = simulation.context.storage %c[0] : !r
      %u = simulation.context.storage %c[1] : !r
      %p = simulation.context.storage %c[25] : !r16
      %o = simulation.ref.extract %p from 8 : !r16 -> !r
      %z = arith.constant 0 : i8
      cf.br ^b
    ^b:
      simulation.ref.store %z to %o : i8, !r
      %v = simulation.ref.load %a : !r -> i8
      simulation.ref.store %v to %o : i8, !r
      simulation.suspend.any %a, %u edges [0, 0] to ^b : !r, !r
    }
    // CHECK: @both: keep, an intermediate value can be seen
    simulation.func private @both(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 30 : i64}> {
      %p = simulation.context.storage %c[25] : !r16
      %o = simulation.context.storage %c[26] : !r
      %z = arith.constant 0 : i8
      cf.br ^b
    ^b:
      simulation.ref.store %z to %o : i8, !r
      %v = simulation.ref.load %p : !r16 -> i16
      %b = arith.trunci %v : i16 to i8
      simulation.ref.store %b to %o : i8, !r
      simulation.suspend.change %p to ^b : !r16
    }
    // CHECK: @low_quiet: 0[0+8]
    simulation.func private @low_quiet(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 31 : i64}> {
      %a = simulation.context.storage %c[0] : !r
      %u = simulation.context.storage %c[1] : !r
      %p = simulation.context.storage %c[27] : !r16
      %o = simulation.ref.extract %p from 0 : !r16 -> !r
      %z = arith.constant 0 : i8
      cf.br ^b
    ^b:
      simulation.ref.store %z to %o : i8, !r
      %v = simulation.ref.load %a : !r -> i8
      simulation.ref.store %v to %o : i8, !r
      simulation.suspend.any %a, %u edges [0, 0] to ^b : !r, !r
    }
    // CHECK: @high_quiet: 0[0+8]
    simulation.func private @high_quiet(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 32 : i64}> {
      %a = simulation.context.storage %c[0] : !r
      %u = simulation.context.storage %c[1] : !r
      %p = simulation.context.storage %c[27] : !r16
      %o = simulation.ref.extract %p from 8 : !r16 -> !r
      %z = arith.constant 0 : i8
      cf.br ^b
    ^b:
      simulation.ref.store %z to %o : i8, !r
      %v = simulation.ref.load %a : !r -> i8
      simulation.ref.store %v to %o : i8, !r
      simulation.suspend.any %a, %u edges [0, 0] to ^b : !r, !r
    }
    // CHECK: @both_quiet: 27[0+8]
    simulation.func private @both_quiet(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 33 : i64}> {
      %p = simulation.context.storage %c[27] : !r16
      %o = simulation.context.storage %c[28] : !r
      %z = arith.constant 0 : i8
      cf.br ^b
    ^b:
      simulation.ref.store %z to %o : i8, !r
      %v = simulation.ref.load %p : !r16 -> i16
      %b = arith.trunci %v : i16 to i8
      simulation.ref.store %b to %o : i8, !r
      simulation.suspend.change %p to ^b : !r16
    }
    // CHECK: @low_alone: 0[0+8]
    simulation.func private @low_alone(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 34 : i64}> {
      %a = simulation.context.storage %c[0] : !r
      %u = simulation.context.storage %c[1] : !r
      %p = simulation.context.storage %c[29] : !r16
      %o = simulation.ref.extract %p from 0 : !r16 -> !r
      %z = arith.constant 0 : i8
      cf.br ^b
    ^b:
      simulation.ref.store %z to %o : i8, !r
      %v = simulation.ref.load %a : !r -> i8
      simulation.ref.store %v to %o : i8, !r
      simulation.suspend.any %a, %u edges [0, 0] to ^b : !r, !r
    }
    // CHECK: @high_seen: keep, an intermediate value can be seen
    simulation.func private @high_seen(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 35 : i64}> {
      %a = simulation.context.storage %c[0] : !r
      %u = simulation.context.storage %c[1] : !r
      %p = simulation.context.storage %c[29] : !r16
      %o = simulation.ref.extract %p from 8 : !r16 -> !r
      %z = arith.constant 0 : i8
      cf.br ^b
    ^b:
      simulation.ref.store %z to %o : i8, !r
      %v = simulation.ref.load %a : !r -> i8
      simulation.ref.store %v to %o : i8, !r
      simulation.suspend.any %a, %u edges [0, 0] to ^b : !r, !r
    }
  }
}

// -----

// IEEE 1800-2023 10.6.2: variable release keeps value until the next run.
!c = !simulation.context
!r = !simulation.ref<i8>
module {
  simulation.design @forced {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i8 design
    simulation.storage.decl 1 in 0 : i8 design
    simulation.storage.decl 2 in 0 : i8 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "r"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "a"
    simulation.func @root(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %p0 = simulation.spawn @forced_once(%c) : !c -> !simulation.process
      %o = simulation.context.storage %c[2] : !r
      simulation.release_override %o assign false : !r
      simulation.return
    }
    // CHECK: @forced_once: keep, a force or release in the design
    simulation.func private @forced_once(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
      %a = simulation.context.storage %c[0] : !r
      %u = simulation.context.storage %c[1] : !r
      %o = simulation.context.storage %c[2] : !r
      cf.br ^b
    ^b:
      %v = simulation.ref.load %a : !r -> i8
      simulation.ref.store %v to %o : i8, !r
      simulation.suspend.any %a, %u edges [0, 0] to ^b : !r, !r
    }
  }
}

// -----

// IEEE 1800-2023 10.6.2: net release restores driver values.
!c = !simulation.context
!r = !simulation.ref<i8>
!n1 = !simulation.net<!simulation.logic<1>>
module {
  simulation.design @forced_net {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i8 design
    simulation.storage.decl 1 in 0 : i8 design
    simulation.storage.decl 2 in 0 : i8 design
    simulation.net.decl 0 in 0 : !simulation.logic<1> design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "r"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "a"
    simulation.func @root(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %p0 = simulation.spawn @forced_net_once(%c) : !c -> !simulation.process
      %n = simulation.context.net %c[0] : !n1
      simulation.release_override %n assign false : !n1
      simulation.return
    }
    // CHECK: @forced_net_once: keep, a force or release in the design
    simulation.func private @forced_net_once(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
      %a = simulation.context.storage %c[0] : !r
      %u = simulation.context.storage %c[1] : !r
      %o = simulation.context.storage %c[2] : !r
      cf.br ^b
    ^b:
      %v = simulation.ref.load %a : !r -> i8
      simulation.ref.store %v to %o : i8, !r
      simulation.suspend.any %a, %u edges [0, 0] to ^b : !r, !r
    }
  }
}

// -----

// A waveform dump could show each intermediate value.
!c = !simulation.context
!r = !simulation.ref<i8>
module {
  simulation.design @dumped {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i8 design
    simulation.storage.decl 1 in 0 : i8 design
    simulation.storage.decl 2 in 0 : i8 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "r"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "a"
    simulation.func @root(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %p0 = simulation.spawn @dumped_once(%c) : !c -> !simulation.process
      simulation.dump.flush %c : (!c) -> ()
      simulation.return
    }
    // CHECK: @dumped_once: keep, an intermediate value can be seen
    simulation.func private @dumped_once(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
      %a = simulation.context.storage %c[0] : !r
      %u = simulation.context.storage %c[1] : !r
      %o = simulation.context.storage %c[2] : !r
      %z = arith.constant 0 : i8
      cf.br ^b
    ^b:
      simulation.ref.store %z to %o : i8, !r
      %v = simulation.ref.load %a : !r -> i8
      simulation.ref.store %v to %o : i8, !r
      simulation.suspend.any %a, %u edges [0, 0] to ^b : !r, !r
    }
  }
}

// -----

// A context DPI import can call an exported function (IEEE 1800-2023 35.5.3).
!c = !simulation.context
!r = !simulation.ref<i8>
module {
  simulation.design @foreign {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i8 design
    simulation.storage.decl 1 in 0 : i8 design
    simulation.storage.decl 2 in 0 : i8 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "r"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "a"
    simulation.func @root(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %p0 = simulation.spawn @foreign_once(%c) : !c -> !simulation.process
      %s = simulation.dpi.call "host" id 200 scope 0 context %c : !c() <{
        abi_signature = [], is_context = true, is_pure = false, is_task = false,
        source_column = 1 : i32, source_file = "h.sv", source_line = 1 : i32
      }> : () -> !runtime.status
      simulation.return
    }
    // CHECK: @foreign_once: keep, foreign code may access the design
    simulation.func private @foreign_once(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
      %a = simulation.context.storage %c[0] : !r
      %u = simulation.context.storage %c[1] : !r
      %o = simulation.context.storage %c[2] : !r
      cf.br ^b
    ^b:
      %v = simulation.ref.load %a : !r -> i8
      simulation.ref.store %v to %o : i8, !r
      simulation.suspend.any %a, %u edges [0, 0] to ^b : !r, !r
    }
  }
}

// -----

// A wait expression receives a reference via observer.bind, so it could write.
!c = !simulation.context
!r = !simulation.ref<i8>
module {
  simulation.design @evaluated {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i8 design
    simulation.storage.decl 1 in 0 : i8 design
    simulation.storage.decl 2 in 0 : i8 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "r"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "a"
    simulation.code_unit.decl 3 in 0 observer hierarchy "v"
    simulation.func @root(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %p0 = simulation.spawn @evaluated_once(%c) : !c -> !simulation.process
      %o = simulation.context.storage %c[2] : !r
      %v = simulation.ref.load %o : !r -> i8
      %ob = simulation.observer.bind @value values(%o, %o : !r, !r) captures 1 : !simulation.observer<i8>
      simulation.suspend.observe %ob, %v conditions 0 edges [0] indices [-1] to ^end : !simulation.observer<i8>, i8
    ^end:
      simulation.return
    }
    // CHECK: @evaluated_once: keep, another writer
    simulation.func private @evaluated_once(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
      %a = simulation.context.storage %c[0] : !r
      %u = simulation.context.storage %c[1] : !r
      %o = simulation.context.storage %c[2] : !r
      cf.br ^b
    ^b:
      %v = simulation.ref.load %a : !r -> i8
      simulation.ref.store %v to %o : i8, !r
      simulation.suspend.any %a, %u edges [0, 0] to ^b : !r, !r
    }
    simulation.func private @value(%c: !c {simulation.capture_kind = 0 : i32}, %o: !r {simulation.capture_kind = 1 : i32}) -> i8 <{entry_kind = 14 : i32, code_unit_id = 3 : i64}> {
      %v = simulation.ref.load %o : !r -> i8
      simulation.return %v : i8
    }
  }
}
