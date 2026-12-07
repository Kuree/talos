// RUN: talos-opt %s --pass-pipeline='builtin.module(llvm.func(reuse-native-gc-lane))' | FileCheck %s

// Every fetch of one invocation returns the lane of the scope it runs in.

llvm.mlir.global external @__talos_current_context() : !llvm.ptr
llvm.func @talos_rt_v1_gc_current_lane(!llvm.ptr) -> !llvm.ptr
llvm.func @talos_rt_v1_gc_eval_lane_acquire(!llvm.ptr, !llvm.ptr, !llvm.ptr) -> !llvm.ptr
llvm.func @use(!llvm.ptr)

// The first fetch dominates the second, which takes its lane.
// CHECK-LABEL: llvm.func @straight(
// CHECK: %[[LANE:.*]] = llvm.call @talos_rt_v1_gc_current_lane(
// CHECK-NOT: llvm.call @talos_rt_v1_gc_current_lane
// CHECK: llvm.call @use(%[[LANE]])
// CHECK-NEXT: llvm.call @use(%[[LANE]])
llvm.func @straight() {
  %address = llvm.mlir.addressof @__talos_current_context : !llvm.ptr
  %context = llvm.load %address {alignment = 8 : i64} : !llvm.ptr -> !llvm.ptr
  %first = llvm.call @talos_rt_v1_gc_current_lane(%context) : (!llvm.ptr) -> !llvm.ptr
  %again = llvm.load %address {alignment = 8 : i64} : !llvm.ptr -> !llvm.ptr
  %second = llvm.call @talos_rt_v1_gc_current_lane(%again) : (!llvm.ptr) -> !llvm.ptr
  llvm.call @use(%first) : (!llvm.ptr) -> ()
  llvm.call @use(%second) : (!llvm.ptr) -> ()
  llvm.return
}

// The dominating fetch is in a block written after the one it serves.
// CHECK-LABEL: llvm.func @later_block(
// CHECK-NEXT: llvm.br ^[[SECOND:bb[0-9]+]]
// CHECK-NOT: llvm.call @talos_rt_v1_gc_current_lane
// CHECK: llvm.call @use(%[[LANE:[0-9]+]])
// CHECK: ^[[SECOND]]:
// CHECK-NEXT: llvm.mlir.addressof
// CHECK-NEXT: llvm.load
// CHECK-NEXT: %[[LANE]] = llvm.call @talos_rt_v1_gc_current_lane(
// CHECK-NOT: llvm.call @talos_rt_v1_gc_current_lane
llvm.func @later_block() {
  llvm.br ^second
^first:
  %a1 = llvm.mlir.addressof @__talos_current_context : !llvm.ptr
  %c1 = llvm.load %a1 {alignment = 8 : i64} : !llvm.ptr -> !llvm.ptr
  %l1 = llvm.call @talos_rt_v1_gc_current_lane(%c1) : (!llvm.ptr) -> !llvm.ptr
  llvm.call @use(%l1) : (!llvm.ptr) -> ()
  llvm.return
^second:
  %a2 = llvm.mlir.addressof @__talos_current_context : !llvm.ptr
  %c2 = llvm.load %a2 {alignment = 8 : i64} : !llvm.ptr -> !llvm.ptr
  %l2 = llvm.call @talos_rt_v1_gc_current_lane(%c2) : (!llvm.ptr) -> !llvm.ptr
  llvm.call @use(%l2) : (!llvm.ptr) -> ()
  llvm.br ^first
}

// A fetch on the path every invocation takes makes a fetch before the branch
// free: the new fetch keeps the context load's alignment and attributes.
// CHECK-LABEL: llvm.func @join(
// CHECK-NEXT: %[[ADDRESS:.*]] = llvm.mlir.addressof @__talos_current_context
// CHECK-NEXT: %[[CONTEXT:.*]] = llvm.load %[[ADDRESS]] {alignment = 4 : i64}
// CHECK-NEXT: %[[LANE:.*]] = llvm.call @talos_rt_v1_gc_current_lane(%[[CONTEXT]]) {marker}
// CHECK-NEXT: llvm.cond_br
// CHECK-NOT: llvm.call @talos_rt_v1_gc_current_lane
// CHECK: llvm.call @use(%[[LANE]])
// CHECK: llvm.call @use(%[[LANE]])
llvm.func @join(%condition: i1) {
  llvm.cond_br %condition, ^side, ^join
^side:
  %a1 = llvm.mlir.addressof @__talos_current_context : !llvm.ptr
  %c1 = llvm.load %a1 {alignment = 4 : i64} : !llvm.ptr -> !llvm.ptr
  %l1 = llvm.call @talos_rt_v1_gc_current_lane(%c1) {marker} : (!llvm.ptr) -> !llvm.ptr
  llvm.call @use(%l1) : (!llvm.ptr) -> ()
  llvm.br ^join
^join:
  %a2 = llvm.mlir.addressof @__talos_current_context : !llvm.ptr
  %c2 = llvm.load %a2 {alignment = 4 : i64} : !llvm.ptr -> !llvm.ptr
  %l2 = llvm.call @talos_rt_v1_gc_current_lane(%c2) {marker} : (!llvm.ptr) -> !llvm.ptr
  llvm.call @use(%l2) : (!llvm.ptr) -> ()
  llvm.return
}

// Each arm fetches once already; a shared fetch would save no call.
// CHECK-LABEL: llvm.func @diamond(
// CHECK-NEXT: llvm.cond_br
// CHECK: llvm.call @talos_rt_v1_gc_current_lane
// CHECK: llvm.call @talos_rt_v1_gc_current_lane
llvm.func @diamond(%condition: i1) {
  llvm.cond_br %condition, ^left, ^right
^left:
  %a1 = llvm.mlir.addressof @__talos_current_context : !llvm.ptr
  %c1 = llvm.load %a1 {alignment = 8 : i64} : !llvm.ptr -> !llvm.ptr
  %l1 = llvm.call @talos_rt_v1_gc_current_lane(%c1) : (!llvm.ptr) -> !llvm.ptr
  llvm.call @use(%l1) : (!llvm.ptr) -> ()
  llvm.br ^exit
^right:
  %a2 = llvm.mlir.addressof @__talos_current_context : !llvm.ptr
  %c2 = llvm.load %a2 {alignment = 8 : i64} : !llvm.ptr -> !llvm.ptr
  %l2 = llvm.call @talos_rt_v1_gc_current_lane(%c2) : (!llvm.ptr) -> !llvm.ptr
  llvm.call @use(%l2) : (!llvm.ptr) -> ()
  llvm.br ^exit
^exit:
  llvm.return
}

// Two optional fetches: a shared one would add a call when neither runs.
// CHECK-LABEL: llvm.func @optional_pair(
// CHECK-NEXT: llvm.cond_br
// CHECK: llvm.call @talos_rt_v1_gc_current_lane
// CHECK: llvm.cond_br
// CHECK: llvm.call @talos_rt_v1_gc_current_lane
llvm.func @optional_pair(%a: i1, %b: i1) {
  llvm.cond_br %a, ^first, ^middle
^first:
  %a1 = llvm.mlir.addressof @__talos_current_context : !llvm.ptr
  %c1 = llvm.load %a1 {alignment = 8 : i64} : !llvm.ptr -> !llvm.ptr
  %l1 = llvm.call @talos_rt_v1_gc_current_lane(%c1) : (!llvm.ptr) -> !llvm.ptr
  llvm.call @use(%l1) : (!llvm.ptr) -> ()
  llvm.br ^middle
^middle:
  llvm.cond_br %b, ^second, ^exit
^second:
  %a2 = llvm.mlir.addressof @__talos_current_context : !llvm.ptr
  %c2 = llvm.load %a2 {alignment = 8 : i64} : !llvm.ptr -> !llvm.ptr
  %l2 = llvm.call @talos_rt_v1_gc_current_lane(%c2) : (!llvm.ptr) -> !llvm.ptr
  llvm.call @use(%l2) : (!llvm.ptr) -> ()
  llvm.br ^exit
^exit:
  llvm.return
}

// A fetch in a block no path reaches is left alone; the others still share.
// CHECK-LABEL: llvm.func @unreachable(
// CHECK: %[[LANE:.*]] = llvm.call @talos_rt_v1_gc_current_lane(
// CHECK: llvm.call @use(%[[LANE]])
// CHECK: llvm.call @talos_rt_v1_gc_current_lane(
// CHECK-NOT: llvm.call @talos_rt_v1_gc_current_lane
// CHECK: llvm.call @use(%[[LANE]])
llvm.func @unreachable() {
  %a0 = llvm.mlir.addressof @__talos_current_context : !llvm.ptr
  %c0 = llvm.load %a0 {alignment = 8 : i64} : !llvm.ptr -> !llvm.ptr
  %l0 = llvm.call @talos_rt_v1_gc_current_lane(%c0) : (!llvm.ptr) -> !llvm.ptr
  llvm.call @use(%l0) : (!llvm.ptr) -> ()
  llvm.br ^next
^dead:
  %a1 = llvm.mlir.addressof @__talos_current_context : !llvm.ptr
  %c1 = llvm.load %a1 {alignment = 8 : i64} : !llvm.ptr -> !llvm.ptr
  %l1 = llvm.call @talos_rt_v1_gc_current_lane(%c1) : (!llvm.ptr) -> !llvm.ptr
  llvm.call @use(%l1) : (!llvm.ptr) -> ()
  llvm.br ^next
^next:
  %a2 = llvm.mlir.addressof @__talos_current_context : !llvm.ptr
  %c2 = llvm.load %a2 {alignment = 8 : i64} : !llvm.ptr -> !llvm.ptr
  %l2 = llvm.call @talos_rt_v1_gc_current_lane(%c2) : (!llvm.ptr) -> !llvm.ptr
  llvm.call @use(%l2) : (!llvm.ptr) -> ()
  llvm.return
}

// A coroutine keeps its values across a suspension, so it keeps each fetch.
// CHECK-LABEL: llvm.func @suspends(
// CHECK: llvm.call @talos_rt_v1_gc_current_lane
// CHECK: llvm.intr.coro.suspend
// CHECK: llvm.call @talos_rt_v1_gc_current_lane
llvm.func @suspends(%handle: !llvm.ptr) {
  %address = llvm.mlir.addressof @__talos_current_context : !llvm.ptr
  %context = llvm.load %address {alignment = 8 : i64} : !llvm.ptr -> !llvm.ptr
  %first = llvm.call @talos_rt_v1_gc_current_lane(%context) : (!llvm.ptr) -> !llvm.ptr
  llvm.call @use(%first) : (!llvm.ptr) -> ()
  %save = llvm.intr.coro.save %handle : (!llvm.ptr) -> token
  %false = llvm.mlir.constant(false) : i1
  %state = llvm.intr.coro.suspend %save, %false : i8
  %second = llvm.call @talos_rt_v1_gc_current_lane(%context) : (!llvm.ptr) -> !llvm.ptr
  llvm.call @use(%second) : (!llvm.ptr) -> ()
  llvm.return
}

// An eval body enters its lane partway through: a fetch before the entry
// sees no lane.
// CHECK-LABEL: llvm.func @eval_lane(
// CHECK: llvm.call @talos_rt_v1_gc_current_lane
// CHECK: llvm.call @talos_rt_v1_gc_eval_lane_acquire
// CHECK: llvm.call @talos_rt_v1_gc_current_lane
llvm.func @eval_lane(%scratch: !llvm.ptr) {
  %address = llvm.mlir.addressof @__talos_current_context : !llvm.ptr
  %context = llvm.load %address {alignment = 8 : i64} : !llvm.ptr -> !llvm.ptr
  %before = llvm.call @talos_rt_v1_gc_current_lane(%context) : (!llvm.ptr) -> !llvm.ptr
  llvm.call @use(%before) : (!llvm.ptr) -> ()
  %held = llvm.call @talos_rt_v1_gc_eval_lane_acquire(%context, %scratch, %scratch) : (!llvm.ptr, !llvm.ptr, !llvm.ptr) -> !llvm.ptr
  %after = llvm.call @talos_rt_v1_gc_current_lane(%context) : (!llvm.ptr) -> !llvm.ptr
  llvm.call @use(%after) : (!llvm.ptr) -> ()
  llvm.return
}

// A function that installs the context may change the lane it names.
// CHECK-LABEL: llvm.func @stores_context(
// CHECK: llvm.call @talos_rt_v1_gc_current_lane
// CHECK: llvm.store
// CHECK: llvm.call @talos_rt_v1_gc_current_lane
llvm.func @stores_context(%next: !llvm.ptr) {
  %address = llvm.mlir.addressof @__talos_current_context : !llvm.ptr
  %context = llvm.load %address {alignment = 8 : i64} : !llvm.ptr -> !llvm.ptr
  %before = llvm.call @talos_rt_v1_gc_current_lane(%context) : (!llvm.ptr) -> !llvm.ptr
  llvm.call @use(%before) : (!llvm.ptr) -> ()
  llvm.store %next, %address {alignment = 8 : i64} : !llvm.ptr, !llvm.ptr
  %again = llvm.load %address {alignment = 8 : i64} : !llvm.ptr -> !llvm.ptr
  %after = llvm.call @talos_rt_v1_gc_current_lane(%again) : (!llvm.ptr) -> !llvm.ptr
  llvm.call @use(%after) : (!llvm.ptr) -> ()
  llvm.return
}

// A context other than the loaded global may name another heap's lane.
// CHECK-LABEL: llvm.func @other_context(
// CHECK: llvm.call @talos_rt_v1_gc_current_lane
// CHECK: llvm.call @talos_rt_v1_gc_current_lane
llvm.func @other_context(%context: !llvm.ptr) {
  %address = llvm.mlir.addressof @__talos_current_context : !llvm.ptr
  %current = llvm.load %address {alignment = 8 : i64} : !llvm.ptr -> !llvm.ptr
  %first = llvm.call @talos_rt_v1_gc_current_lane(%current) : (!llvm.ptr) -> !llvm.ptr
  %second = llvm.call @talos_rt_v1_gc_current_lane(%context) : (!llvm.ptr) -> !llvm.ptr
  llvm.call @use(%first) : (!llvm.ptr) -> ()
  llvm.call @use(%second) : (!llvm.ptr) -> ()
  llvm.return
}

// A single fetch stays where it is.
// CHECK-LABEL: llvm.func @single(
// CHECK-NEXT: llvm.cond_br
// CHECK: llvm.call @talos_rt_v1_gc_current_lane
llvm.func @single(%condition: i1) {
  llvm.cond_br %condition, ^fetch, ^exit
^fetch:
  %address = llvm.mlir.addressof @__talos_current_context : !llvm.ptr
  %context = llvm.load %address {alignment = 8 : i64} : !llvm.ptr -> !llvm.ptr
  %lane = llvm.call @talos_rt_v1_gc_current_lane(%context) : (!llvm.ptr) -> !llvm.ptr
  llvm.call @use(%lane) : (!llvm.ptr) -> ()
  llvm.br ^exit
^exit:
  llvm.return
}

// A loop header runs once per iteration: a fetch there would add calls to
// iterations that skip the rare fetch, though the fetch after the loop
// post-dominates it.
// CHECK-LABEL: llvm.func @loop(
// CHECK-NEXT: llvm.br
// CHECK-NEXT: ^{{bb[0-9]+}}:
// CHECK-NEXT: llvm.cond_br
// CHECK: llvm.call @talos_rt_v1_gc_current_lane
// CHECK: llvm.call @talos_rt_v1_gc_current_lane
llvm.func @loop(%more: i1, %rare: i1) {
  llvm.br ^header
^header:
  llvm.cond_br %more, ^body, ^after
^body:
  llvm.cond_br %rare, ^side, ^latch
^side:
  %a1 = llvm.mlir.addressof @__talos_current_context : !llvm.ptr
  %c1 = llvm.load %a1 {alignment = 8 : i64} : !llvm.ptr -> !llvm.ptr
  %l1 = llvm.call @talos_rt_v1_gc_current_lane(%c1) : (!llvm.ptr) -> !llvm.ptr
  llvm.call @use(%l1) : (!llvm.ptr) -> ()
  llvm.br ^latch
^latch:
  llvm.br ^header
^after:
  %a2 = llvm.mlir.addressof @__talos_current_context : !llvm.ptr
  %c2 = llvm.load %a2 {alignment = 8 : i64} : !llvm.ptr -> !llvm.ptr
  %l2 = llvm.call @talos_rt_v1_gc_current_lane(%c2) : (!llvm.ptr) -> !llvm.ptr
  llvm.call @use(%l2) : (!llvm.ptr) -> ()
  llvm.return
}

// In a chain of dominating fetches, the outermost serves them all.
// CHECK-LABEL: llvm.func @chain(
// CHECK: %[[LANE:.*]] = llvm.call @talos_rt_v1_gc_current_lane(
// CHECK-NOT: llvm.call @talos_rt_v1_gc_current_lane
// CHECK: llvm.call @use(%[[LANE]])
// CHECK: llvm.call @use(%[[LANE]])
// CHECK: llvm.call @use(%[[LANE]])
llvm.func @chain(%a: i1, %b: i1) {
  %a0 = llvm.mlir.addressof @__talos_current_context : !llvm.ptr
  %c0 = llvm.load %a0 {alignment = 8 : i64} : !llvm.ptr -> !llvm.ptr
  %l0 = llvm.call @talos_rt_v1_gc_current_lane(%c0) : (!llvm.ptr) -> !llvm.ptr
  llvm.call @use(%l0) : (!llvm.ptr) -> ()
  llvm.cond_br %a, ^middle, ^exit
^middle:
  %a1 = llvm.mlir.addressof @__talos_current_context : !llvm.ptr
  %c1 = llvm.load %a1 {alignment = 8 : i64} : !llvm.ptr -> !llvm.ptr
  %l1 = llvm.call @talos_rt_v1_gc_current_lane(%c1) : (!llvm.ptr) -> !llvm.ptr
  llvm.call @use(%l1) : (!llvm.ptr) -> ()
  llvm.cond_br %b, ^inner, ^exit
^inner:
  %a2 = llvm.mlir.addressof @__talos_current_context : !llvm.ptr
  %c2 = llvm.load %a2 {alignment = 8 : i64} : !llvm.ptr -> !llvm.ptr
  %l2 = llvm.call @talos_rt_v1_gc_current_lane(%c2) : (!llvm.ptr) -> !llvm.ptr
  llvm.call @use(%l2) : (!llvm.ptr) -> ()
  llvm.br ^exit
^exit:
  llvm.return
}

// A path that leaves through llvm.unreachable without fetching keeps the
// fetches where they are.
// CHECK-LABEL: llvm.func @trap_exit(
// CHECK-NEXT: llvm.cond_br
// CHECK: llvm.call @talos_rt_v1_gc_current_lane
// CHECK: llvm.call @talos_rt_v1_gc_current_lane
llvm.func @trap_exit(%side: i1, %fail: i1) {
  llvm.cond_br %side, ^first, ^check
^first:
  %a1 = llvm.mlir.addressof @__talos_current_context : !llvm.ptr
  %c1 = llvm.load %a1 {alignment = 8 : i64} : !llvm.ptr -> !llvm.ptr
  %l1 = llvm.call @talos_rt_v1_gc_current_lane(%c1) : (!llvm.ptr) -> !llvm.ptr
  llvm.call @use(%l1) : (!llvm.ptr) -> ()
  llvm.br ^join
^check:
  llvm.cond_br %fail, ^trap, ^join
^trap:
  llvm.unreachable
^join:
  %a2 = llvm.mlir.addressof @__talos_current_context : !llvm.ptr
  %c2 = llvm.load %a2 {alignment = 8 : i64} : !llvm.ptr -> !llvm.ptr
  %l2 = llvm.call @talos_rt_v1_gc_current_lane(%c2) : (!llvm.ptr) -> !llvm.ptr
  llvm.call @use(%l2) : (!llvm.ptr) -> ()
  llvm.return
}
