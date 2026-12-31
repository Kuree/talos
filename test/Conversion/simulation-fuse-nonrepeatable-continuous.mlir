// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-fuse-compute-fragments{body-fusion=true},talos-sim-materialize-compute-fusion))' | FileCheck %s --check-prefix=FUSE
// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-forward-copy-processes,talos-sim-coalesce-continuous-drivers))' | FileCheck %s --check-prefix=REWRITE

// Stateless union-wait continuous kernels must exclude members that query
// simulation time, read an unwaited variable, or read raw 4-state bits behind
// a ChangeToBits watch; copy forwarding and driver coalescing must retain
// assignments with unwatched reads.

// FUSE-LABEL: simulation.design @nonrepeatable_fusion
// FUSE-NOT: @__talos_region_kernel
// FUSE: simulation.func private @copy_net(
// FUSE: simulation.func private @time_reader(
// FUSE: simulation.func private @unwaited_reader(
// FUSE: simulation.func private @raw_on_to_bits(
// REWRITE-LABEL: simulation.design @unwaited_rewrite
// REWRITE-NOT: .coalesced
// REWRITE: simulation.func private @drive_w(
// REWRITE: simulation.func private @drive_y0(
// REWRITE: simulation.func private @drive_y1(

!c = !simulation.context
!l1 = !simulation.logic<1>
!l8 = !simulation.logic<8>
!l64 = !simulation.logic<64>
!p2 = !simulation.packed_array<1 : 0 x !l1>
!r1 = !simulation.ref<i1>
!rl1 = !simulation.ref<!l1>
!rl8 = !simulation.ref<!l8>
!n1 = !simulation.net<!l1>
!n8 = !simulation.net<!l8>
!d1 = !simulation.driver<!l1>
!d8 = !simulation.driver<!l8>
!d64 = !simulation.driver<!l64>
!dp2 = !simulation.driver<!p2>

simulation.design @nonrepeatable_fusion {
  simulation.scope.decl 0 hierarchy "t"
  simulation.code_unit.decl 1 in 0 continuous hierarchy "copy"
  simulation.code_unit.decl 2 in 0 continuous hierarchy "time"
  simulation.code_unit.decl 3 in 0 continuous hierarchy "unw"
  simulation.code_unit.decl 4 in 0 continuous hierarchy "raw"
  simulation.storage.decl 0 in 0 : !l8 design
  simulation.storage.decl 1 in 0 : i1 design
  simulation.storage.decl 2 in 0 : i1 design
  simulation.net.decl 0 in 0 : !l8 design
  simulation.net.decl 1 in 0 : !l64 design
  simulation.net.decl 2 in 0 : !l1 design
  simulation.net.decl 3 in 0 : !l8 design
  simulation.driver.decl 0 in 0 drives 0 : !l8 design
  simulation.driver.decl 1 in 0 drives 1 : !l64 design
  simulation.driver.decl 2 in 0 drives 2 : !l1 design
  simulation.driver.decl 3 in 0 drives 3 : !l8 design

  simulation.func @root(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32}> {
    %u = simulation.context.storage %c[0] : !rl8
    %b = simulation.context.storage %c[1] : !r1
    %g = simulation.context.storage %c[2] : !r1
    %n0 = simulation.context.net %c[0] : !n8
    %d0 = simulation.context.driver %c[0] : !d8
    %d1 = simulation.context.driver %c[1] : !d64
    %d2 = simulation.context.driver %c[2] : !d1
    %d3 = simulation.context.driver %c[3] : !d8
    %p0 = simulation.spawn @copy_net(%c, %u, %d0) : !c, !rl8, !d8 -> !simulation.process
    %p1 = simulation.spawn @time_reader(%c, %n0, %d1) : !c, !n8, !d64 -> !simulation.process
    %p2 = simulation.spawn @unwaited_reader(%c, %b, %g, %d2) : !c, !r1, !r1, !d1 -> !simulation.process
    %p3 = simulation.spawn @raw_on_to_bits(%c, %u, %d3) : !c, !rl8, !d8 -> !simulation.process
    simulation.return
  }
  simulation.func private @copy_net(%c: !c {simulation.capture_kind = 0 : i32}, %u: !rl8 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %d0: !d8 {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 0 : i64}) <{code_unit_id = 1 : i64, entry_kind = 7 : i32}> {
    cf.br ^b
  ^b:
    %v = simulation.ref.load %u : !rl8 -> !l8
    simulation.driver.drive %d0 = %v : !d8, !l8
    simulation.suspend.change %u to ^b : !rl8
  }
  simulation.func private @time_reader(%c: !c {simulation.capture_kind = 0 : i32}, %n0: !n8 {simulation.capture_kind = 4 : i32, simulation.descriptor_id = 0 : i64}, %d1: !d64 {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 1 : i64}) <{code_unit_id = 2 : i64, entry_kind = 7 : i32}> {
    cf.br ^b
  ^b:
    %raw = simulation.net.read %n0 : !n8 -> !l8
    %bits = simulation.logic.to_bits %raw : !l8 -> i8
    %ext = arith.extui %bits : i8 to i64
    %now = simulation.time.now %c
    %sum = arith.addi %now, %ext : i64
    %res = simulation.logic.from_bits %sum : i64 -> !l64
    simulation.driver.drive %d1 = %res : !d64, !l64
    simulation.suspend.any %n0 edges [4] to ^b : !n8
  }
  simulation.func private @unwaited_reader(%c: !c {simulation.capture_kind = 0 : i32}, %b: !r1 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %g: !r1 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}, %d2: !d1 {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 2 : i64}) <{code_unit_id = 3 : i64, entry_kind = 7 : i32}> {
    cf.br ^b
  ^b:
    %bv = simulation.ref.load %b : !r1 -> i1
    %gv = simulation.ref.load %g : !r1 -> i1
    %x = arith.xori %bv, %gv : i1
    %res = simulation.logic.from_bits %x : i1 -> !l1
    simulation.driver.drive %d2 = %res : !d1, !l1
    simulation.suspend.change %b to ^b : !r1
  }
  simulation.func private @raw_on_to_bits(%c: !c {simulation.capture_kind = 0 : i32}, %u: !rl8 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %d3: !d8 {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 3 : i64}) <{code_unit_id = 4 : i64, entry_kind = 7 : i32}> {
    cf.br ^b
  ^b:
    %raw = simulation.ref.load %u : !rl8 -> !l8
    simulation.driver.drive %d3 = %raw : !d8, !l8
    simulation.suspend.any %u edges [4] to ^b : !rl8
  }
}

simulation.design @unwaited_rewrite {
  simulation.scope.decl 0 hierarchy "t"
  simulation.code_unit.decl 10 in 0 root_initializer hierarchy "r"
  simulation.code_unit.decl 1 in 0 continuous hierarchy "dw"
  simulation.code_unit.decl 2 in 0 continuous hierarchy "dy0"
  simulation.code_unit.decl 3 in 0 continuous hierarchy "dy1"
  simulation.code_unit.decl 4 in 0 initial hierarchy "rd"
  simulation.storage.decl 0 in 0 : !l1 design
  simulation.storage.decl 1 in 0 : !l1 design
  simulation.storage.decl 2 in 0 : !l1 design
  simulation.storage.decl 3 in 0 : !l1 design
  simulation.net.decl 0 in 0 : !l1 design
  simulation.net.decl 1 in 0 : !p2 design
  simulation.driver.decl 0 in 0 drives 0 : !l1 design <{driven_low = 0 : i64, driven_width = 1 : i64}>
  simulation.driver.decl 1 in 0 drives 1 : !p2 design <{driven_low = 0 : i64, driven_width = 1 : i64}>
  simulation.driver.decl 2 in 0 drives 1 : !p2 design <{driven_low = 1 : i64, driven_width = 1 : i64}>

  simulation.func @root(%c: !c {simulation.capture_kind = 0 : i32}) <{code_unit_id = 10 : i64, entry_kind = 0 : i32}> {
    %a = simulation.context.storage %c[0] : !rl1
    %b = simulation.context.storage %c[1] : !rl1
    %g = simulation.context.storage %c[2] : !rl1
    %q = simulation.context.storage %c[3] : !rl1
    %w = simulation.context.net %c[0] : !n1
    %dw = simulation.context.driver %c[0] : !d1
    %dy0 = simulation.context.driver %c[1] : !dp2
    %dy1 = simulation.context.driver %c[2] : !dp2
    %p0 = simulation.spawn @drive_w(%c, %b, %g, %dw) : !c, !rl1, !rl1, !d1 -> !simulation.process
    %p1 = simulation.spawn @drive_y0(%c, %a, %dy0) : !c, !rl1, !dp2 -> !simulation.process
    %p2 = simulation.spawn @drive_y1(%c, %b, %g, %dy1) : !c, !rl1, !rl1, !dp2 -> !simulation.process
    %p3 = simulation.spawn @reader(%c, %w, %q, %g) : !c, !n1, !rl1, !rl1 -> !simulation.process
    simulation.return
  }
  simulation.func private @drive_w(%c: !c {simulation.capture_kind = 0 : i32}, %b: !rl1 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %g: !rl1 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}, %dw: !d1 {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 0 : i64}) <{code_unit_id = 1 : i64, entry_kind = 7 : i32}> {
    cf.br ^b
  ^b:
    %bv = simulation.ref.load %b : !rl1 -> !l1
    %gv = simulation.ref.load %g : !rl1 -> !l1
    %x = simulation.logic.binary xor %bv, %gv : !l1
    simulation.driver.drive %dw = %x : !d1, !l1
    simulation.suspend.change %b to ^b : !rl1
  }
  simulation.func private @drive_y0(%c: !c {simulation.capture_kind = 0 : i32}, %a: !rl1 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %dy0: !dp2 {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 1 : i64}) <{code_unit_id = 2 : i64, entry_kind = 7 : i32}> {
    cf.br ^b
  ^b:
    %av = simulation.ref.load %a : !rl1 -> !l1
    %lo = simulation.driver.extract %dy0 from 0 : !dp2 -> !d1
    simulation.driver.drive %lo = %av : !d1, !l1
    simulation.suspend.change %a to ^b : !rl1
  }
  simulation.func private @drive_y1(%c: !c {simulation.capture_kind = 0 : i32}, %b: !rl1 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %g: !rl1 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}, %dy1: !dp2 {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 2 : i64}) <{code_unit_id = 3 : i64, entry_kind = 7 : i32}> {
    cf.br ^b
  ^b:
    %bv = simulation.ref.load %b : !rl1 -> !l1
    %gv = simulation.ref.load %g : !rl1 -> !l1
    %x = simulation.logic.binary xor %bv, %gv : !l1
    %hi = simulation.driver.extract %dy1 from 1 : !dp2 -> !d1
    simulation.driver.drive %hi = %x : !d1, !l1
    simulation.suspend.change %b to ^b : !rl1
  }
  simulation.func private @reader(%c: !c {simulation.capture_kind = 0 : i32}, %w: !n1 {simulation.capture_kind = 4 : i32, simulation.descriptor_id = 0 : i64}, %q: !rl1 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}, %g: !rl1 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}) <{code_unit_id = 4 : i64, entry_kind = 1 : i32}> {
    %one = simulation.logic.constant true, false : !l1
    simulation.ref.store %one to %g : !l1, !rl1
    %v = simulation.net.read %w : !n1 -> !l1
    simulation.ref.store %v to %q : !l1, !rl1
    simulation.return
  }
}
