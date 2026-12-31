// RUN: talos-opt %s --split-input-file --pass-pipeline='builtin.module(simulation.design(test-talos-redundant-wakeups))' -o /dev/null 2>&1 | FileCheck %s
// RUN: talos-opt %s --split-input-file --pass-pipeline='builtin.module(simulation.design(test-talos-redundant-wakeups{values-observed=true}))' -o /dev/null 2>&1 | FileCheck %s --check-prefix=SEEN

// IEEE 1800-2023 9.2.2.2.1: each process waits for a variable that it never
// reads. Its extra runs have no effect only if the rest of the process allows
// that. Variables 0 (a) and 1 (unused) are the inputs.
!ref = !simulation.ref<i8>
!union = !simulation.unpacked_union<fields = [
  #simulation.field<name = "byte", type = i8, ordinal = 0, packedOffset = 0>,
  #simulation.field<name = "word", type = i32, ordinal = 1, packedOffset = 0>], isTagged = false>
!real = !simulation.ref<f64>
!net = !simulation.net<!simulation.logic<8>>
!driver = !simulation.driver<!simulation.logic<8>>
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
    simulation.storage.decl 15 in 0 : i8 design
    simulation.storage.decl 16 in 0 : i8 design
    simulation.storage.decl 17 in 0 : f64 design
    simulation.storage.decl 18 in 0 : i1 design
    simulation.storage.decl 19 in 0 : i8 design
    simulation.storage.decl 20 in 0 : i8 design
    simulation.storage.decl 21 in 0 : i8 design
    simulation.storage.decl 22 in 0 : i8 design
    simulation.storage.decl 23 in 0 : i8 design
    simulation.storage.decl 24 in 0 : !union design
    simulation.storage.decl 25 in 0 : i8 design
    simulation.storage.decl 26 in 0 : i100 design
    simulation.storage.decl 27 in 0 : i8 design
    simulation.net.decl 0 in 0 : !simulation.logic<8> design
    simulation.net.decl 1 in 0 : !simulation.logic<8> design <{propagation_delays = array<i64: 5, 5, 5>}>
    simulation.net.decl 2 in 0 : !simulation.logic<8> design
    simulation.net.decl 3 in 0 : !simulation.logic<8> design
    simulation.net.connect.decl 0 in 0 2[0] to 3[0] width 8 reversed = false
    simulation.driver.decl 0 in 0 drives 0 : !simulation.logic<8> design
    simulation.driver.decl 1 in 0 drives 1 : !simulation.logic<8> design
    simulation.driver.decl 2 in 0 drives 2 : !simulation.logic<8> design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "plain"
    simulation.code_unit.decl 3 in 0 always_latch hierarchy "held"
    simulation.code_unit.decl 4 in 0 always hierarchy "waits_first"
    simulation.code_unit.decl 5 in 0 always_comb hierarchy "writes_two"
    simulation.code_unit.decl 6 in 0 initial hierarchy "writer"
    simulation.code_unit.decl 7 in 0 always_comb hierarchy "counter"
    simulation.code_unit.decl 8 in 0 always_comb hierarchy "unwaited"
    simulation.code_unit.decl 9 in 0 always_comb hierarchy "own_first"
    simulation.code_unit.decl 10 in 0 always_comb hierarchy "time"
    simulation.code_unit.decl 11 in 0 continuous hierarchy "assign"
    simulation.code_unit.decl 12 in 0 always_comb hierarchy "twice"
    simulation.code_unit.decl 13 in 0 initial hierarchy "edge"
    simulation.code_unit.decl 14 in 0 always_comb hierarchy "twice_quiet"
    simulation.code_unit.decl 15 in 0 always_comb hierarchy "follower"
    simulation.code_unit.decl 16 in 0 always_comb hierarchy "twice_chain"
    simulation.code_unit.decl 17 in 0 always_comb hierarchy "twice_link"
    simulation.code_unit.decl 18 in 0 initial hierarchy "change"
    simulation.code_unit.decl 19 in 0 always_comb hierarchy "real_target"
    simulation.code_unit.decl 20 in 0 continuous hierarchy "drive"
    simulation.code_unit.decl 21 in 0 continuous hierarchy "drive_delayed"
    simulation.code_unit.decl 22 in 0 continuous hierarchy "drive_connected"
    simulation.code_unit.decl 23 in 0 always_comb hierarchy "shared"
    simulation.code_unit.decl 24 in 0 always_comb hierarchy "awaited"
    simulation.code_unit.decl 25 in 0 always_comb hierarchy "uses_part"
    simulation.code_unit.decl 26 in 0 always_comb hierarchy "sampled"
    simulation.code_unit.decl 27 in 0 initial hierarchy "assertion"
    simulation.code_unit.decl 28 in 0 always_comb hierarchy "two_waits"
    simulation.code_unit.decl 29 in 0 always_comb hierarchy "counts_runs"
    simulation.code_unit.decl 30 in 0 always_comb hierarchy "union_input"
    simulation.code_unit.decl 31 in 0 always_comb hierarchy "wide_part"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %seven = arith.constant 7 : i8
      %held = simulation.context.storage %ctx[3] : !ref
      simulation.ref.store %seven to %held : i8, !ref
      %p0 = simulation.spawn @plain(%ctx) : !simulation.context -> !simulation.process
      %p1 = simulation.spawn @held(%ctx) : !simulation.context -> !simulation.process
      %p2 = simulation.spawn @waits_first(%ctx) : !simulation.context -> !simulation.process
      %p3 = simulation.spawn @writes_two(%ctx) : !simulation.context -> !simulation.process
      %p4 = simulation.spawn @writer(%ctx) : !simulation.context -> !simulation.process
      %p5 = simulation.spawn @counter(%ctx) : !simulation.context -> !simulation.process
      %p6 = simulation.spawn @unwaited(%ctx) : !simulation.context -> !simulation.process
      %p7 = simulation.spawn @own_first(%ctx) : !simulation.context -> !simulation.process
      %p8 = simulation.spawn @time(%ctx) : !simulation.context -> !simulation.process
      %p9 = simulation.spawn @assign(%ctx) : !simulation.context -> !simulation.process
      %p10 = simulation.spawn @twice(%ctx) : !simulation.context -> !simulation.process
      %p11 = simulation.spawn @edge(%ctx) : !simulation.context -> !simulation.process
      %p12 = simulation.spawn @twice_quiet(%ctx) : !simulation.context -> !simulation.process
      %p13 = simulation.spawn @follower(%ctx) : !simulation.context -> !simulation.process
      %p14 = simulation.spawn @twice_chain(%ctx) : !simulation.context -> !simulation.process
      %p15 = simulation.spawn @twice_link(%ctx) : !simulation.context -> !simulation.process
      %p23 = simulation.spawn @change(%ctx) : !simulation.context -> !simulation.process
      %p24 = simulation.spawn @uses_part(%ctx) : !simulation.context -> !simulation.process
      %p25 = simulation.spawn @sampled(%ctx) : !simulation.context -> !simulation.process
      %p26 = simulation.spawn @assertion(%ctx) : !simulation.context -> !simulation.process
      %p30 = simulation.spawn @two_waits(%ctx) : !simulation.context -> !simulation.process
      %p31 = simulation.spawn @counts_runs(%ctx) : !simulation.context -> !simulation.process
      %p32 = simulation.spawn @union_input(%ctx) : !simulation.context -> !simulation.process
      %p33 = simulation.spawn @wide_part(%ctx) : !simulation.context -> !simulation.process
      %p16 = simulation.spawn @real_target(%ctx) : !simulation.context -> !simulation.process
      %p17 = simulation.spawn @drive(%ctx) : !simulation.context -> !simulation.process
      %p18 = simulation.spawn @drive_delayed(%ctx) : !simulation.context -> !simulation.process
      %p19 = simulation.spawn @drive_connected(%ctx) : !simulation.context -> !simulation.process
      %one = arith.constant 1 : i8
      %p20 = simulation.spawn @shared(%ctx, %one) : !simulation.context, i8 -> !simulation.process
      %p21 = simulation.spawn @shared(%ctx, %seven) : !simulation.context, i8 -> !simulation.process
      %p22 = simulation.spawn @awaited(%ctx) : !simulation.context -> !simulation.process
      simulation.suspend.await %p22 to ^end
    ^end:
      simulation.return
    }
    // CHECK: @plain: 0[0+8]
    simulation.func private @plain(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
      %a = simulation.context.storage %ctx[0] : !ref
      %unused = simulation.context.storage %ctx[1] : !ref
      %out = simulation.context.storage %ctx[2] : !ref
      cf.br ^body
    ^body:
      %value = simulation.ref.load %a : !ref -> i8
      simulation.ref.store %value to %out : i8, !ref
      simulation.suspend.any %a, %unused edges [0, 0] to ^body : !ref, !ref
    }
    // A run that stores nothing leaves what an equal run left. The initial
    // value from the declaration comes before all runs.
    // CHECK: @held: 0[0+8]
    simulation.func private @held(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 6 : i32, code_unit_id = 3 : i64}> {
      %a = simulation.context.storage %ctx[0] : !ref
      %unused = simulation.context.storage %ctx[1] : !ref
      %out = simulation.context.storage %ctx[3] : !ref
      %zero = arith.constant 0 : i8
      cf.br ^body
    ^body:
      %value = simulation.ref.load %a : !ref -> i8
      %write = arith.cmpi ne, %value, %zero : i8
      cf.cond_br %write, ^store, ^wait
    ^store:
      simulation.ref.store %value to %out : i8, !ref
      cf.br ^wait
    ^wait:
      simulation.suspend.any %a, %unused edges [0, 0] to ^body : !ref, !ref
    }
    // The unused variable can cause the first run.
    // CHECK: @waits_first: keep, not a combinational process
    simulation.func private @waits_first(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 4 : i64}> {
      %a = simulation.context.storage %ctx[0] : !ref
      %unused = simulation.context.storage %ctx[1] : !ref
      %out = simulation.context.storage %ctx[4] : !ref
      cf.br ^wait
    ^wait:
      simulation.suspend.any %a, %unused edges [0, 0] to ^body : !ref, !ref
    ^body:
      %value = simulation.ref.load %a : !ref -> i8
      simulation.ref.store %value to %out : i8, !ref
      cf.br ^wait
    }
    // CHECK: @writes_two: keep, another writer
    simulation.func private @writes_two(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 5 : i64}> {
      %a = simulation.context.storage %ctx[0] : !ref
      %unused = simulation.context.storage %ctx[1] : !ref
      %out = simulation.context.storage %ctx[5] : !ref
      cf.br ^body
    ^body:
      %value = simulation.ref.load %a : !ref -> i8
      simulation.ref.store %value to %out : i8, !ref
      simulation.suspend.any %a, %unused edges [0, 0] to ^body : !ref, !ref
    }
    simulation.func private @writer(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 1 : i32, code_unit_id = 6 : i64}> {
      %out = simulation.context.storage %ctx[5] : !ref
      %one = arith.constant 1 : i8
      simulation.ref.store %one to %out : i8, !ref
      simulation.return
    }
    // CHECK: @counter: keep, reads what it writes
    simulation.func private @counter(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 7 : i64}> {
      %unused = simulation.context.storage %ctx[1] : !ref
      %out = simulation.context.storage %ctx[6] : !ref
      %one = arith.constant 1 : i8
      cf.br ^body
    ^body:
      %value = simulation.ref.load %out : !ref -> i8
      %next = arith.addi %value, %one : i8
      simulation.ref.store %next to %out : i8, !ref
      simulation.suspend.change %unused to ^body : !ref
    }
    // CHECK: @unwaited: keep, reads what it does not wait for
    simulation.func private @unwaited(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 8 : i64}> {
      %a = simulation.context.storage %ctx[0] : !ref
      %unused = simulation.context.storage %ctx[1] : !ref
      %out = simulation.context.storage %ctx[7] : !ref
      cf.br ^body
    ^body:
      %value = simulation.ref.load %a : !ref -> i8
      simulation.ref.store %value to %out : i8, !ref
      simulation.suspend.change %unused to ^body : !ref
    }
    // What the process has stored before is not an input.
    // CHECK: @own_first: 0[0+8]
    simulation.func private @own_first(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 9 : i64}> {
      %a = simulation.context.storage %ctx[0] : !ref
      %unused = simulation.context.storage %ctx[1] : !ref
      %temporary = simulation.context.storage %ctx[8] : !ref
      %out = simulation.context.storage %ctx[9] : !ref
      cf.br ^body
    ^body:
      %value = simulation.ref.load %a : !ref -> i8
      simulation.ref.store %value to %temporary : i8, !ref
      %again = simulation.ref.load %temporary : !ref -> i8
      simulation.ref.store %again to %out : i8, !ref
      simulation.suspend.any %a, %unused edges [0, 0] to ^body : !ref, !ref
    }
    // Only bits 4 and 5 of the loaded value make a difference.
    // CHECK: @uses_part: 0[4+2]
    simulation.func private @uses_part(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 25 : i64}> {
      %a = simulation.context.storage %ctx[0] : !ref
      %out = simulation.context.storage %ctx[21] : !ref
      %four = arith.constant 4 : i8
      cf.br ^body
    ^body:
      %value = simulation.ref.load %a : !ref -> i8
      %shifted = arith.shrui %value, %four : i8
      %part = arith.trunci %shifted : i8 to i2
      %result = arith.extui %part : i2 to i8
      simulation.ref.store %result to %out : i8, !ref
      simulation.suspend.change %a to ^body : !ref
    }
    // An assertion reads the value from before the time slot (IEEE 1800-2023
    // 16.5.1), which no run changes.
    // CHECK: @sampled: 0[0+8]
    simulation.func private @sampled(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 26 : i64}> {
      %a = simulation.context.storage %ctx[0] : !ref
      %unused = simulation.context.storage %ctx[1] : !ref
      %out = simulation.context.storage %ctx[22] : !ref
      %zero = arith.constant 0 : i8
      cf.br ^body
    ^body:
      simulation.ref.store %zero to %out : i8, !ref
      %value = simulation.ref.load %a : !ref -> i8
      simulation.ref.store %value to %out : i8, !ref
      simulation.suspend.any %a, %unused edges [0, 0] to ^body : !ref, !ref
    }
    simulation.func private @assertion(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 1 : i32, code_unit_id = 27 : i64}> {
      %out = simulation.context.storage %ctx[22] : !ref
      %value = simulation.assert.sampled_read %ctx from %out : (!simulation.context, !ref) -> i8
      simulation.return
    }
    // CHECK: @two_waits: keep, not a single wait for changes
    simulation.func private @two_waits(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 28 : i64}> {
      %a = simulation.context.storage %ctx[0] : !ref
      %unused = simulation.context.storage %ctx[1] : !ref
      cf.br ^body
    ^body:
      simulation.suspend.change %a to ^second : !ref
    ^second:
      simulation.suspend.change %unused to ^body : !ref
    }
    // The process keeps a value of its own from one run to the next.
    // CHECK: @counts_runs: keep, no equal runs at time zero and later
    simulation.func private @counts_runs(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 29 : i64}> {
      %unused = simulation.context.storage %ctx[1] : !ref
      %out = simulation.context.storage %ctx[23] : !ref
      %one = arith.constant 1 : i8
      cf.br ^body(%one : i8)
    ^body(%count: i8):
      simulation.ref.store %count to %out : i8, !ref
      %next = arith.addi %count, %one : i8
      simulation.suspend.change %unused to ^body(%next : i8) : !ref
    }
    // CHECK: @union_input: keep, reads an object without fixed bits
    simulation.func private @union_input(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 30 : i64}> {
      %union = simulation.context.storage %ctx[24] : !simulation.ref<!union>
      %unused = simulation.context.storage %ctx[1] : !ref
      %out = simulation.context.storage %ctx[25] : !ref
      cf.br ^body
    ^body:
      %member = simulation.ref.subelement %union[[0]] : !simulation.ref<!union> -> !ref
      %value = simulation.ref.load %member : !ref -> i8
      simulation.ref.store %value to %out : i8, !ref
      simulation.suspend.any %union, %unused edges [0, 0] to ^body : !simulation.ref<!union>, !ref
    }
    // CHECK: @wide_part: 26[70+8]
    simulation.func private @wide_part(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 31 : i64}> {
      %wide = simulation.context.storage %ctx[26] : !simulation.ref<i100>
      %out = simulation.context.storage %ctx[27] : !ref
      %low = arith.constant 70 : i100
      cf.br ^body
    ^body:
      %all = simulation.ref.load %wide : !simulation.ref<i100> -> i100
      %shifted = arith.shrui %all, %low : i100
      %value = arith.trunci %shifted : i100 to i8
      simulation.ref.store %value to %out : i8, !ref
      simulation.suspend.change %wide to ^body : !simulation.ref<i100>
    }
    // CHECK: @time: keep, does more than assign signals
    simulation.func private @time(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 10 : i64}> {
      %unused = simulation.context.storage %ctx[1] : !ref
      %out = simulation.context.storage %ctx[10] : !ref
      cf.br ^body
    ^body:
      %now = simulation.time.now %ctx
      %value = arith.trunci %now : i64 to i8
      simulation.ref.store %value to %out : i8, !ref
      simulation.suspend.change %unused to ^body : !ref
    }
    // CHECK: @assign: 0[0+8]
    simulation.func private @assign(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 7 : i32, code_unit_id = 11 : i64}> {
      %a = simulation.context.storage %ctx[0] : !ref
      %unused = simulation.context.storage %ctx[1] : !ref
      %out = simulation.context.storage %ctx[11] : !ref
      cf.br ^body
    ^body:
      %value = simulation.ref.load %a : !ref -> i8
      simulation.ref.store %value to %out : i8, !ref
      simulation.suspend.any %a, %unused edges [0, 0] to ^body : !ref, !ref
    }
    // IEEE 1800-2023 9.4.2: each run makes 0 and then the value of a, which an
    // event control sees.
    // CHECK: @twice: keep, an intermediate value can be seen
    simulation.func private @twice(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 12 : i64}> {
      %a = simulation.context.storage %ctx[0] : !ref
      %unused = simulation.context.storage %ctx[1] : !ref
      %out = simulation.context.storage %ctx[18] : !simulation.ref<i1>
      %zero = arith.constant false
      cf.br ^body
    ^body:
      simulation.ref.store %zero to %out : i1, !simulation.ref<i1>
      %value = simulation.ref.load %a : !ref -> i8
      %bit = arith.trunci %value : i8 to i1
      simulation.ref.store %bit to %out : i1, !simulation.ref<i1>
      simulation.suspend.any %a, %unused edges [0, 0] to ^body : !ref, !ref
    }
    simulation.func private @edge(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 1 : i32, code_unit_id = 13 : i64}> {
      %out = simulation.context.storage %ctx[18] : !simulation.ref<i1>
      simulation.suspend.edge posedge %out to ^end : !simulation.ref<i1>
    ^end:
      simulation.return
    }
    // Only a combinational process sees the two values, and its result is the
    // same.
    // CHECK: @twice_quiet: 0[0+8]
    // SEEN: @plain: 0[0+8]
    // SEEN: @twice_quiet: keep, an intermediate value can be seen
    simulation.func private @twice_quiet(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 14 : i64}> {
      %a = simulation.context.storage %ctx[0] : !ref
      %unused = simulation.context.storage %ctx[1] : !ref
      %out = simulation.context.storage %ctx[12] : !ref
      %zero = arith.constant 0 : i8
      cf.br ^body
    ^body:
      simulation.ref.store %zero to %out : i8, !ref
      %value = simulation.ref.load %a : !ref -> i8
      simulation.ref.store %value to %out : i8, !ref
      simulation.suspend.any %a, %unused edges [0, 0] to ^body : !ref, !ref
    }
    // CHECK: @follower: 12[0+8]
    simulation.func private @follower(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 15 : i64}> {
      %a = simulation.context.storage %ctx[12] : !ref
      %out = simulation.context.storage %ctx[13] : !ref
      cf.br ^body
    ^body:
      %value = simulation.ref.load %a : !ref -> i8
      simulation.ref.store %value to %out : i8, !ref
      simulation.suspend.change %a to ^body : !ref
    }
    // The next process sees both values and makes two of its own, which a
    // wait sees.
    // CHECK: @twice_chain: keep, an intermediate value can be seen
    simulation.func private @twice_chain(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 16 : i64}> {
      %a = simulation.context.storage %ctx[0] : !ref
      %unused = simulation.context.storage %ctx[1] : !ref
      %out = simulation.context.storage %ctx[14] : !ref
      %zero = arith.constant 0 : i8
      cf.br ^body
    ^body:
      simulation.ref.store %zero to %out : i8, !ref
      %value = simulation.ref.load %a : !ref -> i8
      simulation.ref.store %value to %out : i8, !ref
      simulation.suspend.any %a, %unused edges [0, 0] to ^body : !ref, !ref
    }
    // CHECK: @twice_link: keep, an intermediate value can be seen
    simulation.func private @twice_link(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 17 : i64}> {
      %a = simulation.context.storage %ctx[14] : !ref
      %out = simulation.context.storage %ctx[15] : !ref
      %zero = arith.constant 0 : i8
      cf.br ^body
    ^body:
      simulation.ref.store %zero to %out : i8, !ref
      %value = simulation.ref.load %a : !ref -> i8
      simulation.ref.store %value to %out : i8, !ref
      simulation.suspend.change %a to ^body : !ref
    }
    simulation.func private @change(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 1 : i32, code_unit_id = 18 : i64}> {
      %out = simulation.context.storage %ctx[15] : !ref
      simulation.suspend.change %out to ^end : !ref
    ^end:
      simulation.return
    }
    // A NaN is not equal to itself.
    // CHECK: @real_target: keep, writes an object without fixed bits
    simulation.func private @real_target(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 19 : i64}> {
      %a = simulation.context.storage %ctx[0] : !ref
      %unused = simulation.context.storage %ctx[1] : !ref
      %out = simulation.context.storage %ctx[17] : !real
      cf.br ^body
    ^body:
      %value = simulation.ref.load %a : !ref -> i8
      %real = arith.uitofp %value : i8 to f64
      simulation.ref.store %real to %out : f64, !real
      simulation.suspend.any %a, %unused edges [0, 0] to ^body : !ref, !ref
    }
    // CHECK: @drive: 0[0+8]
    simulation.func private @drive(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 7 : i32, code_unit_id = 20 : i64}> {
      %a = simulation.context.storage %ctx[0] : !ref
      %unused = simulation.context.storage %ctx[1] : !ref
      %out = simulation.context.driver %ctx[0] : !driver
      cf.br ^body
    ^body:
      %value = simulation.ref.load %a : !ref -> i8
      %logic = simulation.logic.from_bits %value : i8 -> !simulation.logic<8>
      simulation.driver.drive %out = %logic : !driver, !simulation.logic<8>
      simulation.suspend.any %a, %unused edges [0, 0] to ^body : !ref, !ref
    }
    // A new drive restarts the delay (IEEE 1800-2023 10.3.3).
    // CHECK: @drive_delayed: keep, does more than assign signals
    simulation.func private @drive_delayed(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 7 : i32, code_unit_id = 21 : i64}> {
      %a = simulation.context.storage %ctx[0] : !ref
      %unused = simulation.context.storage %ctx[1] : !ref
      %out = simulation.context.driver %ctx[1] : !driver
      cf.br ^body
    ^body:
      %value = simulation.ref.load %a : !ref -> i8
      %logic = simulation.logic.from_bits %value : i8 -> !simulation.logic<8>
      simulation.driver.drive %out = %logic : !driver, !simulation.logic<8>
      simulation.suspend.any %a, %unused edges [0, 0] to ^body : !ref, !ref
    }
    // Nets 2 and 3 are one net (IEEE 1800-2023 23.3.3.7).
    // CHECK: @drive_connected: keep, reads what it writes
    simulation.func private @drive_connected(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 7 : i32, code_unit_id = 22 : i64}> {
      %a = simulation.context.net %ctx[3] : !net
      %unused = simulation.context.storage %ctx[1] : !ref
      %out = simulation.context.driver %ctx[2] : !driver
      cf.br ^body
    ^body:
      %value = simulation.net.read %a : !net -> !simulation.logic<8>
      simulation.driver.drive %out = %value : !driver, !simulation.logic<8>
      simulation.suspend.any %a, %unused edges [0, 0] to ^body : !net, !ref
    }
    // CHECK: @shared: keep, not started exactly once
    simulation.func private @shared(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %value: i8 {simulation.capture_kind = 1 : i32}) <{entry_kind = 4 : i32, code_unit_id = 23 : i64}> {
      %unused = simulation.context.storage %ctx[1] : !ref
      %out = simulation.context.storage %ctx[19] : !ref
      cf.br ^body
    ^body:
      simulation.ref.store %value to %out : i8, !ref
      simulation.suspend.change %unused to ^body : !ref
    }
    // CHECK: @awaited: keep, not started exactly once
    simulation.func private @awaited(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 24 : i64}> {
      %a = simulation.context.storage %ctx[0] : !ref
      %unused = simulation.context.storage %ctx[1] : !ref
      %out = simulation.context.storage %ctx[20] : !ref
      cf.br ^body
    ^body:
      %value = simulation.ref.load %a : !ref -> i8
      simulation.ref.store %value to %out : i8, !ref
      simulation.suspend.any %a, %unused edges [0, 0] to ^body : !ref, !ref
    }
  }
}

// -----

// IEEE 1800-2023 10.6.2: after a release the variable keeps its value until the
// next run, whatever causes it.
!ref = !simulation.ref<i8>
module {
  simulation.design @forced {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i8 design
    simulation.storage.decl 1 in 0 : i8 design
    simulation.storage.decl 2 in 0 : i8 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "forced_once"
    simulation.code_unit.decl 3 in 0 initial hierarchy "other"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %p0 = simulation.spawn @forced_once(%ctx) : !simulation.context -> !simulation.process
      %p1 = simulation.spawn @other(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    // CHECK: @forced_once: keep, a force or release in the design
    simulation.func private @forced_once(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
      %a = simulation.context.storage %ctx[0] : !ref
      %unused = simulation.context.storage %ctx[1] : !ref
      %out = simulation.context.storage %ctx[2] : !ref
      %zero = arith.constant 0 : i8
      cf.br ^body
    ^body:
      %value = simulation.ref.load %a : !ref -> i8
      simulation.ref.store %value to %out : i8, !ref
      simulation.suspend.any %a, %unused edges [0, 0] to ^body : !ref, !ref
    }
    simulation.func private @other(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 1 : i32, code_unit_id = 3 : i64}> {
      %out = simulation.context.storage %ctx[2] : !ref
      simulation.release_override %out assign false : !ref
      simulation.return
    }
  }
}

// -----

// IEEE 1800-2023 10.6.2: after a release the net has the value of its drivers.
!ref = !simulation.ref<i8>
module {
  simulation.design @forced_net {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i8 design
    simulation.storage.decl 1 in 0 : i8 design
    simulation.storage.decl 2 in 0 : i8 design
    simulation.net.decl 0 in 0 : !simulation.logic<1> design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "forced_net_once"
    simulation.code_unit.decl 3 in 0 initial hierarchy "other"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %p0 = simulation.spawn @forced_net_once(%ctx) : !simulation.context -> !simulation.process
      %p1 = simulation.spawn @other(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    // CHECK: @forced_net_once: keep, a force or release in the design
    simulation.func private @forced_net_once(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
      %a = simulation.context.storage %ctx[0] : !ref
      %unused = simulation.context.storage %ctx[1] : !ref
      %out = simulation.context.storage %ctx[2] : !ref
      %zero = arith.constant 0 : i8
      cf.br ^body
    ^body:
      %value = simulation.ref.load %a : !ref -> i8
      simulation.ref.store %value to %out : i8, !ref
      simulation.suspend.any %a, %unused edges [0, 0] to ^body : !ref, !ref
    }
    simulation.func private @other(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 1 : i32, code_unit_id = 3 : i64}> {
      %net = simulation.context.net %ctx[0] : !simulation.net<!simulation.logic<1>>
      simulation.release_override %net assign false : !simulation.net<!simulation.logic<1>>
      simulation.return
    }
  }
}

// -----

// A dump could show each value.
!ref = !simulation.ref<i8>
module {
  simulation.design @dumped {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i8 design
    simulation.storage.decl 1 in 0 : i8 design
    simulation.storage.decl 2 in 0 : i8 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "dumped_once"
    simulation.code_unit.decl 3 in 0 initial hierarchy "other"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %p0 = simulation.spawn @dumped_once(%ctx) : !simulation.context -> !simulation.process
      %p1 = simulation.spawn @other(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    // CHECK: @dumped_once: keep, an intermediate value can be seen
    simulation.func private @dumped_once(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
      %a = simulation.context.storage %ctx[0] : !ref
      %unused = simulation.context.storage %ctx[1] : !ref
      %out = simulation.context.storage %ctx[2] : !ref
      %zero = arith.constant 0 : i8
      cf.br ^body
    ^body:
      simulation.ref.store %zero to %out : i8, !ref
      %value = simulation.ref.load %a : !ref -> i8
      simulation.ref.store %value to %out : i8, !ref
      simulation.suspend.any %a, %unused edges [0, 0] to ^body : !ref, !ref
    }
    simulation.func private @other(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 1 : i32, code_unit_id = 3 : i64}> {
      %out = simulation.context.storage %ctx[2] : !ref
      simulation.dump.flush %ctx : (!simulation.context) -> ()
      simulation.return
    }
  }
}

// -----

// A context import can call an exported function, which can write the output
// (IEEE 1800-2023 35.5.3).
!ref = !simulation.ref<i8>
module {
  simulation.design @foreign {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i8 design
    simulation.storage.decl 1 in 0 : i8 design
    simulation.storage.decl 2 in 0 : i8 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "foreign_once"
    simulation.code_unit.decl 3 in 0 initial hierarchy "other"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %p0 = simulation.spawn @foreign_once(%ctx) : !simulation.context -> !simulation.process
      %p1 = simulation.spawn @other(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    // CHECK: @foreign_once: keep, foreign code may access the design
    simulation.func private @foreign_once(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
      %a = simulation.context.storage %ctx[0] : !ref
      %unused = simulation.context.storage %ctx[1] : !ref
      %out = simulation.context.storage %ctx[2] : !ref
      %zero = arith.constant 0 : i8
      cf.br ^body
    ^body:
      simulation.ref.store %zero to %out : i8, !ref
      %value = simulation.ref.load %a : !ref -> i8
      simulation.ref.store %value to %out : i8, !ref
      simulation.suspend.any %a, %unused edges [0, 0] to ^body : !ref, !ref
    }
    simulation.func private @other(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 1 : i32, code_unit_id = 3 : i64}> {
      %out = simulation.context.storage %ctx[2] : !ref
      %status = simulation.dpi.call "host" id 200 scope 0
          context %ctx : !simulation.context() <{
            abi_signature = [], is_context = true, is_pure = false,
            is_task = false, source_column = 1 : i32,
            source_file = "host.sv", source_line = 1 : i32
          }> : () -> !runtime.status
      simulation.return
    }
  }
}

// -----

// The expression of a wait gets a reference, with which it could write.
!ref = !simulation.ref<i8>
module {
  simulation.design @evaluated {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i8 design
    simulation.storage.decl 1 in 0 : i8 design
    simulation.storage.decl 2 in 0 : i8 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "evaluated_once"
    simulation.code_unit.decl 3 in 0 initial hierarchy "other"
    simulation.code_unit.decl 4 in 0 observer hierarchy "value"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %p0 = simulation.spawn @evaluated_once(%ctx) : !simulation.context -> !simulation.process
      %p1 = simulation.spawn @other(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    // CHECK: @evaluated_once: keep, another writer
    simulation.func private @evaluated_once(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
      %a = simulation.context.storage %ctx[0] : !ref
      %unused = simulation.context.storage %ctx[1] : !ref
      %out = simulation.context.storage %ctx[2] : !ref
      %zero = arith.constant 0 : i8
      cf.br ^body
    ^body:
      simulation.ref.store %zero to %out : i8, !ref
      %value = simulation.ref.load %a : !ref -> i8
      simulation.ref.store %value to %out : i8, !ref
      simulation.suspend.any %a, %unused edges [0, 0] to ^body : !ref, !ref
    }
    simulation.func private @other(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 1 : i32, code_unit_id = 3 : i64}> {
      %out = simulation.context.storage %ctx[2] : !ref
      %value = simulation.ref.load %out : !ref -> i8
      %bound = simulation.observer.bind @value values(%out, %out : !ref, !ref) captures 1 : !simulation.observer<i8>
      simulation.suspend.observe %bound, %value conditions 0 edges [0] indices [-1] to ^end : !simulation.observer<i8>, i8
    ^end:
      simulation.return
    }
    simulation.func private @value(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %out: !ref {simulation.capture_kind = 1 : i32}) -> i8 <{entry_kind = 14 : i32, code_unit_id = 4 : i64}> {
      %value = simulation.ref.load %out : !ref -> i8
      simulation.return %value : i8
    }
  }
}

// -----

// Several processes make the parts of one variable, each with intermediate
// values. What sees a part decides only for the process that makes it, and what
// sees the value of a waiting process decides for all that it follows.
!ref = !simulation.ref<i8>
!pair = !simulation.ref<i16>
module {
  simulation.design @parts {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i8 design
    simulation.storage.decl 1 in 0 : i8 design
    simulation.storage.decl 2 in 0 : i16 design
    simulation.storage.decl 3 in 0 : i8 design
    simulation.storage.decl 4 in 0 : i16 design
    simulation.storage.decl 5 in 0 : i8 design
    simulation.storage.decl 6 in 0 : i16 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "low"
    simulation.code_unit.decl 3 in 0 always_comb hierarchy "high"
    simulation.code_unit.decl 4 in 0 always_comb hierarchy "both"
    simulation.code_unit.decl 5 in 0 initial hierarchy "see_both"
    simulation.code_unit.decl 6 in 0 always_comb hierarchy "low_quiet"
    simulation.code_unit.decl 7 in 0 always_comb hierarchy "high_quiet"
    simulation.code_unit.decl 8 in 0 always_comb hierarchy "both_quiet"
    simulation.code_unit.decl 9 in 0 always_comb hierarchy "low_alone"
    simulation.code_unit.decl 10 in 0 always_comb hierarchy "high_seen"
    simulation.code_unit.decl 11 in 0 initial hierarchy "see_high"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %p0 = simulation.spawn @low(%ctx) : !simulation.context -> !simulation.process
      %p1 = simulation.spawn @high(%ctx) : !simulation.context -> !simulation.process
      %p2 = simulation.spawn @both(%ctx) : !simulation.context -> !simulation.process
      %p3 = simulation.spawn @see_both(%ctx) : !simulation.context -> !simulation.process
      %p4 = simulation.spawn @low_quiet(%ctx) : !simulation.context -> !simulation.process
      %p5 = simulation.spawn @high_quiet(%ctx) : !simulation.context -> !simulation.process
      %p6 = simulation.spawn @both_quiet(%ctx) : !simulation.context -> !simulation.process
      %p7 = simulation.spawn @low_alone(%ctx) : !simulation.context -> !simulation.process
      %p8 = simulation.spawn @high_seen(%ctx) : !simulation.context -> !simulation.process
      %p9 = simulation.spawn @see_high(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    // CHECK: @low: keep, an intermediate value can be seen
    simulation.func private @low(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
      %a = simulation.context.storage %ctx[0] : !ref
      %unused = simulation.context.storage %ctx[1] : !ref
      %pair = simulation.context.storage %ctx[2] : !pair
      %out = simulation.ref.extract %pair from 0 : !pair -> !ref
      %zero = arith.constant 0 : i8
      cf.br ^body
    ^body:
      simulation.ref.store %zero to %out : i8, !ref
      %value = simulation.ref.load %a : !ref -> i8
      simulation.ref.store %value to %out : i8, !ref
      simulation.suspend.any %a, %unused edges [0, 0] to ^body : !ref, !ref
    }
    // CHECK: @high: keep, an intermediate value can be seen
    simulation.func private @high(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 3 : i64}> {
      %a = simulation.context.storage %ctx[0] : !ref
      %unused = simulation.context.storage %ctx[1] : !ref
      %pair = simulation.context.storage %ctx[2] : !pair
      %out = simulation.ref.extract %pair from 8 : !pair -> !ref
      %zero = arith.constant 0 : i8
      cf.br ^body
    ^body:
      simulation.ref.store %zero to %out : i8, !ref
      %value = simulation.ref.load %a : !ref -> i8
      simulation.ref.store %value to %out : i8, !ref
      simulation.suspend.any %a, %unused edges [0, 0] to ^body : !ref, !ref
    }
    // CHECK: @both: keep, an intermediate value can be seen
    simulation.func private @both(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 4 : i64}> {
      %pair = simulation.context.storage %ctx[2] : !pair
      %out = simulation.context.storage %ctx[3] : !ref
      %zero = arith.constant 0 : i8
      cf.br ^body
    ^body:
      simulation.ref.store %zero to %out : i8, !ref
      %value = simulation.ref.load %pair : !pair -> i16
      %byte = arith.trunci %value : i16 to i8
      simulation.ref.store %byte to %out : i8, !ref
      simulation.suspend.change %pair to ^body : !pair
    }
    simulation.func private @see_both(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 1 : i32, code_unit_id = 5 : i64}> {
      %out = simulation.context.storage %ctx[3] : !ref
      simulation.suspend.change %out to ^end : !ref
    ^end:
      simulation.return
    }
    // CHECK: @low_quiet: 0[0+8]
    simulation.func private @low_quiet(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 6 : i64}> {
      %a = simulation.context.storage %ctx[0] : !ref
      %unused = simulation.context.storage %ctx[1] : !ref
      %pair = simulation.context.storage %ctx[4] : !pair
      %out = simulation.ref.extract %pair from 0 : !pair -> !ref
      %zero = arith.constant 0 : i8
      cf.br ^body
    ^body:
      simulation.ref.store %zero to %out : i8, !ref
      %value = simulation.ref.load %a : !ref -> i8
      simulation.ref.store %value to %out : i8, !ref
      simulation.suspend.any %a, %unused edges [0, 0] to ^body : !ref, !ref
    }
    // CHECK: @high_quiet: 0[0+8]
    simulation.func private @high_quiet(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 7 : i64}> {
      %a = simulation.context.storage %ctx[0] : !ref
      %unused = simulation.context.storage %ctx[1] : !ref
      %pair = simulation.context.storage %ctx[4] : !pair
      %out = simulation.ref.extract %pair from 8 : !pair -> !ref
      %zero = arith.constant 0 : i8
      cf.br ^body
    ^body:
      simulation.ref.store %zero to %out : i8, !ref
      %value = simulation.ref.load %a : !ref -> i8
      simulation.ref.store %value to %out : i8, !ref
      simulation.suspend.any %a, %unused edges [0, 0] to ^body : !ref, !ref
    }
    // CHECK: @both_quiet: 4[0+8]
    simulation.func private @both_quiet(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 8 : i64}> {
      %pair = simulation.context.storage %ctx[4] : !pair
      %out = simulation.context.storage %ctx[5] : !ref
      %zero = arith.constant 0 : i8
      cf.br ^body
    ^body:
      simulation.ref.store %zero to %out : i8, !ref
      %value = simulation.ref.load %pair : !pair -> i16
      %byte = arith.trunci %value : i16 to i8
      simulation.ref.store %byte to %out : i8, !ref
      simulation.suspend.change %pair to ^body : !pair
    }
    // CHECK: @low_alone: 0[0+8]
    simulation.func private @low_alone(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 9 : i64}> {
      %a = simulation.context.storage %ctx[0] : !ref
      %unused = simulation.context.storage %ctx[1] : !ref
      %pair = simulation.context.storage %ctx[6] : !pair
      %out = simulation.ref.extract %pair from 0 : !pair -> !ref
      %zero = arith.constant 0 : i8
      cf.br ^body
    ^body:
      simulation.ref.store %zero to %out : i8, !ref
      %value = simulation.ref.load %a : !ref -> i8
      simulation.ref.store %value to %out : i8, !ref
      simulation.suspend.any %a, %unused edges [0, 0] to ^body : !ref, !ref
    }
    // CHECK: @high_seen: keep, an intermediate value can be seen
    simulation.func private @high_seen(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 10 : i64}> {
      %a = simulation.context.storage %ctx[0] : !ref
      %unused = simulation.context.storage %ctx[1] : !ref
      %pair = simulation.context.storage %ctx[6] : !pair
      %out = simulation.ref.extract %pair from 8 : !pair -> !ref
      %zero = arith.constant 0 : i8
      cf.br ^body
    ^body:
      simulation.ref.store %zero to %out : i8, !ref
      %value = simulation.ref.load %a : !ref -> i8
      simulation.ref.store %value to %out : i8, !ref
      simulation.suspend.any %a, %unused edges [0, 0] to ^body : !ref, !ref
    }
    simulation.func private @see_high(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 1 : i32, code_unit_id = 11 : i64}> {
      %pair = simulation.context.storage %ctx[6] : !pair
      %out = simulation.ref.extract %pair from 8 : !pair -> !ref
      simulation.suspend.change %out to ^end : !ref
    ^end:
      simulation.return
    }
  }
}
