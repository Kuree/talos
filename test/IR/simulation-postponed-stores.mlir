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
    simulation.func private @get(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 1 : i64, entry_kind = 8 : i32}> {
      %size = arith.constant 0 : i64
      %q = simulation.context.storage %ctx[0] : !simulation.ref<!queue>
      %old = simulation.ref.load %q : !simulation.ref<!queue> -> !queue
      %missing = simulation.managed.is_null %old : (!queue) -> i1
      cf.cond_br %missing, ^make, ^done
    ^make:
      %empty = simulation.container.create %size <{
        alignment = 1 : i64, bit_width = 32 : i64, bound = -1 : i64,
        container_kind = #simulation.container_kind<queue>,
        element_flags = #simulation.element_flags<none>,
        element_kind = #simulation.element_kind<bits>,
        trace_kinds = array<i32>, trace_offsets = array<i64>,
        type_id = 1 : i64, value_size = 4 : i64}> : (i64) -> !queue
      %copy = simulation.container.clone %empty : (!queue) -> !queue
      simulation.ref.store %copy to %q {simulation.makes_referenced_element} : !queue, !simulation.ref<!queue>
      cf.br ^done
    ^done:
      simulation.return
    }
    simulation.func @strobe(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 2 : i64, entry_kind = 1 : i32, home_region = 16 : i32}> {
      simulation.call @get(%ctx) : (!ctx) -> ()
      simulation.return
    }
  }
}

// -----

// The attribute alone does not make a store harmless.

!ctx = !simulation.context
!queue = !simulation.queue<i32, 0>
module {
  simulation.design @marked_stores {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !queue design hierarchy "top.q"
    simulation.storage.decl 1 in 0 : i32 design hierarchy "top.v"
    simulation.code_unit.decl 1 in 0 initial hierarchy "top.strobe"
    simulation.func @strobe(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 1 : i64, entry_kind = 1 : i32, home_region = 16 : i32}> {
      %size = arith.constant 0 : i64
      %one = arith.constant 1 : i32
      %v = simulation.context.storage %ctx[1] : !simulation.ref<i32>
      // expected-error @below {{this changes 'top.v', which is not allowed in the Postponed region}}
      simulation.ref.store %one to %v {simulation.makes_referenced_element} : i32, !simulation.ref<i32>
      %q = simulation.context.storage %ctx[0] : !simulation.ref<!queue>
      %empty = simulation.container.create %size <{
        alignment = 1 : i64, bit_width = 32 : i64, bound = -1 : i64,
        container_kind = #simulation.container_kind<queue>,
        element_flags = #simulation.element_flags<none>,
        element_kind = #simulation.element_kind<bits>,
        trace_kinds = array<i32>, trace_offsets = array<i64>,
        type_id = 1 : i64, value_size = 4 : i64}> : (i64) -> !queue
      // expected-error @below {{this changes 'top.q', which is not allowed in the Postponed region}}
      simulation.ref.store %empty to %q {simulation.makes_referenced_element} : !queue, !simulation.ref<!queue>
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

// -----

// The evaluation can write the properties of the class objects that it makes,
// also in a constructor and through a list. A subroutine that gets both kinds
// of object is refused, and so is an object of the design in the list.

!ctx = !simulation.context
!a = !simulation.class_handle<@A>
!x = !simulation.managed_ref<i32, @A>
!next = !simulation.managed_ref<!a, @A>
module {
  simulation.design @own_class_objects {
    simulation.class.decl @A id 1 <{debug_name = "A", is_abstract = false, is_final = false, is_interface = false}>
    simulation.class.field @A_x of @A at 0 : i32 <{debug_name = "x", is_static = false, is_weak = false}>
    simulation.class.field @A_next of @A at 1 : !a <{debug_name = "next", is_static = false, is_weak = false}>
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !a design hierarchy "top.a"
    simulation.code_unit.decl 1 in 0 function hierarchy "top.A::new"
    simulation.code_unit.decl 2 in 0 function hierarchy "top.set"
    simulation.code_unit.decl 3 in 0 initial hierarchy "top.own"
    simulation.code_unit.decl 4 in 0 initial hierarchy "top.both"
    simulation.code_unit.decl 5 in 0 initial hierarchy "top.list"
    simulation.func private @new(%ctx: !ctx {simulation.capture_kind = 0 : i32}, %this: !a {simulation.capture_kind = 1 : i32})
        <{code_unit_id = 1 : i64, entry_kind = 8 : i32}> {
      %one = arith.constant 1 : i32
      %x = simulation.class.field_ref %this[@A_x] : !a -> !x
      simulation.managed.store %one to %x : i32, !x
      simulation.return
    }
    simulation.func @own(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 3 : i64, entry_kind = 1 : i32, home_region = 16 : i32}> {
      %two = arith.constant 2 : i32
      %first = simulation.class.alloc %ctx : !ctx -> !a
      %second = simulation.class.alloc %ctx : !ctx -> !a
      simulation.class.direct_call @new %first() : (!a) -> ()
      %next = simulation.class.field_ref %first[@A_next] : !a -> !next
      simulation.managed.store %second to %next : !a, !next
      %loaded = simulation.managed.load %next : !next -> !a
      %x = simulation.class.field_ref %loaded[@A_x] : !a -> !x
      simulation.managed.store %two to %x : i32, !x
      simulation.return
    }
    simulation.func private @set(%ctx: !ctx {simulation.capture_kind = 0 : i32}, %object: !a {simulation.capture_kind = 1 : i32})
        <{code_unit_id = 2 : i64, entry_kind = 8 : i32}> {
      %one = arith.constant 1 : i32
      %x = simulation.class.field_ref %object[@A_x] : !a -> !x
      // expected-note @below {{it happens here}}
      simulation.managed.store %one to %x : i32, !x
      simulation.return
    }
    simulation.func @both(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 4 : i64, entry_kind = 1 : i32, home_region = 16 : i32}> {
      %own = simulation.class.alloc %ctx : !ctx -> !a
      // expected-error @below {{this changes 'x', which is not allowed in the Postponed region}}
      simulation.call @set(%ctx, %own) : (!ctx, !a) -> ()
      %a = simulation.context.storage %ctx[0] : !simulation.ref<!a>
      %shared = simulation.ref.load %a : !simulation.ref<!a> -> !a
      simulation.call @set(%ctx, %shared) : (!ctx, !a) -> ()
      simulation.return
    }
    simulation.func @list(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 5 : i64, entry_kind = 1 : i32, home_region = 16 : i32}> {
      %one = arith.constant 1 : i32
      %a = simulation.context.storage %ctx[0] : !simulation.ref<!a>
      %shared = simulation.ref.load %a : !simulation.ref<!a> -> !a
      %own = simulation.class.alloc %ctx : !ctx -> !a
      %next = simulation.class.field_ref %own[@A_next] : !a -> !next
      simulation.managed.store %shared to %next : !a, !next
      %loaded = simulation.managed.load %next : !next -> !a
      %x = simulation.class.field_ref %loaded[@A_x] : !a -> !x
      // expected-error @below {{this changes 'x', which is not allowed in the Postponed region}}
      simulation.managed.store %one to %x : i32, !x
      simulation.return
    }
  }
}

// -----

// A virtual call on objects of a known class runs only the methods of that
// class. A variable that can hold an extended class runs also its methods
// (IEEE 1800-2023 8.20).

!ctx = !simulation.context
!a = !simulation.class_handle<@A>
!b = !simulation.class_handle<@B>
!list = !simulation.queue<!a, 0>
module {
  simulation.design @known_class {
    simulation.class.decl @A id 1 <{debug_name = "A", is_abstract = false, is_final = false, is_interface = false}>
    simulation.class.field @A_x of @A at 0 : i32 <{debug_name = "x", is_static = false, is_weak = false}>
    simulation.class.decl @B id 2 extends @A <{debug_name = "B", is_abstract = false, is_final = false, is_interface = false}>
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !a design hierarchy "top.only_a"
    simulation.storage.decl 1 in 0 : !a design hierarchy "top.a_or_b"
    simulation.storage.decl 2 in 0 : !list design hierarchy "top.list"
    simulation.code_unit.decl 1 in 0 function hierarchy "top.A::get"
    simulation.code_unit.decl 2 in 0 function hierarchy "top.B::get"
    simulation.code_unit.decl 3 in 0 initial hierarchy "top.init"
    simulation.code_unit.decl 4 in 0 initial hierarchy "top.known"
    simulation.code_unit.decl 5 in 0 initial hierarchy "top.unknown"
    simulation.code_unit.decl 6 in 0 initial hierarchy "top.element"
    simulation.func private @get_a(%ctx: !ctx {simulation.capture_kind = 0 : i32}, %this: !a {simulation.capture_kind = 1 : i32})
        <{code_unit_id = 1 : i64, entry_kind = 8 : i32}> {
      simulation.return
    }
    simulation.func private @get_b(%ctx: !ctx {simulation.capture_kind = 0 : i32}, %this: !b {simulation.capture_kind = 1 : i32})
        <{code_unit_id = 2 : i64, entry_kind = 8 : i32}> {
      %one = arith.constant 1 : i32
      %x = simulation.class.field_ref %this[@A_x] : !b -> !simulation.managed_ref<i32, @B>
      // expected-note @below {{it happens here}}
      simulation.managed.store %one to %x : i32, !simulation.managed_ref<i32, @B>
      simulation.return
    }
    simulation.class.method @A_get of @A slot 0 signature_id 7 implemented_by @get_a : (!ctx, !a) -> () <{debug_name = "get", is_final = false, is_pure = false, is_static = false, is_task = false, is_virtual = true}>
    simulation.class.method @B_get of @B slot 0 signature_id 7 implemented_by @get_b : (!ctx, !b) -> () <{debug_name = "get", is_final = false, is_pure = false, is_static = false, is_task = false, is_virtual = true}>
    simulation.func @init(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 3 : i64, entry_kind = 1 : i32, home_region = 2 : i32}> {
      %a = simulation.class.alloc %ctx : !ctx -> !a
      %b = simulation.class.alloc %ctx : !ctx -> !b
      %up = simulation.class.cast %b : !b to !a
      %only_a = simulation.context.storage %ctx[0] : !simulation.ref<!a>
      %a_or_b = simulation.context.storage %ctx[1] : !simulation.ref<!a>
      simulation.ref.store %a to %only_a : !a, !simulation.ref<!a>
      simulation.ref.store %a to %a_or_b : !a, !simulation.ref<!a>
      simulation.ref.store %up to %a_or_b : !a, !simulation.ref<!a>
      %slot = simulation.context.storage %ctx[2] : !simulation.ref<!list>
      %list = simulation.ref.load %slot : !simulation.ref<!list> -> !list
      simulation.queue.push_back %up into %list : !list, !a
      simulation.return
    }
    simulation.func @known(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 4 : i64, entry_kind = 1 : i32, home_region = 16 : i32}> {
      %variable = simulation.context.storage %ctx[0] : !simulation.ref<!a>
      %object = simulation.ref.load %variable : !simulation.ref<!a> -> !a
      simulation.class.virtual_call %object[@A_get] slot 0 signature_id 7() : (!a) -> ()
      simulation.return
    }
    simulation.func @unknown(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 5 : i64, entry_kind = 1 : i32, home_region = 16 : i32}> {
      %variable = simulation.context.storage %ctx[1] : !simulation.ref<!a>
      %object = simulation.ref.load %variable : !simulation.ref<!a> -> !a
      // expected-error @below {{this changes 'x', which is not allowed in the Postponed region}}
      simulation.class.virtual_call %object[@A_get] slot 0 signature_id 7() : (!a) -> ()
      simulation.return
    }
    simulation.func @element(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 6 : i64, entry_kind = 1 : i32, home_region = 16 : i32}> {
      %first = arith.constant 0 : i64
      %slot = simulation.context.storage %ctx[2] : !simulation.ref<!list>
      %list = simulation.ref.load %slot : !simulation.ref<!list> -> !list
      %object = simulation.container.read %list, %first : (!list, i64) -> !a
      // expected-error @below {{this changes 'x', which is not allowed in the Postponed region}}
      simulation.class.virtual_call %object[@A_get] slot 0 signature_id 7() : (!a) -> ()
      simulation.return
    }
  }
}

// -----

// Each variable that a call passes on gets an error, also if one call passes
// several.

!ctx = !simulation.context
!ref = !simulation.argument_ref<i32>
module {
  simulation.design @forwarded_arguments {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i32 design hierarchy "top.x"
    simulation.storage.decl 1 in 0 : i32 design hierarchy "top.y"
    simulation.code_unit.decl 1 in 0 function hierarchy "top.rotate"
    simulation.code_unit.decl 2 in 0 initial hierarchy "top.strobe"
    simulation.func private @rotate(%ctx: !ctx {simulation.capture_kind = 0 : i32}, %a: !ref {simulation.capture_kind = 1 : i32}, %b: !ref {simulation.capture_kind = 1 : i32}, %last: i1 {simulation.capture_kind = 1 : i32})
        <{code_unit_id = 1 : i64, entry_kind = 8 : i32}> {
      %true = arith.constant true
      cf.cond_br %last, ^write, ^again
    ^write:
      %one = arith.constant 1 : i32
      // expected-note @below {{it happens here}}
      simulation.argument_ref.store %one to %a : i32, !ref
      simulation.return
    ^again:
      simulation.call @rotate(%ctx, %b, %a, %true) : (!ctx, !ref, !ref, i1) -> ()
      simulation.return
    }
    simulation.func @strobe(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 2 : i64, entry_kind = 1 : i32, home_region = 16 : i32}> {
      %false = arith.constant false
      %x = simulation.context.storage %ctx[0] : !simulation.ref<i32>
      %y = simulation.context.storage %ctx[1] : !simulation.ref<i32>
      %a = simulation.argument_ref.from_ref %x : !simulation.ref<i32> -> !ref
      %b = simulation.argument_ref.from_ref %y : !simulation.ref<i32> -> !ref
      // expected-error @below {{this changes 'top.x', which is not allowed in the Postponed region}}
      // expected-error @below {{this changes 'top.y', which is not allowed in the Postponed region}}
      simulation.call @rotate(%ctx, %a, %b, %false) : (!ctx, !ref, !ref, i1) -> ()
      simulation.return
    }
  }
}

// -----

// The errors say what the source changes, not which field or variable the
// compiler keeps it in.

!ctx = !simulation.context
!a = !simulation.class_handle<@A>
!mode = !simulation.managed_ref<i64, @A>
!group = !simulation.covergroup_handle<@G>
module {
  simulation.design @names attributes {simulation.display_paths = {"top.f.x.$shadow.0" = "top.f.x"}} {
    simulation.class.decl @A id 1 <{debug_name = "A", is_abstract = false, is_final = false, is_interface = false}>
    simulation.class.field @A_rand of @A at 0 : i64 <{debug_name = "__talos_rand_mode", is_static = false, is_weak = false}>
    simulation.class.field @A_constraint of @A at 1 : i64 <{debug_name = "__talos_constraint_mode", is_static = false, is_weak = false}>
    simulation.class.field @A_state of @A at 2 : i64 <{debug_name = "__talos_rng_state", is_static = false, is_weak = false}>
    simulation.covergroup.decl @G schema 1 debug "G"
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !a design hierarchy "top.a"
    simulation.storage.decl 1 in 0 : i32 design hierarchy "top.G.type_option.$coverage$1$0"
    simulation.storage.decl 2 in 0 : i32 design hierarchy "top.G.cp.type_option.$coverage$1$5"
    simulation.storage.decl 3 in 0 : !group design hierarchy "top.g"
    simulation.storage.decl 4 in 0 : i32 static hierarchy "top.f.x.$shadow.0" debug "x" {simulation.subroutine_storage}
    simulation.code_unit.decl 1 in 0 initial hierarchy "top.strobe"
    simulation.func @strobe(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 1 : i64, entry_kind = 1 : i32, home_region = 16 : i32}> {
      %zero = arith.constant 0 : i64
      %one = arith.constant 1 : i32
      %a = simulation.context.storage %ctx[0] : !simulation.ref<!a>
      %object = simulation.ref.load %a : !simulation.ref<!a> -> !a
      %rand = simulation.class.field_ref %object[@A_rand] : !a -> !mode
      // expected-error @below {{this changes a rand_mode, which is not allowed in the Postponed region}}
      simulation.managed.store %zero to %rand : i64, !mode
      %constraint = simulation.class.field_ref %object[@A_constraint] : !a -> !mode
      // expected-error @below {{this changes a constraint_mode, which is not allowed in the Postponed region}}
      simulation.managed.store %zero to %constraint : i64, !mode
      %state = simulation.class.field_ref %object[@A_state] : !a -> !mode
      // expected-error @below {{this changes the state of a random number generator, which is not allowed in the Postponed region}}
      simulation.managed.store %zero to %state : i64, !mode
      %type = simulation.context.storage %ctx[1] : !simulation.ref<i32>
      // expected-error @below {{this changes 'top.G::type_option', which is not allowed in the Postponed region}}
      simulation.ref.store %one to %type : i32, !simulation.ref<i32>
      %item = simulation.context.storage %ctx[2] : !simulation.ref<i32>
      // expected-error @below {{this changes 'top.G::cp::type_option', which is not allowed in the Postponed region}}
      simulation.ref.store %one to %item : i32, !simulation.ref<i32>
      %g = simulation.context.storage %ctx[3] : !simulation.ref<!group>
      %handle = simulation.ref.load %g : !simulation.ref<!group> -> !group
      // expected-error @below {{this stops 'top.g', which is not allowed in the Postponed region}}
      simulation.covergroup.stop %ctx, %handle item 0 : !ctx, !group
      // expected-error @below {{this starts 'top.g', which is not allowed in the Postponed region}}
      simulation.covergroup.start %ctx, %handle item 0 : !ctx, !group
      %shadow = simulation.context.storage %ctx[4] : !simulation.ref<i32>
      // expected-error @below {{this changes 'top.f.x', which is not allowed in the Postponed region}}
      simulation.ref.store %one to %shadow : i32, !simulation.ref<i32>
      simulation.return
    }
  }
}
