// RUN: talos-opt %s --split-input-file --pass-pipeline='builtin.module(simulation.design(talos-sim-copy-ref-arguments))' | FileCheck %s

// IEEE 1800-2023 13.4, 9.3.2, 13.3.1: while a function runs, only it can read
// or write a private automatic passed to its ref formal, so a clone takes the
// value and returns the final one (13.5.2). Both calls share the clone, the
// original keeps its reference formal, and every return copies the value out.

// CHECK-LABEL: simulation.design @copy
// CHECK-LABEL: simulation.func private @bump(
// CHECK-SAME: %{{[^:]+}}: !simulation.argument_ref<i8>
// CHECK-LABEL: simulation.func private @bump.__talos_copy_in_out_0(
// CHECK-SAME: %[[IN:[^:]+]]: i8 {simulation.capture_kind = 1 : i32}, %{{[^:]+}}: i1 {simulation.capture_kind = 1 : i32}) -> i8 <{code_unit_id = 3 : i64
// CHECK-NEXT: %[[CELL:.+]] = simulation.ref.alloc %[[IN]] : i8 -> !simulation.ref<i8>
// CHECK: %[[OLD:.+]] = simulation.ref.load %[[CELL]]
// CHECK: simulation.ref.store %{{.+}} to %[[CELL]]
// CHECK: %[[EARLY:.+]] = simulation.ref.load %[[CELL]]
// CHECK-NEXT: simulation.return %[[EARLY]] : i8
// CHECK: %[[LATE:.+]] = simulation.ref.load %[[CELL]]
// CHECK-NEXT: simulation.return %[[LATE]] : i8
// CHECK-LABEL: simulation.func @process(
// CHECK: %[[LOCAL:.+]] = simulation.ref.alloc
// CHECK-NOT: argument_ref
// CHECK: %[[FIRST:.+]] = simulation.ref.load %[[LOCAL]]
// CHECK-NEXT: %[[OUT:.+]] = simulation.call @bump.__talos_copy_in_out_0(%{{[^,]+}}, %[[FIRST]], %{{[^)]+}}) : (!simulation.context, i8, i1) -> i8
// CHECK-NEXT: simulation.ref.store %[[OUT]] to %[[LOCAL]]
// CHECK: simulation.call @bump.__talos_copy_in_out_0(
// CHECK-NOT: argument_ref
// CHECK: simulation.code_unit.decl 3 in 0 function hierarchy "bump.__talos_copy_in_out_0" debug "function taking ref arguments by value" <{internal}>
simulation.design @copy {
  simulation.scope.decl 0
  simulation.code_unit.decl 1 in 0 function hierarchy "copy.bump"
  simulation.code_unit.decl 2 in 0 initial hierarchy "copy.process"
  simulation.func private @bump(
      %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
      %count: !simulation.argument_ref<i8> {simulation.capture_kind = 1 : i32},
      %stop: i1 {simulation.capture_kind = 1 : i32})
      <{code_unit_id = 1 : i64, entry_kind = 8 : i32}> {
    %one = arith.constant 1 : i8
    %0 = simulation.argument_ref.load %count : !simulation.argument_ref<i8> -> i8
    %1 = arith.addi %0, %one : i8
    simulation.argument_ref.store %1 to %count : i8, !simulation.argument_ref<i8>
    cf.cond_br %stop, ^early, ^late
  ^early:
    simulation.return
  ^late:
    simulation.return
  }
  simulation.func @process(
      %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
      %base: i8 {simulation.capture_kind = 1 : i32},
      %stop: i1 {simulation.capture_kind = 1 : i32})
      <{code_unit_id = 2 : i64, entry_kind = 1 : i32}> {
    %count = simulation.ref.alloc %base : i8 -> !simulation.ref<i8>
    %0 = simulation.argument_ref.from_ref %count : !simulation.ref<i8> -> !simulation.argument_ref<i8>
    simulation.call @bump(%ctx, %0, %stop) : (!simulation.context, !simulation.argument_ref<i8>, i1) -> ()
    %1 = simulation.argument_ref.from_ref %count : !simulation.ref<i8> -> !simulation.argument_ref<i8>
    simulation.call @bump(%ctx, %1, %stop) : (!simulation.context, !simulation.argument_ref<i8>, i1) -> ()
    %2 = simulation.ref.load %count : !simulation.ref<i8> -> i8
    simulation.return
  }
}

// -----

// A formal the function only reads is not copied back.

// CHECK-LABEL: simulation.design @read_only
// CHECK-LABEL: simulation.func private @peek.__talos_copy_in_out_0(
// CHECK-SAME: %{{[^:]+}}: i8 {simulation.capture_kind = 1 : i32}) -> i8
// CHECK-LABEL: simulation.func @process(
// CHECK: %[[VALUE:.+]] = simulation.ref.load
// CHECK-NEXT: %{{.+}} = simulation.call @peek.__talos_copy_in_out_0(%{{[^,]+}}, %[[VALUE]]) : (!simulation.context, i8) -> i8
// CHECK-NEXT: simulation.return
simulation.design @read_only {
  simulation.scope.decl 0
  simulation.code_unit.decl 1 in 0 function hierarchy "read_only.peek"
  simulation.code_unit.decl 2 in 0 initial hierarchy "read_only.process"
  simulation.func private @peek(
      %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
      %limit: !simulation.argument_ref<i8> {simulation.capture_kind = 1 : i32}) -> i8
      <{code_unit_id = 1 : i64, entry_kind = 8 : i32}> {
    %0 = simulation.argument_ref.load %limit : !simulation.argument_ref<i8> -> i8
    simulation.return %0 : i8
  }
  simulation.func @process(
      %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
      %base: i8 {simulation.capture_kind = 1 : i32})
      <{code_unit_id = 2 : i64, entry_kind = 1 : i32}> {
    %limit = simulation.ref.alloc %base : i8 -> !simulation.ref<i8>
    %0 = simulation.argument_ref.from_ref %limit : !simulation.ref<i8> -> !simulation.argument_ref<i8>
    %1 = simulation.call @peek(%ctx, %0) : (!simulation.context, !simulation.argument_ref<i8>) -> i8
    simulation.return
  }
}

// -----

// Two formals naming one variable see each other's writes.

// CHECK-LABEL: simulation.design @aliased
// CHECK-NOT: __talos_copy_in_out
// CHECK: simulation.call @both(%{{[^,]+}}, %[[REF:[^,]+]], %[[REF]])
simulation.design @aliased {
  simulation.scope.decl 0
  simulation.code_unit.decl 1 in 0 function hierarchy "aliased.both"
  simulation.code_unit.decl 2 in 0 initial hierarchy "aliased.process"
  simulation.func private @both(
      %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
      %x: !simulation.argument_ref<i8> {simulation.capture_kind = 1 : i32},
      %y: !simulation.argument_ref<i8> {simulation.capture_kind = 1 : i32})
      <{code_unit_id = 1 : i64, entry_kind = 8 : i32}> {
    %one = arith.constant 1 : i8
    %0 = simulation.argument_ref.load %x : !simulation.argument_ref<i8> -> i8
    simulation.argument_ref.store %one to %y : i8, !simulation.argument_ref<i8>
    simulation.argument_ref.store %0 to %x : i8, !simulation.argument_ref<i8>
    simulation.return
  }
  simulation.func @process(
      %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
      %base: i8 {simulation.capture_kind = 1 : i32})
      <{code_unit_id = 2 : i64, entry_kind = 1 : i32}> {
    %shared = simulation.ref.alloc %base : i8 -> !simulation.ref<i8>
    %0 = simulation.argument_ref.from_ref %shared : !simulation.ref<i8> -> !simulation.argument_ref<i8>
    simulation.call @both(%ctx, %0, %0) : (!simulation.context, !simulation.argument_ref<i8>, !simulation.argument_ref<i8>) -> ()
    simulation.return
  }
}

// -----

// A forked child may write the variable while the function runs.

// CHECK-LABEL: simulation.design @spawned
// CHECK-NOT: __talos_copy_in_out
// CHECK: simulation.call @bump(%{{[^,]+}}, %{{[^)]+}}) : (!simulation.context, !simulation.argument_ref<i8>) -> ()
simulation.design @spawned {
  simulation.scope.decl 0
  simulation.code_unit.decl 1 in 0 function hierarchy "spawned.bump"
  simulation.code_unit.decl 2 in 0 initial hierarchy "spawned.process"
  simulation.code_unit.decl 3 in 0 fork hierarchy "spawned.child"
  simulation.func private @bump(
      %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
      %count: !simulation.argument_ref<i8> {simulation.capture_kind = 1 : i32})
      <{code_unit_id = 1 : i64, entry_kind = 8 : i32}> {
    %0 = simulation.argument_ref.load %count : !simulation.argument_ref<i8> -> i8
    simulation.argument_ref.store %0 to %count : i8, !simulation.argument_ref<i8>
    simulation.return
  }
  simulation.func private @child(
      %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
      %count: !simulation.ref<i8> {simulation.capture_kind = 1 : i32})
      <{code_unit_id = 3 : i64, entry_kind = 13 : i32}> {
    simulation.return
  }
  simulation.func @process(
      %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
      %base: i8 {simulation.capture_kind = 1 : i32})
      <{code_unit_id = 2 : i64, entry_kind = 1 : i32}> {
    %count = simulation.ref.alloc %base : i8 -> !simulation.ref<i8>
    %child = simulation.spawn @child(%ctx, %count) : !simulation.context, !simulation.ref<i8> -> !simulation.process
    %0 = simulation.argument_ref.from_ref %count : !simulation.ref<i8> -> !simulation.argument_ref<i8>
    simulation.call @bump(%ctx, %0) : (!simulation.context, !simulation.argument_ref<i8>) -> ()
    simulation.return
  }
}

// -----

// The function passes its formal on instead of loading and storing it whole.

// CHECK-LABEL: simulation.design @forwarded
// CHECK-NOT: __talos_copy_in_out
// CHECK: simulation.call @outer(%{{[^,]+}}, %{{[^)]+}}) : (!simulation.context, !simulation.argument_ref<i8>) -> ()
simulation.design @forwarded {
  simulation.scope.decl 0
  simulation.code_unit.decl 1 in 0 function hierarchy "forwarded.outer"
  simulation.code_unit.decl 2 in 0 initial hierarchy "forwarded.process"
  simulation.code_unit.decl 3 in 0 function hierarchy "forwarded.inner"
  simulation.func private @inner(
      %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
      %count: !simulation.argument_ref<i8> {simulation.capture_kind = 1 : i32})
      <{code_unit_id = 3 : i64, entry_kind = 8 : i32}> {
    simulation.return
  }
  simulation.func private @outer(
      %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
      %count: !simulation.argument_ref<i8> {simulation.capture_kind = 1 : i32})
      <{code_unit_id = 1 : i64, entry_kind = 8 : i32}> {
    simulation.call @inner(%ctx, %count) : (!simulation.context, !simulation.argument_ref<i8>) -> ()
    simulation.return
  }
  simulation.func @process(
      %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
      %base: i8 {simulation.capture_kind = 1 : i32})
      <{code_unit_id = 2 : i64, entry_kind = 1 : i32}> {
    %count = simulation.ref.alloc %base : i8 -> !simulation.ref<i8>
    %0 = simulation.argument_ref.from_ref %count : !simulation.ref<i8> -> !simulation.argument_ref<i8>
    simulation.call @outer(%ctx, %0) : (!simulation.context, !simulation.argument_ref<i8>) -> ()
    simulation.return
  }
}

// -----

// A formal viewing an equivalent packed type (IEEE 1800-2023 6.22.2 c) keeps
// the reference.

// CHECK-LABEL: simulation.design @equivalent
// CHECK-NOT: __talos_copy_in_out
// CHECK: simulation.call @bump(%{{[^,]+}}, %{{[^)]+}}) : (!simulation.context, !simulation.argument_ref<!simulation.packed_array<7 : 0 x i1>>) -> ()
simulation.design @equivalent {
  simulation.scope.decl 0
  simulation.code_unit.decl 1 in 0 function hierarchy "equivalent.bump"
  simulation.code_unit.decl 2 in 0 initial hierarchy "equivalent.process"
  simulation.func private @bump(
      %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
      %count: !simulation.argument_ref<!simulation.packed_array<7 : 0 x i1>> {simulation.capture_kind = 1 : i32})
      <{code_unit_id = 1 : i64, entry_kind = 8 : i32}> {
    %0 = simulation.argument_ref.load %count : !simulation.argument_ref<!simulation.packed_array<7 : 0 x i1>> -> !simulation.packed_array<7 : 0 x i1>
    simulation.argument_ref.store %0 to %count : !simulation.packed_array<7 : 0 x i1>, !simulation.argument_ref<!simulation.packed_array<7 : 0 x i1>>
    simulation.return
  }
  simulation.func @process(
      %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
      %base: i8 {simulation.capture_kind = 1 : i32})
      <{code_unit_id = 2 : i64, entry_kind = 1 : i32}> {
    %count = simulation.ref.alloc %base : i8 -> !simulation.ref<i8>
    %0 = simulation.argument_ref.from_ref %count : !simulation.ref<i8> -> !simulation.argument_ref<!simulation.packed_array<7 : 0 x i1>>
    simulation.call @bump(%ctx, %0) : (!simulation.context, !simulation.argument_ref<!simulation.packed_array<7 : 0 x i1>>) -> ()
    simulation.return
  }
}

// -----

// A function returning a value copies both formals back after its result, in
// formal order. A call that copies only the second formal (the first passes
// a design variable) gets a clone of its own.

// CHECK-LABEL: simulation.design @two_formals
// Each clone follows its callee, so the later one comes first.
// CHECK-LABEL: simulation.func private @swap.__talos_copy_in_out_1(
// CHECK-SAME: %{{[^:]+}}: !simulation.argument_ref<i8> {simulation.capture_kind = 1 : i32}, %{{[^:]+}}: i8 {simulation.capture_kind = 1 : i32}) -> (i1, i8)
// CHECK-LABEL: simulation.func private @swap.__talos_copy_in_out_0(
// CHECK-SAME: %[[IN_A:[^:]+]]: i8 {simulation.capture_kind = 1 : i32}, %[[IN_B:[^:]+]]: i8 {simulation.capture_kind = 1 : i32}) -> (i1, i8, i8)
// CHECK-NEXT: %[[FIRST:.+]] = simulation.ref.alloc %[[IN_A]]
// CHECK-NEXT: %[[SECOND:.+]] = simulation.ref.alloc %[[IN_B]]
// CHECK: arith.cmpi
// CHECK-NEXT: %[[OUT_A:.+]] = simulation.ref.load %[[FIRST]]
// CHECK-NEXT: %[[OUT_B:.+]] = simulation.ref.load %[[SECOND]]
// CHECK-NEXT: simulation.return %{{[^,]+}}, %[[OUT_A]], %[[OUT_B]] : i1, i8, i8
// CHECK-LABEL: simulation.func @process(
// CHECK-SAME: %[[X:[^:]+]]: i8 {simulation.capture_kind = 1 : i32}, %[[Y:[^:]+]]: i8 {simulation.capture_kind = 1 : i32})
// CHECK-NEXT: %[[A:.+]] = simulation.ref.alloc %[[X]] : i8 -> !simulation.ref<i8>
// CHECK-NEXT: %[[B:.+]] = simulation.ref.alloc %[[Y]] : i8 -> !simulation.ref<i8>
// CHECK-NEXT: %[[LA:.+]] = simulation.ref.load %[[A]]
// CHECK-NEXT: %[[LB:.+]] = simulation.ref.load %[[B]]
// CHECK-NEXT: %[[RESULTS:.+]]:3 = simulation.call @swap.__talos_copy_in_out_0(%{{[^,]+}}, %[[LA]], %[[LB]]) : (!simulation.context, i8, i8) -> (i1, i8, i8)
// CHECK-NEXT: simulation.ref.store %[[RESULTS]]#1 to %[[A]]
// CHECK-NEXT: simulation.ref.store %[[RESULTS]]#2 to %[[B]]
// CHECK: %[[AGAIN:.+]] = simulation.ref.load %[[B]]
// CHECK-NEXT: %[[ONE:.+]]:2 = simulation.call @swap.__talos_copy_in_out_1(%{{[^,]+}}, %{{[^,]+}}, %[[AGAIN]]) : (!simulation.context, !simulation.argument_ref<i8>, i8) -> (i1, i8)
// CHECK-NEXT: simulation.ref.store %[[ONE]]#1 to %[[B]]
simulation.design @two_formals {
  simulation.scope.decl 0
  simulation.storage.decl 0 in 0 : i8 design
  simulation.code_unit.decl 1 in 0 function hierarchy "two_formals.swap"
  simulation.code_unit.decl 2 in 0 initial hierarchy "two_formals.process"
  simulation.func private @swap(
      %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
      %a: !simulation.argument_ref<i8> {simulation.capture_kind = 1 : i32},
      %b: !simulation.argument_ref<i8> {simulation.capture_kind = 1 : i32}) -> i1
      <{code_unit_id = 1 : i64, entry_kind = 8 : i32}> {
    %0 = simulation.argument_ref.load %a : !simulation.argument_ref<i8> -> i8
    %1 = simulation.argument_ref.load %b : !simulation.argument_ref<i8> -> i8
    simulation.argument_ref.store %1 to %a : i8, !simulation.argument_ref<i8>
    simulation.argument_ref.store %0 to %b : i8, !simulation.argument_ref<i8>
    %2 = arith.cmpi eq, %0, %1 : i8
    simulation.return %2 : i1
  }
  simulation.func @process(
      %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
      %design: !simulation.ref<i8> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
      %x: i8 {simulation.capture_kind = 1 : i32},
      %y: i8 {simulation.capture_kind = 1 : i32})
      <{code_unit_id = 2 : i64, entry_kind = 1 : i32}> {
    %a = simulation.ref.alloc %x : i8 -> !simulation.ref<i8>
    %b = simulation.ref.alloc %y : i8 -> !simulation.ref<i8>
    %0 = simulation.argument_ref.from_ref %a : !simulation.ref<i8> -> !simulation.argument_ref<i8>
    %1 = simulation.argument_ref.from_ref %b : !simulation.ref<i8> -> !simulation.argument_ref<i8>
    %2 = simulation.call @swap(%ctx, %0, %1) : (!simulation.context, !simulation.argument_ref<i8>, !simulation.argument_ref<i8>) -> i1
    %3 = simulation.argument_ref.from_ref %design : !simulation.ref<i8> -> !simulation.argument_ref<i8>
    %4 = simulation.argument_ref.from_ref %b : !simulation.ref<i8> -> !simulation.argument_ref<i8>
    %5 = simulation.call @swap(%ctx, %3, %4) : (!simulation.context, !simulation.argument_ref<i8>, !simulation.argument_ref<i8>) -> i1
    simulation.return
  }
}

// -----

// A recursive function passes its own local to itself: the clone calls
// itself with the value.

// CHECK-LABEL: simulation.design @recursive
// CHECK-LABEL: simulation.func private @count.__talos_copy_in_out_0(
// CHECK: simulation.call @count.__talos_copy_in_out_0(
// CHECK-NOT: __talos_copy_in_out_1
simulation.design @recursive {
  simulation.scope.decl 0
  simulation.code_unit.decl 1 in 0 function hierarchy "recursive.count"
  simulation.code_unit.decl 2 in 0 initial hierarchy "recursive.process"
  simulation.func private @count(
      %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
      %depth: !simulation.argument_ref<i8> {simulation.capture_kind = 1 : i32},
      %more: i1 {simulation.capture_kind = 1 : i32})
      <{code_unit_id = 1 : i64, entry_kind = 8 : i32}> {
    %false = arith.constant false
    %0 = simulation.argument_ref.load %depth : !simulation.argument_ref<i8> -> i8
    %inner = simulation.ref.alloc %0 : i8 -> !simulation.ref<i8>
    cf.cond_br %more, ^again, ^done
  ^again:
    %1 = simulation.argument_ref.from_ref %inner : !simulation.ref<i8> -> !simulation.argument_ref<i8>
    simulation.call @count(%ctx, %1, %false) : (!simulation.context, !simulation.argument_ref<i8>, i1) -> ()
    %2 = simulation.ref.load %inner : !simulation.ref<i8> -> i8
    simulation.argument_ref.store %2 to %depth : i8, !simulation.argument_ref<i8>
    cf.br ^done
  ^done:
    simulation.return
  }
  simulation.func @process(
      %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
      %base: i8 {simulation.capture_kind = 1 : i32},
      %more: i1 {simulation.capture_kind = 1 : i32})
      <{code_unit_id = 2 : i64, entry_kind = 1 : i32}> {
    %depth = simulation.ref.alloc %base : i8 -> !simulation.ref<i8>
    %0 = simulation.argument_ref.from_ref %depth : !simulation.ref<i8> -> !simulation.argument_ref<i8>
    simulation.call @count(%ctx, %0, %more) : (!simulation.context, !simulation.argument_ref<i8>, i1) -> ()
    simulation.return
  }
}
