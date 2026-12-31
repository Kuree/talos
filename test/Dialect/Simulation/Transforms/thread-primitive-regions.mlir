// RUN: talos-opt %s --allow-unregistered-dialect --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-thread-suspension)))' | FileCheck %s

// IEEE 1800-2023 4.9.1, 4.9.6. A primitive input expression can read a
// different part of the same variable inside a branch or through a call.
!ctx = !simulation.context
!word = !simulation.ref<i8>
!bit = !simulation.ref<i1>
!logic = !simulation.logic<1>
!bus = !simulation.net<!simulation.logic<129>>
!wire = !simulation.net<!logic>

module {
  simulation.design @regions {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i8 design
    simulation.storage.decl 1 in 0 : i8 design
    simulation.net.decl 0 in 0 : !simulation.logic<129> design
    simulation.code_unit.decl 1 in 0 continuous hierarchy "top.branch"
    simulation.code_unit.decl 2 in 0 continuous hierarchy "top.nets"
    simulation.code_unit.decl 3 in 0 continuous hierarchy "top.call"
    simulation.code_unit.decl 4 in 0 function hierarchy "top.read"
    simulation.code_unit.decl 5 in 0 continuous hierarchy "top.copy"
    simulation.code_unit.decl 6 in 0 continuous hierarchy "top.transfer"
    simulation.code_unit.decl 7 in 0 task hierarchy "top.task"
    simulation.code_unit.decl 8 in 0 continuous hierarchy "top.unknown"

    // The second handle exists only in the then region.
    // CHECK-LABEL: simulation.func @branch(
    // CHECK: simulation.suspend.change %arg1 to
    simulation.func @branch(
        %ctx: !ctx {simulation.capture_kind = 0 : i32},
        %v: !word {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 1 : i64}> attributes {schedule.primitive_name = "buf"} {
      cf.br ^evaluate
    ^evaluate:
      %a = simulation.ref.extract %v from 0 : !word -> !bit
      %cond = simulation.ref.load %a : !bit -> i1
      scf.if %cond {
        %b = simulation.ref.extract %v from 1 : !word -> !bit
        %data = simulation.ref.load %b : !bit -> i1
      }
      cf.br ^done
    ^done:
      simulation.suspend.change %v to ^evaluate : !word
    }

    // Both net handles reach the wait, even though the second read is nested.
    // CHECK-LABEL: simulation.func @nets(
    // CHECK: %[[A:.*]] = simulation.net.extract %arg1 from 0
    // CHECK: %[[B:.*]] = simulation.net.extract %arg1 from 128
    // CHECK: simulation.suspend.any %[[A]], %[[B]] edges [0, 0]
    simulation.func @nets(
        %ctx: !ctx {simulation.capture_kind = 0 : i32},
        %n: !bus {simulation.capture_kind = 4 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 2 : i64}> attributes {schedule.primitive_name = "nmos"} {
      cf.br ^evaluate
    ^evaluate:
      %a = simulation.net.extract %n from 0 : !bus -> !wire
      %b = simulation.net.extract %n from 128 : !bus -> !wire
      %d = simulation.net.read %a : !wire -> !logic
      %cond = simulation.logic.is_true %d : !logic
      scf.if %cond {
        %e = simulation.net.read %b : !wire -> !logic
      }
      simulation.suspend.any %n edges [0] to ^evaluate : !bus
    }

    // A call in a region can read any part of its argument.
    // CHECK-LABEL: simulation.func @call(
    // CHECK: simulation.suspend.any %arg1, %arg2 edges [0, 0]
    simulation.func @call(
        %ctx: !ctx {simulation.capture_kind = 0 : i32},
        %v: !word {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %w: !word {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 3 : i64}> attributes {schedule.primitive_name = "my_udp"} {
      cf.br ^evaluate
    ^evaluate:
      %a = simulation.ref.extract %v from 0 : !word -> !bit
      %cond = simulation.ref.load %a : !bit -> i1
      %b = simulation.ref.extract %w from 1 : !word -> !bit
      %data = simulation.ref.load %b : !bit -> i1
      scf.if %cond {
        %value = simulation.call @read(%ctx, %v) : (!ctx, !word) -> i8
      }
      simulation.suspend.any %v, %w edges [0, 0] to ^evaluate : !word, !word
    }
    simulation.func private @read(
        %ctx: !ctx {simulation.capture_kind = 0 : i32},
        %v: !word {simulation.capture_kind = 1 : i32})
        -> i8 <{entry_kind = 8 : i32, code_unit_id = 4 : i64}> {
      %data = simulation.ref.load %v : !word -> i8
      simulation.return %data : i8
    }

    // A copy reads the source without a ref.load.
    // CHECK-LABEL: simulation.func @copy(
    // CHECK: simulation.suspend.change %arg1 to
    simulation.func @copy(
        %ctx: !ctx {simulation.capture_kind = 0 : i32},
        %v: !word {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %w: !word {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 5 : i64}> attributes {schedule.primitive_name = "buf"} {
      cf.br ^evaluate
    ^evaluate:
      %a = simulation.ref.extract %v from 0 : !word -> !bit
      %d = simulation.ref.load %a : !bit -> i1
      simulation.ref.copy %v to %w : !word
      simulation.suspend.change %v to ^evaluate : !word
    }

    // A task call is the terminator of its block.
    // CHECK-LABEL: simulation.func @transfer(
    // CHECK: simulation.suspend.change %arg1 to
    simulation.func @transfer(
        %ctx: !ctx {simulation.capture_kind = 0 : i32},
        %v: !word {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 6 : i64}> attributes {schedule.primitive_name = "buf"} {
      cf.br ^evaluate
    ^evaluate:
      %a = simulation.ref.extract %v from 0 : !word -> !bit
      %d = simulation.ref.load %a : !bit -> i1
      simulation.task.call @task(%ctx, %v) arguments 2 to ^done : !ctx, !word
    ^done:
      simulation.suspend.change %v to ^evaluate : !word
    }
    simulation.func private @task(
        %ctx: !ctx {simulation.capture_kind = 0 : i32},
        %v: !word {simulation.capture_kind = 1 : i32})
        <{entry_kind = 12 : i32, code_unit_id = 7 : i64}> {
      %data = simulation.ref.load %v : !word -> i8
      simulation.return
    }

    // An operation without an effect interface can hide another read.
    // CHECK-LABEL: simulation.func @unknown(
    // CHECK: simulation.suspend.change %arg1 to
    simulation.func @unknown(
        %ctx: !ctx {simulation.capture_kind = 0 : i32},
        %v: !word {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 8 : i64}> attributes {schedule.primitive_name = "buf"} {
      cf.br ^evaluate
    ^evaluate:
      %a = simulation.ref.extract %v from 0 : !word -> !bit
      %d = simulation.ref.load %a : !bit -> i1
      "unknown.read"(%v) : (!word) -> ()
      simulation.suspend.change %v to ^evaluate : !word
    }
  }
}
