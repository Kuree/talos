// RUN: %split-file %s %t
// RUN: talos-opt %t/effects.mlir --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph))' | FileCheck %s --check-prefix=EFFECTS
// RUN: talos-opt %t/repeating.mlir --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-fuse-clocked-kernels{defer=true},talos-sim-build-compute-graph,talos-sim-verify-compute-graph))' | FileCheck %s --check-prefix=REPEAT
// RUN: talos-opt %t/startup.mlir --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-fuse-clocked-kernels{defer=true},talos-sim-build-compute-graph,talos-sim-verify-compute-graph))' | FileCheck %s --check-prefix=STARTUP

// Procedural module-path stores and reference-argument stores to registered
// path outputs record deferred writes in the compute graph (IEEE 1800-2023
// 13.5.2, 30.4.3, 30.5). A repeating #0 observer woken by such a path keeps
// clocked NBAs queued (4.4.2.3, 4.4.2.4, 10.4.2), while a one-shot initial
// observer guards a multi-register deferred kernel until it returns (9.2.1).

//--- effects.mlir
!ctx = !simulation.context
!bit = !simulation.logic<1>
!ref = !simulation.ref<!bit>
!aref = !simulation.argument_ref<!bit>
!net = !simulation.net<!bit>
module {
  simulation.design @path_effects {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !bit design
    simulation.storage.decl 1 in 0 : !bit design
    simulation.storage.decl 2 in 0 : !bit design
    simulation.net.decl 0 in 0 : !bit design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "proc"
    simulation.code_unit.decl 3 in 0 always hierarchy "inertial"
    simulation.code_unit.decl 4 in 0 always hierarchy "ref_caller"
    simulation.code_unit.decl 5 in 0 function hierarchy "ref_callee"

    simulation.func @root(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %y0 = simulation.context.storage %ctx[0] : !ref
      %y2 = simulation.context.storage %ctx[2] : !ref
      %c = simulation.context.net %ctx[0] : !net
      simulation.timing_path.procedural.register %ctx, %y0 inputs(%c) site 1 <{
        condition_group = 0 : i32, condition_kind = 0 : i32,
        delays = array<i64: 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4>,
        edge_identifier = 1 : i32, edge_sensitive = true, full = false,
        input_lows = array<i64: 0>, input_lsbs = array<i64: 0>,
        input_widths = array<i64: 1>, output_low = 0 : i64,
        output_root_width = 1 : i64, output_width = 1 : i64,
        pulse_error = array<i64: 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4>,
        pulse_reject = array<i64: 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4>
      }> : !ref, !net
      simulation.timing_path.procedural.register %ctx, %y2 inputs(%c) site 2 <{
        condition_group = 0 : i32, condition_kind = 0 : i32,
        delays = array<i64: 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4>,
        edge_identifier = 1 : i32, edge_sensitive = true, full = false,
        input_lows = array<i64: 0>, input_lsbs = array<i64: 0>,
        input_widths = array<i64: 1>, output_low = 0 : i64,
        output_root_width = 1 : i64, output_width = 1 : i64,
        pulse_error = array<i64: 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4>,
        pulse_reject = array<i64: 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4>
      }> : !ref, !net
      %p0 = simulation.spawn @proc(%ctx, %y0, %c) : !ctx, !ref, !net -> !simulation.process
      %y1 = simulation.context.storage %ctx[1] : !ref
      %p1 = simulation.spawn @inertial(%ctx, %y1, %c) : !ctx, !ref, !net -> !simulation.process
      %p2 = simulation.spawn @ref_caller(%ctx, %y2, %c) : !ctx, !ref, !net -> !simulation.process
      simulation.return
    }

    // EFFECTS: simulation.func private @proc
    // EFFECTS-SAME: effect = write, resource = storage, target = descriptor, descriptor = 0, {{[^>]*}}deferred = true
    simulation.func private @proc(
        %ctx: !ctx {simulation.capture_kind = 0 : i32},
        %y: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %c: !net {simulation.capture_kind = 4 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %c to ^body : !net
    ^body:
      simulation.timing_path.mark_activation %ctx
      %one = simulation.logic.constant true, false : !bit
      simulation.ref.store_procedural_path %one to %y site 1 nonblocking = false : !ref, !bit
      cf.br ^wait
    }

    // EFFECTS: simulation.func private @inertial
    // EFFECTS-SAME: effect = write, resource = storage, target = descriptor, descriptor = 1, {{[^>]*}}deferred = true
    simulation.func private @inertial(
        %ctx: !ctx {simulation.capture_kind = 0 : i32},
        %y: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64},
        %c: !net {simulation.capture_kind = 4 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %c to ^body : !net
    ^body:
      %one = simulation.logic.constant true, false : !bit
      %m = arith.constant true
      %d = simulation.time.constant 4
      simulation.ref.store_inertial_path %one to %y write %m active %m
          masks[%m, %m, %m] after[%d, %d, %d] site 3 : 0 group 0 of 1
          nonblocking = false : !ref, !bit, i1
      cf.br ^wait
    }

    // EFFECTS: simulation.func private @ref_caller
    // EFFECTS-SAME: effect = write, resource = storage, target = descriptor, descriptor = 2, {{[^>]*}}deferred = true
    simulation.func private @ref_caller(
        %ctx: !ctx {simulation.capture_kind = 0 : i32},
        %y: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64},
        %c: !net {simulation.capture_kind = 4 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 4 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %c to ^body : !net
    ^body:
      simulation.timing_path.mark_activation %ctx
      %arg = simulation.argument_ref.from_ref %y : !ref -> !aref
      simulation.call @ref_callee(%ctx, %arg) : (!ctx, !aref) -> ()
      cf.br ^wait
    }

    simulation.func private @ref_callee(
        %ctx: !ctx {simulation.capture_kind = 0 : i32},
        %dst: !aref {simulation.capture_kind = 1 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 5 : i64}> {
      %one = simulation.logic.constant true, false : !bit
      simulation.argument_ref.store %one to %dst : !bit, !aref
      simulation.return
    }
  }
}

//--- repeating.mlir
!ctx = !simulation.context
!bit = !simulation.logic<1>
!bref = !simulation.ref<!bit>
!iref = !simulation.ref<i32>
!cref = !simulation.ref<i1>
module {
  simulation.design @repeating_observer {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.storage.decl 2 in 0 : !bit design
    simulation.storage.decl 3 in 0 : i32 design
    simulation.storage.decl 4 in 0 : i32 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "clock"
    simulation.code_unit.decl 3 in 0 always hierarchy "writer"
    simulation.code_unit.decl 4 in 0 always hierarchy "path_writer"
    simulation.code_unit.decl 5 in 0 always hierarchy "observer"
    simulation.code_unit.decl 6 in 0 initial hierarchy "stim"

    simulation.func @root(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !cref
      %c = simulation.context.storage %ctx[1] : !cref
      %y = simulation.context.storage %ctx[2] : !bref
      %n = simulation.context.storage %ctx[3] : !iref
      %old = simulation.context.storage %ctx[4] : !iref
      simulation.timing_path.procedural.register %ctx, %y inputs(%c) site 1 <{
        condition_group = 0 : i32, condition_kind = 0 : i32,
        delays = array<i64: 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4>,
        edge_identifier = 1 : i32, edge_sensitive = true, full = false,
        input_lows = array<i64: 0>, input_lsbs = array<i64: 0>,
        input_widths = array<i64: 1>, output_low = 0 : i64,
        output_root_width = 1 : i64, output_width = 1 : i64,
        pulse_error = array<i64: 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4>,
        pulse_reject = array<i64: 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4>
      }> : !bref, !cref
      %p0 = simulation.spawn @clock(%ctx, %clk) : !ctx, !cref -> !simulation.process
      %p1 = simulation.spawn @writer(%ctx, %clk, %n) : !ctx, !cref, !iref -> !simulation.process
      %p2 = simulation.spawn @path_writer(%ctx, %c, %y) : !ctx, !cref, !bref -> !simulation.process
      %p3 = simulation.spawn @observer(%ctx, %y, %n, %old) : !ctx, !bref, !iref, !iref -> !simulation.process
      %p4 = simulation.spawn @stim(%ctx, %c) : !ctx, !cref -> !simulation.process
      simulation.return
    }

    simulation.func private @clock(
        %ctx: !ctx {simulation.capture_kind = 0 : i32},
        %clk: !cref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^wait
    ^wait:
      %d = simulation.time.constant 7
      simulation.suspend.delay %d to ^toggle
    ^toggle:
      %v = simulation.ref.load %clk : !cref -> i1
      %t = arith.constant true
      %nv = arith.xori %v, %t : i1
      simulation.ref.store %nv to %clk : i1, !cref
      cf.br ^wait
    }

    // REPEAT-NOT: @__talos_clocked_
    // REPEAT-LABEL: simulation.func private @writer(
    // REPEAT-NOT: schedule.eval.nba_equivalent_store
    // REPEAT: simulation.nba.enqueue
    simulation.func private @writer(
        %ctx: !ctx {simulation.capture_kind = 0 : i32},
        %clk: !cref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %n: !iref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body : !cref
    ^body:
      %v = simulation.ref.load %n : !iref -> i32
      %one = arith.constant 1 : i32
      %nv = arith.addi %v, %one : i32
      simulation.nba.enqueue %nv to %n : (i32, !iref) -> ()
      cf.br ^wait
    }

    simulation.func private @path_writer(
        %ctx: !ctx {simulation.capture_kind = 0 : i32},
        %c: !cref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64},
        %y: !bref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 4 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %c to ^body : !cref
    ^body:
      simulation.timing_path.mark_activation %ctx
      %one = simulation.logic.constant true, false : !bit
      simulation.ref.store_procedural_path %one to %y site 1 nonblocking = false : !bref, !bit
      cf.br ^wait
    }

    simulation.func private @observer(
        %ctx: !ctx {simulation.capture_kind = 0 : i32},
        %y: !bref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64},
        %n: !iref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64},
        %old: !iref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 4 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 5 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %y to ^zero : !bref
    ^zero:
      %z = simulation.time.constant 0
      simulation.suspend.delay %z to ^read
    ^read:
      %v = simulation.ref.load %n : !iref -> i32
      simulation.ref.store %v to %old : i32, !iref
      cf.br ^wait
    }

    simulation.func private @stim(
        %ctx: !ctx {simulation.capture_kind = 0 : i32},
        %c: !cref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64})
        <{entry_kind = 1 : i32, code_unit_id = 6 : i64}> {
      %d = simulation.time.constant 3
      simulation.suspend.delay %d to ^drive
    ^drive:
      %t = arith.constant true
      simulation.ref.store %t to %c : i1, !cref
      simulation.return
    }
  }
}

//--- startup.mlir
!ctx = !simulation.context
!bit = !simulation.logic<1>
!bref = !simulation.ref<!bit>
!iref = !simulation.ref<i32>
!cref = !simulation.ref<i1>
module {
  simulation.design @startup_observer {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.storage.decl 2 in 0 : !bit design
    simulation.storage.decl 3 in 0 : i32 design
    simulation.storage.decl 4 in 0 : i32 design
    simulation.storage.decl 5 in 0 : i32 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "clock"
    simulation.code_unit.decl 3 in 0 always hierarchy "w0"
    simulation.code_unit.decl 4 in 0 always hierarchy "w1"
    simulation.code_unit.decl 5 in 0 always hierarchy "path_writer"
    simulation.code_unit.decl 6 in 0 initial hierarchy "observer"
    simulation.code_unit.decl 7 in 0 initial hierarchy "stim"

    simulation.func @root(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !cref
      %c = simulation.context.storage %ctx[1] : !cref
      %y = simulation.context.storage %ctx[2] : !bref
      %a0 = simulation.context.storage %ctx[3] : !iref
      %a1 = simulation.context.storage %ctx[4] : !iref
      %seen = simulation.context.storage %ctx[5] : !iref
      simulation.timing_path.procedural.register %ctx, %y inputs(%c) site 1 <{
        condition_group = 0 : i32, condition_kind = 0 : i32,
        delays = array<i64: 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2>,
        edge_identifier = 1 : i32, edge_sensitive = true, full = false,
        input_lows = array<i64: 0>, input_lsbs = array<i64: 0>,
        input_widths = array<i64: 1>, output_low = 0 : i64,
        output_root_width = 1 : i64, output_width = 1 : i64,
        pulse_error = array<i64: 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2>,
        pulse_reject = array<i64: 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2>
      }> : !bref, !cref
      %p0 = simulation.spawn @clock(%ctx, %clk) : !ctx, !cref -> !simulation.process
      %p1 = simulation.spawn @w0(%ctx, %clk, %a0) : !ctx, !cref, !iref -> !simulation.process
      %p2 = simulation.spawn @w1(%ctx, %clk, %a1) : !ctx, !cref, !iref -> !simulation.process
      %p3 = simulation.spawn @path_writer(%ctx, %c, %y) : !ctx, !cref, !bref -> !simulation.process
      %p4 = simulation.spawn @observer(%ctx, %y, %a0, %a1, %seen) : !ctx, !bref, !iref, !iref, !iref -> !simulation.process
      %p5 = simulation.spawn @stim(%ctx, %c) : !ctx, !cref -> !simulation.process
      simulation.return
    }

    simulation.func private @clock(
        %ctx: !ctx {simulation.capture_kind = 0 : i32},
        %clk: !cref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^wait
    ^wait:
      %d = simulation.time.constant 5
      simulation.suspend.delay %d to ^toggle
    ^toggle:
      %v = simulation.ref.load %clk : !cref -> i1
      %t = arith.constant true
      %nv = arith.xori %v, %t : i1
      simulation.ref.store %nv to %clk : i1, !cref
      cf.br ^wait
    }

    simulation.func private @w0(
        %ctx: !ctx {simulation.capture_kind = 0 : i32},
        %clk: !cref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %a0: !iref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body : !cref
    ^body:
      %v = simulation.ref.load %a0 : !iref -> i32
      %one = arith.constant 1 : i32
      %nv = arith.addi %v, %one : i32
      simulation.nba.enqueue %nv to %a0 : (i32, !iref) -> ()
      cf.br ^wait
    }

    simulation.func private @w1(
        %ctx: !ctx {simulation.capture_kind = 0 : i32},
        %clk: !cref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %a1: !iref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 4 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 4 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body : !cref
    ^body:
      %v = simulation.ref.load %a1 : !iref -> i32
      %two = arith.constant 2 : i32
      %nv = arith.addi %v, %two : i32
      simulation.nba.enqueue %nv to %a1 : (i32, !iref) -> ()
      cf.br ^wait
    }

    simulation.func private @path_writer(
        %ctx: !ctx {simulation.capture_kind = 0 : i32},
        %c: !cref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64},
        %y: !bref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 5 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %c to ^body : !cref
    ^body:
      simulation.timing_path.mark_activation %ctx
      %one = simulation.logic.constant true, false : !bit
      simulation.ref.store_procedural_path %one to %y site 1 nonblocking = false : !bref, !bit
      cf.br ^wait
    }

    // STARTUP-LABEL: simulation.func private @observer(
    // STARTUP: %[[CNTREF:.*]] = simulation.context.storage %arg0[[[CNTID:[0-9]+]]] : !simulation.ref<i32>
    // STARTUP-NEXT: %[[CUR:.*]] = simulation.ref.load %[[CNTREF]]
    // STARTUP-NEXT: %[[ONE:.*]] = arith.constant 1 : i32
    // STARTUP-NEXT: %[[INC:.*]] = arith.addi %[[CUR]], %[[ONE]]
    // STARTUP-NEXT: simulation.ref.store %[[INC]] to %[[CNTREF]]
    // STARTUP-NEXT: simulation.return
    simulation.func private @observer(
        %ctx: !ctx {simulation.capture_kind = 0 : i32},
        %y: !bref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64},
        %a0: !iref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64},
        %a1: !iref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 4 : i64},
        %seen: !iref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 5 : i64})
        <{entry_kind = 1 : i32, code_unit_id = 6 : i64}> {
      simulation.suspend.edge posedge %y to ^zero : !bref
    ^zero:
      %z = simulation.time.constant 0
      simulation.suspend.delay %z to ^read
    ^read:
      %v0 = simulation.ref.load %a0 : !iref -> i32
      %v1 = simulation.ref.load %a1 : !iref -> i32
      %sum = arith.addi %v0, %v1 : i32
      simulation.ref.store %sum to %seen : i32, !iref
      simulation.return
    }

    simulation.func private @stim(
        %ctx: !ctx {simulation.capture_kind = 0 : i32},
        %c: !cref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64})
        <{entry_kind = 1 : i32, code_unit_id = 7 : i64}> {
      %d = simulation.time.constant 1
      simulation.suspend.delay %d to ^drive
    ^drive:
      %t = arith.constant true
      simulation.ref.store %t to %c : i1, !cref
      simulation.return
    }

    // STARTUP-LABEL: simulation.func private @__talos_clocked_0_
    // STARTUP: simulation.suspend.edge posedge {{.*}}resume_region = 3 : i32
    // STARTUP: %[[G:.*]] = simulation.context.storage %arg0[[[CNTID]]]
    // STARTUP-NEXT: %[[R:.*]] = simulation.ref.load %[[G]]
    // STARTUP-NEXT: %[[C1:.*]] = arith.constant 1 : i32
    // STARTUP-NEXT: %[[OPEN:.*]] = arith.cmpi eq, %[[R]], %[[C1]]
    // STARTUP: cf.cond_br %[[OPEN]]
    // STARTUP: simulation.nba.enqueue {{.*}}schedule.pre_arming_nba
    // STARTUP: simulation.ref.store {{.*}}schedule.eval.nba_equivalent_store
    // STARTUP: cf.cond_br %[[OPEN]]
    // STARTUP: simulation.nba.enqueue {{.*}}schedule.pre_arming_nba
    // STARTUP: simulation.ref.store {{.*}}schedule.eval.nba_equivalent_store
  }
}
