// RUN: talos-opt %s -talos-sim-private-argument-copies -split-input-file -verify-diagnostics -o /dev/null

// What a $strobe calls cannot write a variable (IEEE 1800-2023 4.4.2.9). The
// error is at the call and names the variable that the reference refers to.

!ctx = !simulation.context
module {
  simulation.design @by_reference {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i32 design hierarchy "top.v"
    simulation.code_unit.decl 1 in 0 function hierarchy "top.add"
    simulation.code_unit.decl 2 in 0 function hierarchy "top.get"
    simulation.code_unit.decl 3 in 0 initial hierarchy "top.strobe"
    simulation.func private @add(%ctx: !ctx {simulation.capture_kind = 0 : i32}, %v: !simulation.argument_ref<i32> {simulation.capture_kind = 1 : i32})
        <{code_unit_id = 1 : i64, entry_kind = 8 : i32}> {
      %one = arith.constant 1 : i32
      // expected-note @below {{it happens here}}
      simulation.argument_ref.store %one to %v : i32, !simulation.argument_ref<i32>
      simulation.return
    }
    simulation.func private @get(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 2 : i64, entry_kind = 8 : i32}> {
      %v = simulation.context.storage %ctx[0] : !simulation.ref<i32>
      %p = simulation.argument_ref.from_ref %v : !simulation.ref<i32> -> !simulation.argument_ref<i32>
      simulation.call @add(%ctx, %p) : (!ctx, !simulation.argument_ref<i32>) -> ()
      simulation.return
    }
    simulation.func @strobe(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 3 : i64, entry_kind = 1 : i32, home_region = 16 : i32}> {
      // expected-error @below {{this changes 'top.v', which is not allowed in the Postponed region}}
      simulation.call @get(%ctx) : (!ctx) -> ()
      simulation.return
    }
  }
}

// -----

// The empty container that a reference to an element needs changes no value.

!ctx = !simulation.context
!queue = !simulation.queue<i32, 0>
module {
  simulation.design @container {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !queue design hierarchy "top.q"
    simulation.code_unit.decl 1 in 0 function hierarchy "top.get"
    simulation.code_unit.decl 2 in 0 initial hierarchy "top.strobe"
    simulation.func private @get(%ctx: !ctx {simulation.capture_kind = 0 : i32}, %empty: !queue {simulation.capture_kind = 1 : i32})
        <{code_unit_id = 1 : i64, entry_kind = 8 : i32}> {
      %q = simulation.context.storage %ctx[0] : !simulation.ref<!queue>
      simulation.ref.store %empty to %q {simulation.makes_referenced_element} : !queue, !simulation.ref<!queue>
      simulation.return
    }
    simulation.func @strobe(%ctx: !ctx {simulation.capture_kind = 0 : i32}, %empty: !queue {simulation.capture_kind = 1 : i32})
        <{code_unit_id = 2 : i64, entry_kind = 1 : i32, home_region = 16 : i32}> {
      simulation.call @get(%ctx, %empty) : (!ctx, !queue) -> ()
      simulation.return
    }
  }
}

// -----

module {
  simulation.design @postponed_store {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i8 design hierarchy "top.value"
    simulation.code_unit.decl 1 in 0 task hierarchy "top.strobe"
    simulation.func @strobe(
        %ctx: !simulation.context
            {simulation.capture_kind = 0 : i32},
        %value: !simulation.ref<i8>
            {simulation.capture_kind = 3 : i32,
             simulation.descriptor_id = 0 : i64})
        <{
          entry_kind = 12 : i32, code_unit_id = 1 : i64,
          home_region = 16 : i32
        }> {
      %one = arith.constant 1 : i8
      // expected-error @+1 {{this changes 'top.value', which is not allowed in the Postponed region}}
      simulation.ref.store %one to %value : i8, !simulation.ref<i8>
      simulation.return
    }
  }
}

// -----

// A strobe covergroup samples in the Postponed region (19.3).

module {
  simulation.design @writing_evaluator {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 observer hierarchy "top.evaluate"
    simulation.func private @evaluate(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %clock: !simulation.ref<i1> {simulation.capture_kind = 2 : i32}) -> i1
        <{entry_kind = 14 : i32, code_unit_id = 1 : i64}> attributes {
          simulation.covergroup_event_sample_evaluator,
          simulation.covergroup_strobe_sample_evaluator
        } {
      %false = arith.constant false
      // expected-error @below {{this changes a variable or net, which is not allowed in the Postponed region}}
      simulation.ref.store %false to %clock : i1, !simulation.ref<i1>
      simulation.return %false : i1
    }
  }
}

// -----

// A method that changes an array, a mailbox or a semaphore in place writes the
// variable that holds it.

!ctx = !simulation.context
!queue = !simulation.queue<i32, 0>
!assoc = !simulation.assoc_array<i32, i32, true, false>
!box = !simulation.mailbox<i32>
module {
  simulation.design @objects {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !queue design hierarchy "top.list"
    simulation.storage.decl 1 in 0 : !assoc design hierarchy "top.map"
    simulation.storage.decl 2 in 0 : !box design hierarchy "top.box"
    simulation.storage.decl 3 in 0 : !simulation.semaphore design hierarchy "top.keys"
    simulation.code_unit.decl 1 in 0 initial hierarchy "top.delete"
    simulation.code_unit.decl 2 in 0 initial hierarchy "top.entry"
    simulation.code_unit.decl 3 in 0 initial hierarchy "top.put"
    simulation.code_unit.decl 4 in 0 initial hierarchy "top.get"
    simulation.code_unit.decl 5 in 0 function hierarchy "top.send"
    simulation.func @delete(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 1 : i64, entry_kind = 1 : i32, home_region = 16 : i32}> {
      %slot = simulation.context.storage %ctx[0] : !simulation.ref<!queue>
      %list = simulation.ref.load %slot : !simulation.ref<!queue> -> !queue
      // expected-error @below {{this changes 'top.list', which is not allowed in the Postponed region}}
      simulation.container.delete %list : (!queue) -> ()
      simulation.return
    }
    simulation.func @entry(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 2 : i64, entry_kind = 1 : i32, home_region = 16 : i32}> {
      %key = arith.constant 1 : i32
      %slot = simulation.context.storage %ctx[1] : !simulation.ref<!assoc>
      %map = simulation.ref.load %slot : !simulation.ref<!assoc> -> !assoc
      // expected-error @below {{this changes 'top.map', which is not allowed in the Postponed region}}
      simulation.assoc.delete %map, %key : (!assoc, i32) -> ()
      simulation.return
    }
    simulation.func private @send(%ctx: !ctx {simulation.capture_kind = 0 : i32}, %box: !box {simulation.capture_kind = 1 : i32})
        <{code_unit_id = 5 : i64, entry_kind = 8 : i32}> {
      %one = arith.constant 1 : i32
      %sent = simulation.mailbox.try_put %box, %one : (!box, i32) -> i1
      simulation.return
    }
    simulation.func @put(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 3 : i64, entry_kind = 1 : i32, home_region = 16 : i32}> {
      %slot = simulation.context.storage %ctx[2] : !simulation.ref<!box>
      %box = simulation.ref.load %slot : !simulation.ref<!box> -> !box
      // The function can also get a mailbox that the evaluation made, so the
      // runtime decides.
      simulation.call @send(%ctx, %box) : (!ctx, !box) -> ()
      simulation.return
    }
    simulation.func @get(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 4 : i64, entry_kind = 1 : i32, home_region = 16 : i32}> {
      %one = arith.constant 1 : i32
      %slot = simulation.context.storage %ctx[3] : !simulation.ref<!simulation.semaphore>
      %keys = simulation.ref.load %slot : !simulation.ref<!simulation.semaphore> -> !simulation.semaphore
      // expected-error @below {{this changes 'top.keys', which is not allowed in the Postponed region}}
      %got = simulation.semaphore.try_get %keys, %one : (!simulation.semaphore, i32) -> i1
      simulation.return
    }
  }
}

// -----

// The evaluation can change the objects that it makes itself.

!ctx = !simulation.context
!queue = !simulation.queue<i32, 0>
!keys = !simulation.semaphore
module {
  simulation.design @own_objects {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !queue design hierarchy "top.list"
    simulation.code_unit.decl 1 in 0 function hierarchy "top.take"
    simulation.code_unit.decl 2 in 0 initial hierarchy "top.strobe"
    simulation.func private @take(%ctx: !ctx {simulation.capture_kind = 0 : i32}, %keys: !keys {simulation.capture_kind = 1 : i32})
        <{code_unit_id = 1 : i64, entry_kind = 8 : i32}> {
      %one = arith.constant 1 : i32
      %got = simulation.semaphore.try_get %keys, %one : (!keys, i32) -> i1
      simulation.return
    }
    simulation.func @strobe(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 2 : i64, entry_kind = 1 : i32, home_region = 16 : i32}> {
      %one = arith.constant 1 : i32
      %slot = simulation.context.storage %ctx[0] : !simulation.ref<!queue>
      %list = simulation.ref.load %slot : !simulation.ref<!queue> -> !queue
      %copy = simulation.container.clone %list : (!queue) -> !queue
      %own = simulation.ref.alloc %copy : !queue -> !simulation.ref<!queue>
      %value = simulation.ref.load %own : !simulation.ref<!queue> -> !queue
      simulation.container.delete %value : (!queue) -> ()
      %keys = simulation.semaphore.create %one : (i32) -> !keys
      simulation.call @take(%ctx, %keys) : (!ctx, !keys) -> ()
      simulation.return
    }
  }
}

// -----

// Each write gets an error, but only one, however many calls lead to it.

!ctx = !simulation.context
module {
  simulation.design @several_writes {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i32 design hierarchy "top.x"
    simulation.storage.decl 1 in 0 : i32 design hierarchy "top.y"
    simulation.code_unit.decl 1 in 0 function hierarchy "top.set"
    simulation.code_unit.decl 2 in 0 initial hierarchy "top.strobe"
    simulation.func private @set(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 1 : i64, entry_kind = 8 : i32}> {
      %one = arith.constant 1 : i32
      %x = simulation.context.storage %ctx[0] : !simulation.ref<i32>
      %y = simulation.context.storage %ctx[1] : !simulation.ref<i32>
      // expected-note @below {{it happens here}}
      simulation.ref.store %one to %x : i32, !simulation.ref<i32>
      // expected-note @below {{it happens here}}
      simulation.ref.store %one to %y : i32, !simulation.ref<i32>
      simulation.return
    }
    simulation.func @strobe(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 2 : i64, entry_kind = 1 : i32, home_region = 16 : i32}> {
      // expected-error @below {{this changes 'top.x', which is not allowed in the Postponed region}}
      // expected-error @below {{this changes 'top.y', which is not allowed in the Postponed region}}
      simulation.call @set(%ctx) : (!ctx) -> ()
      simulation.call @set(%ctx) : (!ctx) -> ()
      simulation.return
    }
  }
}
