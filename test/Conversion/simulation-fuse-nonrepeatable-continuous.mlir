// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-fuse-compute-fragments{body-fusion=true},talos-sim-materialize-compute-fusion))' | FileCheck %s --check-prefix=FUSE
// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-forward-copy-processes,talos-sim-coalesce-continuous-drivers))' | FileCheck %s --check-prefix=REWRITE

// A stateless union-wait continuous kernel runs every member on any wake, so
// members that query simulation time, read an unwaited variable, or read raw
// four-state bits behind a ChangeToBits watch must not join it. Likewise,
// copy forwarding and driver coalescing must retain assignments with unwatched
// reads.
// FUSE-LABEL: simulation.design @nonrepeatable_fusion
// FUSE-NOT: @__talos_region_kernel
// FUSE: simulation.func private @copy_net(
// FUSE: simulation.func private @time_reader(
// FUSE: simulation.func private @unwaited_reader(
// FUSE: simulation.func private @raw_on_to_bits(
//
// REWRITE-LABEL: simulation.design @unwaited_rewrite
// REWRITE-NOT: .coalesced
// REWRITE: simulation.func private @drive_w(
// REWRITE: simulation.func private @drive_y0(
// REWRITE: simulation.func private @drive_y1(
module {
  simulation.design @nonrepeatable_fusion {
    simulation.scope.decl 0 hierarchy "top"
    simulation.code_unit.decl 1 in 0 continuous hierarchy "top.copy_net"
    simulation.code_unit.decl 2 in 0 continuous hierarchy "top.time_reader"
    simulation.code_unit.decl 3 in 0 continuous hierarchy "top.unwaited_reader"
    simulation.code_unit.decl 4 in 0 continuous hierarchy "top.raw_on_to_bits"
    simulation.storage.decl 0 in 0 : !simulation.logic<8> design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.storage.decl 2 in 0 : i1 design
    simulation.net.decl 0 in 0 : !simulation.logic<8> design
    simulation.net.decl 1 in 0 : !simulation.logic<64> design
    simulation.net.decl 2 in 0 : !simulation.logic<1> design
    simulation.net.decl 3 in 0 : !simulation.logic<8> design
    simulation.driver.decl 0 in 0 drives 0 : !simulation.logic<8> design
    simulation.driver.decl 1 in 0 drives 1 : !simulation.logic<64> design
    simulation.driver.decl 2 in 0 drives 2 : !simulation.logic<1> design
    simulation.driver.decl 3 in 0 drives 3 : !simulation.logic<8> design

    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32}> {
      %u = simulation.context.storage %ctx[0] : !simulation.ref<!simulation.logic<8>>
      %b = simulation.context.storage %ctx[1] : !simulation.ref<i1>
      %g = simulation.context.storage %ctx[2] : !simulation.ref<i1>
      %n0 = simulation.context.net %ctx[0] : !simulation.net<!simulation.logic<8>>
      %d0 = simulation.context.driver %ctx[0] : !simulation.driver<!simulation.logic<8>>
      %d1 = simulation.context.driver %ctx[1] : !simulation.driver<!simulation.logic<64>>
      %d2 = simulation.context.driver %ctx[2] : !simulation.driver<!simulation.logic<1>>
      %d3 = simulation.context.driver %ctx[3] : !simulation.driver<!simulation.logic<8>>
      %p0 = simulation.spawn @copy_net(%ctx, %u, %d0) : !simulation.context, !simulation.ref<!simulation.logic<8>>, !simulation.driver<!simulation.logic<8>> -> !simulation.process
      %p1 = simulation.spawn @time_reader(%ctx, %n0, %d1) : !simulation.context, !simulation.net<!simulation.logic<8>>, !simulation.driver<!simulation.logic<64>> -> !simulation.process
      %p2 = simulation.spawn @unwaited_reader(%ctx, %b, %g, %d2) : !simulation.context, !simulation.ref<i1>, !simulation.ref<i1>, !simulation.driver<!simulation.logic<1>> -> !simulation.process
      %p3 = simulation.spawn @raw_on_to_bits(%ctx, %u, %d3) : !simulation.context, !simulation.ref<!simulation.logic<8>>, !simulation.driver<!simulation.logic<8>> -> !simulation.process
      simulation.return
    }

    simulation.func private @copy_net(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %u: !simulation.ref<!simulation.logic<8>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %d0: !simulation.driver<!simulation.logic<8>> {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 1 : i64}> {
      cf.br ^body
    ^body:
      %v = simulation.ref.load %u : !simulation.ref<!simulation.logic<8>> -> !simulation.logic<8>
      simulation.driver.drive %d0 = %v : !simulation.driver<!simulation.logic<8>>, !simulation.logic<8>
      simulation.suspend.change %u to ^body : !simulation.ref<!simulation.logic<8>>
    }

    simulation.func private @time_reader(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %n0: !simulation.net<!simulation.logic<8>> {simulation.capture_kind = 4 : i32, simulation.descriptor_id = 0 : i64},
        %d1: !simulation.driver<!simulation.logic<64>> {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 1 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 2 : i64}> {
      cf.br ^body
    ^body:
      %raw = simulation.net.read %n0 : !simulation.net<!simulation.logic<8>> -> !simulation.logic<8>
      %bits = simulation.logic.to_bits %raw : !simulation.logic<8> -> i8
      %ext = arith.extui %bits : i8 to i64
      %now = simulation.time.now %ctx
      %sum = arith.addi %now, %ext : i64
      %res = simulation.logic.from_bits %sum : i64 -> !simulation.logic<64>
      simulation.driver.drive %d1 = %res : !simulation.driver<!simulation.logic<64>>, !simulation.logic<64>
      simulation.suspend.any %n0 edges [4] to ^body : !simulation.net<!simulation.logic<8>>
    }

    simulation.func private @unwaited_reader(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %b: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64},
        %g: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64},
        %d2: !simulation.driver<!simulation.logic<1>> {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 2 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 3 : i64}> {
      cf.br ^body
    ^body:
      %bv = simulation.ref.load %b : !simulation.ref<i1> -> i1
      %gv = simulation.ref.load %g : !simulation.ref<i1> -> i1
      %x = arith.xori %bv, %gv : i1
      %res = simulation.logic.from_bits %x : i1 -> !simulation.logic<1>
      simulation.driver.drive %d2 = %res : !simulation.driver<!simulation.logic<1>>, !simulation.logic<1>
      simulation.suspend.change %b to ^body : !simulation.ref<i1>
    }

    simulation.func private @raw_on_to_bits(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %u: !simulation.ref<!simulation.logic<8>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %d3: !simulation.driver<!simulation.logic<8>> {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 3 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 4 : i64}> {
      cf.br ^body
    ^body:
      %raw = simulation.ref.load %u : !simulation.ref<!simulation.logic<8>> -> !simulation.logic<8>
      simulation.driver.drive %d3 = %raw : !simulation.driver<!simulation.logic<8>>, !simulation.logic<8>
      simulation.suspend.any %u edges [4] to ^body : !simulation.ref<!simulation.logic<8>>
    }
  }

  simulation.design @unwaited_rewrite {
    simulation.scope.decl 0 hierarchy "top"
    simulation.code_unit.decl 10 in 0 root_initializer hierarchy "top.root"
    simulation.code_unit.decl 1 in 0 continuous hierarchy "top.drive_w"
    simulation.code_unit.decl 2 in 0 continuous hierarchy "top.drive_y0"
    simulation.code_unit.decl 3 in 0 continuous hierarchy "top.drive_y1"
    simulation.code_unit.decl 4 in 0 initial hierarchy "top.reader"
    simulation.storage.decl 0 in 0 : !simulation.logic<1> design
    simulation.storage.decl 1 in 0 : !simulation.logic<1> design
    simulation.storage.decl 2 in 0 : !simulation.logic<1> design
    simulation.storage.decl 3 in 0 : !simulation.logic<1> design
    simulation.net.decl 0 in 0 : !simulation.logic<1> design
    simulation.net.decl 1 in 0 : !simulation.packed_array<1 : 0 x !simulation.logic<1>> design
    simulation.driver.decl 0 in 0 drives 0 : !simulation.logic<1> design <{driven_low = 0 : i64, driven_width = 1 : i64}>
    simulation.driver.decl 1 in 0 drives 1 : !simulation.packed_array<1 : 0 x !simulation.logic<1>> design <{driven_low = 0 : i64, driven_width = 1 : i64}>
    simulation.driver.decl 2 in 0 drives 1 : !simulation.packed_array<1 : 0 x !simulation.logic<1>> design <{driven_low = 1 : i64, driven_width = 1 : i64}>

    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 10 : i64}> {
      %a = simulation.context.storage %ctx[0] : !simulation.ref<!simulation.logic<1>>
      %b = simulation.context.storage %ctx[1] : !simulation.ref<!simulation.logic<1>>
      %g = simulation.context.storage %ctx[2] : !simulation.ref<!simulation.logic<1>>
      %q = simulation.context.storage %ctx[3] : !simulation.ref<!simulation.logic<1>>
      %w = simulation.context.net %ctx[0] : !simulation.net<!simulation.logic<1>>
      %dw = simulation.context.driver %ctx[0] : !simulation.driver<!simulation.logic<1>>
      %dy0 = simulation.context.driver %ctx[1] : !simulation.driver<!simulation.packed_array<1 : 0 x !simulation.logic<1>>>
      %dy1 = simulation.context.driver %ctx[2] : !simulation.driver<!simulation.packed_array<1 : 0 x !simulation.logic<1>>>
      %p0 = simulation.spawn @drive_w(%ctx, %b, %g, %dw) : !simulation.context, !simulation.ref<!simulation.logic<1>>, !simulation.ref<!simulation.logic<1>>, !simulation.driver<!simulation.logic<1>> -> !simulation.process
      %p1 = simulation.spawn @drive_y0(%ctx, %a, %dy0) : !simulation.context, !simulation.ref<!simulation.logic<1>>, !simulation.driver<!simulation.packed_array<1 : 0 x !simulation.logic<1>>> -> !simulation.process
      %p2 = simulation.spawn @drive_y1(%ctx, %b, %g, %dy1) : !simulation.context, !simulation.ref<!simulation.logic<1>>, !simulation.ref<!simulation.logic<1>>, !simulation.driver<!simulation.packed_array<1 : 0 x !simulation.logic<1>>> -> !simulation.process
      %p3 = simulation.spawn @reader(%ctx, %w, %q, %g) : !simulation.context, !simulation.net<!simulation.logic<1>>, !simulation.ref<!simulation.logic<1>>, !simulation.ref<!simulation.logic<1>> -> !simulation.process
      simulation.return
    }

    simulation.func private @drive_w(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %b: !simulation.ref<!simulation.logic<1>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64},
        %g: !simulation.ref<!simulation.logic<1>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64},
        %dw: !simulation.driver<!simulation.logic<1>> {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 1 : i64}> {
      cf.br ^body
    ^body:
      %bv = simulation.ref.load %b : !simulation.ref<!simulation.logic<1>> -> !simulation.logic<1>
      %gv = simulation.ref.load %g : !simulation.ref<!simulation.logic<1>> -> !simulation.logic<1>
      %x = simulation.logic.binary xor %bv, %gv : !simulation.logic<1>
      simulation.driver.drive %dw = %x : !simulation.driver<!simulation.logic<1>>, !simulation.logic<1>
      simulation.suspend.change %b to ^body : !simulation.ref<!simulation.logic<1>>
    }

    simulation.func private @drive_y0(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %a: !simulation.ref<!simulation.logic<1>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %dy0: !simulation.driver<!simulation.packed_array<1 : 0 x !simulation.logic<1>>> {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 1 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 2 : i64}> {
      cf.br ^body
    ^body:
      %av = simulation.ref.load %a : !simulation.ref<!simulation.logic<1>> -> !simulation.logic<1>
      %lo = simulation.driver.extract %dy0 from 0 : !simulation.driver<!simulation.packed_array<1 : 0 x !simulation.logic<1>>> -> !simulation.driver<!simulation.logic<1>>
      simulation.driver.drive %lo = %av : !simulation.driver<!simulation.logic<1>>, !simulation.logic<1>
      simulation.suspend.change %a to ^body : !simulation.ref<!simulation.logic<1>>
    }

    simulation.func private @drive_y1(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %b: !simulation.ref<!simulation.logic<1>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64},
        %g: !simulation.ref<!simulation.logic<1>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64},
        %dy1: !simulation.driver<!simulation.packed_array<1 : 0 x !simulation.logic<1>>> {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 2 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 3 : i64}> {
      cf.br ^body
    ^body:
      %bv = simulation.ref.load %b : !simulation.ref<!simulation.logic<1>> -> !simulation.logic<1>
      %gv = simulation.ref.load %g : !simulation.ref<!simulation.logic<1>> -> !simulation.logic<1>
      %x = simulation.logic.binary xor %bv, %gv : !simulation.logic<1>
      %hi = simulation.driver.extract %dy1 from 1 : !simulation.driver<!simulation.packed_array<1 : 0 x !simulation.logic<1>>> -> !simulation.driver<!simulation.logic<1>>
      simulation.driver.drive %hi = %x : !simulation.driver<!simulation.logic<1>>, !simulation.logic<1>
      simulation.suspend.change %b to ^body : !simulation.ref<!simulation.logic<1>>
    }

    simulation.func private @reader(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %w: !simulation.net<!simulation.logic<1>> {simulation.capture_kind = 4 : i32, simulation.descriptor_id = 0 : i64},
        %q: !simulation.ref<!simulation.logic<1>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64},
        %g: !simulation.ref<!simulation.logic<1>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64})
        <{entry_kind = 1 : i32, code_unit_id = 4 : i64}> {
      %one = simulation.logic.constant true, false : !simulation.logic<1>
      simulation.ref.store %one to %g : !simulation.logic<1>, !simulation.ref<!simulation.logic<1>>
      %v = simulation.net.read %w : !simulation.net<!simulation.logic<1>> -> !simulation.logic<1>
      simulation.ref.store %v to %q : !simulation.logic<1>, !simulation.ref<!simulation.logic<1>>
      simulation.return
    }
  }
}
