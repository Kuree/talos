// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph),test-talos-nba-conditions)' -o /dev/null 2>&1 | FileCheck %s

// IEEE 1800-2023 4.6(b), 9.4.2.3, 10.4.2, 16.12: a condition is tested when its
// event occurs or an operand changes. If it depends on the targets of two
// nonblocking assignments, it sees which update took place first. Here storage
// 0 and 1 and two elements of storage 3 are such targets, and storage 4 is a
// copy of storage 1.
// CHECK-LABEL: conditions targets order=1
// CHECK-NEXT: wait copy_of_target block 1
// CHECK-NEXT: wait event_and_condition block 1
// CHECK-NEXT: wait function_reads_both block 1
// CHECK-NEXT: wait two_elements block 1
// CHECK-NEXT: conditions no_targets order=0
// CHECK-NEXT: conditions unknown_target order=1
// CHECK-NEXT: wait event_and_condition block 1
// CHECK-NEXT: conditions variable_index order=1
// CHECK-NEXT: wait two_elements block 1
// CHECK-NEXT: conditions unknown_element order=1
// CHECK-NEXT: wait two_elements block 1
// CHECK-NEXT: conditions unknown_event order=1
// CHECK-NEXT: wait event_and_variable block 1
// CHECK-NEXT: conditions copy_of_unknown order=1
// CHECK-NEXT: wait event_and_copy block 1
// CHECK-NEXT: conditions unknown_copy order=1
// CHECK-NEXT: wait event_and_condition block 1

!ctx = !simulation.context
!bit = !simulation.ref<i1>
!vec = !simulation.ref<!simulation.packed_array<3 : 0 x i1>>
module {
  simulation.design @targets {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.storage.decl 2 in 0 : i1 design
    simulation.storage.decl 3 in 0 : !simulation.packed_array<3 : 0 x i1> design
    simulation.storage.decl 4 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 always hierarchy "writer"
    simulation.code_unit.decl 2 in 0 always hierarchy "event_and_condition"
    simulation.code_unit.decl 3 in 0 always hierarchy "other_condition"
    simulation.code_unit.decl 4 in 0 always hierarchy "two_elements"
    simulation.code_unit.decl 5 in 0 always hierarchy "same_element"
    simulation.code_unit.decl 6 in 0 continuous hierarchy "copy"
    simulation.code_unit.decl 7 in 0 always hierarchy "copy_of_target"
    simulation.code_unit.decl 8 in 0 function hierarchy "both"
    simulation.code_unit.decl 9 in 0 observer hierarchy "expression"
    simulation.code_unit.decl 10 in 0 always hierarchy "function_reads_both"
    simulation.code_unit.decl 11 in 0 always hierarchy "no_condition"
    simulation.code_unit.decl 12 in 0 always hierarchy "reads_when_it_runs"
    simulation.func @writer(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 1 : i64}> {
      %q = simulation.context.storage %ctx[0] : !bit
      %r = simulation.context.storage %ctx[1] : !bit
      %clk = simulation.context.storage %ctx[2] : !bit
      %vec = simulation.context.storage %ctx[3] : !vec
      %one = arith.constant true
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body : !bit
    ^body:
      simulation.nba.enqueue %one to %q : (i1, !bit) -> ()
      simulation.nba.enqueue %one to %r : (i1, !bit) -> ()
      %e0 = simulation.ref.extract %vec from 0 : !vec -> !bit
      %e1 = simulation.ref.extract %vec from 1 : !vec -> !bit
      simulation.nba.enqueue %one to %e0 : (i1, !bit) -> ()
      simulation.nba.enqueue %one to %e1 : (i1, !bit) -> ()
      cf.br ^wait
    }
    simulation.func @event_and_condition(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      %q = simulation.context.storage %ctx[0] : !bit
      %r = simulation.context.storage %ctx[1] : !bit
      cf.br ^wait
    ^wait:
      simulation.suspend.edge_iff posedge %q iff %r to ^wait : !bit, !bit
    }
    simulation.func @other_condition(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      %clk = simulation.context.storage %ctx[2] : !bit
      %r = simulation.context.storage %ctx[1] : !bit
      cf.br ^wait
    ^wait:
      simulation.suspend.edge_iff posedge %clk iff %r to ^wait : !bit, !bit
    }
    simulation.func @two_elements(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 4 : i64}> {
      %vec = simulation.context.storage %ctx[3] : !vec
      %e0 = simulation.ref.extract %vec from 0 : !vec -> !bit
      %e1 = simulation.ref.extract %vec from 1 : !vec -> !bit
      cf.br ^wait
    ^wait:
      simulation.suspend.edge_iff posedge %e0 iff %e1 to ^wait : !bit, !bit
    }
    simulation.func @same_element(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 5 : i64}> {
      %vec = simulation.context.storage %ctx[3] : !vec
      %e1 = simulation.ref.extract %vec from 1 : !vec -> !bit
      cf.br ^wait
    ^wait:
      simulation.suspend.edge_iff change %e1 iff %e1 to ^wait : !bit, !bit
    }
    simulation.func @copy(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 7 : i32, code_unit_id = 6 : i64}> {
      %r = simulation.context.storage %ctx[1] : !bit
      %copy = simulation.context.storage %ctx[4] : !bit
      cf.br ^body
    ^body:
      %value = simulation.ref.load %r : !bit -> i1
      simulation.ref.store %value to %copy : i1, !bit
      simulation.suspend.change %r to ^body : !bit
    }
    simulation.func @copy_of_target(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 7 : i64}> {
      %q = simulation.context.storage %ctx[0] : !bit
      %copy = simulation.context.storage %ctx[4] : !bit
      cf.br ^wait
    ^wait:
      simulation.suspend.edge_iff posedge %q iff %copy to ^wait : !bit, !bit
    }
    simulation.func private @both(%ctx: !ctx {simulation.capture_kind = 0 : i32}) -> i1 <{entry_kind = 8 : i32, code_unit_id = 8 : i64}> {
      %q = simulation.context.storage %ctx[0] : !bit
      %r = simulation.context.storage %ctx[1] : !bit
      %a = simulation.ref.load %q : !bit -> i1
      %b = simulation.ref.load %r : !bit -> i1
      %both = arith.andi %a, %b : i1
      simulation.return %both : i1
    }
    simulation.func private @expression(%ctx: !ctx {simulation.capture_kind = 0 : i32}, %clk: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}) -> i1 <{entry_kind = 14 : i32, code_unit_id = 9 : i64}> {
      %both = simulation.call @both(%ctx) : (!ctx) -> i1
      simulation.return %both : i1
    }
    simulation.func @function_reads_both(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 10 : i64}> {
      %clk = simulation.context.storage %ctx[2] : !bit
      %false = arith.constant false
      cf.br ^wait
    ^wait:
      %expression = simulation.observer.bind @expression values(%clk, %clk : !bit, !bit) captures 1 : !simulation.observer<i1>
      simulation.suspend.observe %expression, %false conditions 0 edges [0] indices [-1] to ^wait : !simulation.observer<i1>, i1
    }
    simulation.func @no_condition(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 11 : i64}> {
      %q = simulation.context.storage %ctx[0] : !bit
      %r = simulation.context.storage %ctx[1] : !bit
      cf.br ^wait
    ^wait:
      simulation.suspend.any %q, %r edges [1, 2] to ^wait : !bit, !bit
    }
    simulation.func @reads_when_it_runs(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 12 : i64}> {
      %q = simulation.context.storage %ctx[0] : !bit
      %r = simulation.context.storage %ctx[1] : !bit
      cf.br ^wait
    ^wait:
      %a = simulation.ref.load %q : !bit -> i1
      %b = simulation.ref.load %r : !bit -> i1
      simulation.suspend.edge posedge %q to ^wait : !bit
    }
  }

  simulation.design @no_targets {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 always hierarchy "event_and_condition"
    simulation.func @event_and_condition(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 1 : i64}> {
      %q = simulation.context.storage %ctx[0] : !bit
      %r = simulation.context.storage %ctx[1] : !bit
      cf.br ^wait
    ^wait:
      simulation.suspend.edge_iff posedge %q iff %r to ^wait : !bit, !bit
    }
  }

  // The assignment through the formal of the task can reach both variables.
  simulation.design @unknown_target {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 always hierarchy "event_and_condition"
    simulation.code_unit.decl 2 in 0 task hierarchy "assign"
    simulation.func @event_and_condition(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 1 : i64}> {
      %q = simulation.context.storage %ctx[0] : !bit
      %r = simulation.context.storage %ctx[1] : !bit
      cf.br ^wait
    ^wait:
      simulation.suspend.edge_iff posedge %q iff %r to ^wait : !bit, !bit
    }
    simulation.func private @assign(%ctx: !ctx {simulation.capture_kind = 0 : i32}, %x: !bit {simulation.capture_kind = 1 : i32}) <{entry_kind = 12 : i32, code_unit_id = 2 : i64}> {
      %one = arith.constant true
      simulation.nba.enqueue %one to %x : (i1, !bit) -> ()
      simulation.return
    }
  }

  // An assignment with a variable index may write either element, and surely not
  // both. One element alone is one target.
  simulation.design @variable_index {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !simulation.packed_array<3 : 0 x i1> design
    simulation.storage.decl 1 in 0 : i32 design
    simulation.code_unit.decl 1 in 0 always hierarchy "writer"
    simulation.code_unit.decl 2 in 0 always hierarchy "two_elements"
    simulation.code_unit.decl 3 in 0 always hierarchy "same_element"
    simulation.func @writer(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 1 : i64}> {
      %vec = simulation.context.storage %ctx[0] : !vec
      %index = simulation.context.storage %ctx[1] : !simulation.ref<i32>
      %one = arith.constant true
      cf.br ^wait
    ^wait:
      simulation.suspend.change %index to ^body : !simulation.ref<i32>
    ^body:
      %i = simulation.ref.load %index : !simulation.ref<i32> -> i32
      %element = simulation.ref.dyn_extract %vec from %i : (!vec, i32) -> !bit
      simulation.nba.enqueue %one to %element : (i1, !bit) -> ()
      cf.br ^wait
    }
    simulation.func @two_elements(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      %vec = simulation.context.storage %ctx[0] : !vec
      %e0 = simulation.ref.extract %vec from 0 : !vec -> !bit
      %e1 = simulation.ref.extract %vec from 1 : !vec -> !bit
      cf.br ^wait
    ^wait:
      simulation.suspend.edge_iff posedge %e0 iff %e1 to ^wait : !bit, !bit
    }
    simulation.func @same_element(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      %vec = simulation.context.storage %ctx[0] : !vec
      %e1 = simulation.ref.extract %vec from 1 : !vec -> !bit
      cf.br ^wait
    ^wait:
      simulation.suspend.edge_iff change %e1 iff %e1 to ^wait : !bit, !bit
    }
  }

  // The same through the formal of a task.
  simulation.design @unknown_element {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !simulation.packed_array<3 : 0 x i1> design
    simulation.code_unit.decl 1 in 0 task hierarchy "assign"
    simulation.code_unit.decl 2 in 0 always hierarchy "two_elements"
    simulation.code_unit.decl 3 in 0 always hierarchy "same_element"
    simulation.func private @assign(%ctx: !ctx {simulation.capture_kind = 0 : i32}, %x: !bit {simulation.capture_kind = 1 : i32}) <{entry_kind = 12 : i32, code_unit_id = 1 : i64}> {
      %one = arith.constant true
      simulation.nba.enqueue %one to %x : (i1, !bit) -> ()
      simulation.return
    }
    simulation.func @two_elements(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      %vec = simulation.context.storage %ctx[0] : !vec
      %e0 = simulation.ref.extract %vec from 0 : !vec -> !bit
      %e1 = simulation.ref.extract %vec from 1 : !vec -> !bit
      cf.br ^wait
    ^wait:
      simulation.suspend.edge_iff posedge %e0 iff %e1 to ^wait : !bit, !bit
    }
    simulation.func @same_element(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      %vec = simulation.context.storage %ctx[0] : !vec
      %e1 = simulation.ref.extract %vec from 1 : !vec -> !bit
      cf.br ^wait
    ^wait:
      simulation.suspend.edge_iff change %e1 iff %e1 to ^wait : !bit, !bit
    }
  }

  // IEEE 1800-2023 15.5.5: the trigger of a variable of type event may be one of
  // the event that the condition tests.
  simulation.design @unknown_event {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.storage.decl 2 in 0 : !simulation.event design
    simulation.code_unit.decl 1 in 0 always hierarchy "writer"
    simulation.code_unit.decl 2 in 0 observer hierarchy "expression"
    simulation.code_unit.decl 3 in 0 always hierarchy "event_and_variable"
    simulation.func @writer(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 1 : i64}> {
      %q = simulation.context.storage %ctx[0] : !bit
      %clk = simulation.context.storage %ctx[1] : !bit
      %alias = simulation.context.storage %ctx[2] : !simulation.ref<!simulation.event>
      %one = arith.constant true
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body : !bit
    ^body:
      %event = simulation.ref.load %alias : !simulation.ref<!simulation.event> -> !simulation.event
      simulation.event.trigger %event nonblocking = true
      simulation.nba.enqueue %one to %q : (i1, !bit) -> ()
      cf.br ^wait
    }
    simulation.func private @expression(%ctx: !ctx {simulation.capture_kind = 0 : i32}, %operand: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) -> i1 <{entry_kind = 14 : i32, code_unit_id = 2 : i64}> {
      %q = simulation.context.storage %ctx[0] : !bit
      %event = simulation.context.event %ctx[0] : !simulation.event
      %triggered = simulation.event.triggered %event
      %value = simulation.ref.load %q : !bit -> i1
      %both = arith.andi %triggered, %value : i1
      simulation.return %both : i1
    }
    simulation.func @event_and_variable(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      %q = simulation.context.storage %ctx[0] : !bit
      %false = arith.constant false
      cf.br ^wait
    ^wait:
      %expression = simulation.observer.bind @expression values(%q, %q : !bit, !bit) captures 1 : !simulation.observer<i1>
      simulation.suspend.observe %expression, %false conditions 0 edges [0] indices [-1] to ^wait : !simulation.observer<i1>, i1
    }
  }

  // A connection whose source is not known may copy the other target.
  simulation.design @copy_of_unknown {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.storage.decl 2 in 0 : i1 design
    simulation.storage.decl 3 in 0 : i1 design
    simulation.storage.decl 4 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 always hierarchy "writer"
    simulation.code_unit.decl 2 in 0 port_input hierarchy "connect"
    simulation.code_unit.decl 3 in 0 always hierarchy "event_and_copy"
    simulation.func @writer(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 1 : i64}> {
      %q = simulation.context.storage %ctx[0] : !bit
      %r = simulation.context.storage %ctx[1] : !bit
      %clk = simulation.context.storage %ctx[2] : !bit
      %one = arith.constant true
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body : !bit
    ^body:
      simulation.nba.enqueue %one to %q : (i1, !bit) -> ()
      simulation.nba.enqueue %one to %r : (i1, !bit) -> ()
      cf.br ^wait
    }
    simulation.func @connect(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 9 : i32, code_unit_id = 2 : i64}> {
      %q = simulation.context.storage %ctx[0] : !bit
      %r = simulation.context.storage %ctx[1] : !bit
      %c = simulation.context.storage %ctx[3] : !bit
      %d = simulation.context.storage %ctx[4] : !bit
      %first = arith.constant true
      cf.cond_br %first, ^body(%q, %c : !bit, !bit), ^body(%r, %c : !bit, !bit)
    ^body(%source: !bit, %destination: !bit):
      %value = simulation.ref.load %source : !bit -> i1
      simulation.ref.store %value to %destination : i1, !bit
      simulation.suspend.change %source to ^body(%source, %destination : !bit, !bit) : !bit
    }
    simulation.func @event_and_copy(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      %q = simulation.context.storage %ctx[0] : !bit
      %r = simulation.context.storage %ctx[3] : !bit
      cf.br ^wait
    ^wait:
      simulation.suspend.edge_iff posedge %q iff %r to ^wait : !bit, !bit
    }
  }

  // A connection to an unknown variable may make either one a copy.
  simulation.design @unknown_copy {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.storage.decl 2 in 0 : i1 design
    simulation.storage.decl 3 in 0 : i1 design
    simulation.storage.decl 4 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 always hierarchy "writer"
    simulation.code_unit.decl 2 in 0 port_input hierarchy "connect"
    simulation.code_unit.decl 3 in 0 always hierarchy "event_and_condition"
    simulation.func @writer(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 1 : i64}> {
      %q = simulation.context.storage %ctx[0] : !bit
      %r = simulation.context.storage %ctx[1] : !bit
      %clk = simulation.context.storage %ctx[2] : !bit
      %one = arith.constant true
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body : !bit
    ^body:
      simulation.nba.enqueue %one to %q : (i1, !bit) -> ()
      simulation.nba.enqueue %one to %r : (i1, !bit) -> ()
      cf.br ^wait
    }
    simulation.func @connect(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 9 : i32, code_unit_id = 2 : i64}> {
      %q = simulation.context.storage %ctx[0] : !bit
      %r = simulation.context.storage %ctx[1] : !bit
      %c = simulation.context.storage %ctx[3] : !bit
      %d = simulation.context.storage %ctx[4] : !bit
      %first = arith.constant true
      cf.cond_br %first, ^body(%r, %c : !bit, !bit), ^body(%r, %d : !bit, !bit)
    ^body(%source: !bit, %destination: !bit):
      %value = simulation.ref.load %source : !bit -> i1
      simulation.ref.store %value to %destination : i1, !bit
      simulation.suspend.change %source to ^body(%source, %destination : !bit, !bit) : !bit
    }
    simulation.func @event_and_condition(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      %q = simulation.context.storage %ctx[0] : !bit
      %r = simulation.context.storage %ctx[3] : !bit
      cf.br ^wait
    ^wait:
      simulation.suspend.edge_iff posedge %q iff %r to ^wait : !bit, !bit
    }
  }
}
