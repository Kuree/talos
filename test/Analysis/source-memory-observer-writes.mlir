// RUN: talos-opt %s --split-input-file --test-talos-source-memory-forwarding | FileCheck %s

// IEEE 1800-2023 9.4.2, 9.4.3, 13.4: the runtime evaluates the expression of a
// wait while a store is published. What the expression writes, here storage 1,
// also through the function that it calls, is read again after the store.
simulation.design @named {
  simulation.scope.decl 0
  simulation.storage.decl 0 in 0 : i32 design
  simulation.storage.decl 1 in 0 : i32 design
  simulation.storage.decl 2 in 0 : i32 design
  simulation.code_unit.decl 1 in 0 function hierarchy "mark"
  simulation.code_unit.decl 2 in 0 observer hierarchy "writes"
  simulation.code_unit.decl 3 in 0 initial hierarchy "waits"
  simulation.code_unit.decl 4 in 0 function hierarchy "stores"
  simulation.func private @mark(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {
    %seven = arith.constant 7 : i32
    %t = simulation.context.storage %ctx[1] : !simulation.ref<i32>
    simulation.ref.store %seven to %t : i32, !simulation.ref<i32>
    simulation.return
  }
  simulation.func private @writes(%ctx: !simulation.context {simulation.capture_kind = 0 : i32},
      %go: !simulation.ref<i32> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
      -> i1 <{code_unit_id = 2 : i64, domain = 0 : i32, entry_kind = 14 : i32, home_region = 2 : i32}> {
    simulation.call @mark(%ctx) : (!simulation.context) -> ()
    %false = arith.constant false
    simulation.return %false : i1
  }
  simulation.func private @waits(%ctx: !simulation.context {simulation.capture_kind = 0 : i32},
      %go: !simulation.ref<i32> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
      <{code_unit_id = 3 : i64, domain = 0 : i32, entry_kind = 1 : i32, home_region = 2 : i32}> {
    %false = arith.constant false
    %writes = simulation.observer.bind @writes values(%go : !simulation.ref<i32>) captures 1 : !simulation.observer<i1>
    simulation.suspend.observe %writes, %false conditions 0 edges [0] indices [-1] to ^done : !simulation.observer<i1>, i1
  ^done:
    simulation.return
  }
  // CHECK-LABEL: simulation.func @stores
  // CHECK: %[[T:.*]] = simulation.context.storage %{{.*}}[1]
  // CHECK: simulation.ref.load
  // CHECK: %[[OTHER:.*]] = simulation.ref.load
  // CHECK: simulation.ref.store
  // CHECK: %[[AGAIN:.*]] = simulation.ref.load %[[T]]
  // CHECK-NEXT: arith.addi %[[AGAIN]], %[[OTHER]]
  simulation.func @stores(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) -> i32 <{entry_kind = 8 : i32, code_unit_id = 4 : i64}> {
    %go = simulation.context.storage %ctx[0] : !simulation.ref<i32>
    %t = simulation.context.storage %ctx[1] : !simulation.ref<i32>
    %other = simulation.context.storage %ctx[2] : !simulation.ref<i32>
    %before = simulation.ref.load %t : !simulation.ref<i32> -> i32
    %first = simulation.ref.load %other : !simulation.ref<i32> -> i32
    %sum = arith.addi %before, %first : i32
    simulation.ref.store %sum to %go : i32, !simulation.ref<i32>
    %after = simulation.ref.load %t : !simulation.ref<i32> -> i32
    %same = simulation.ref.load %other : !simulation.ref<i32> -> i32
    %result = arith.addi %after, %same : i32
    simulation.return %result : i32
  }
}

// -----

// An expression that writes through a reference argument may write any variable,
// and an automatic one that something else refers to; the slot that nothing else
// refers to keeps its value.
simulation.design @unnamed {
  simulation.scope.decl 0
  simulation.storage.decl 0 in 0 : i32 design
  simulation.storage.decl 1 in 0 : i32 design
  simulation.code_unit.decl 2 in 0 observer hierarchy "writes"
  simulation.code_unit.decl 4 in 0 function hierarchy "stores"
  simulation.func private @writes(%ctx: !simulation.context {simulation.capture_kind = 0 : i32},
      %x: !simulation.ref<i32> {simulation.capture_kind = 1 : i32})
      -> i1 <{code_unit_id = 2 : i64, domain = 0 : i32, entry_kind = 14 : i32, home_region = 2 : i32}> {
    %seven = arith.constant 7 : i32
    simulation.ref.store %seven to %x : i32, !simulation.ref<i32>
    %false = arith.constant false
    simulation.return %false : i1
  }
  // CHECK-LABEL: simulation.func @stores
  // CHECK: %[[T:.*]] = simulation.context.storage %{{.*}}[1]
  // CHECK: %[[PRIVATE:.*]] = simulation.ref.load %[[T]]
  // CHECK: simulation.ref.store %{{.*}} to %{{.*}}
  // CHECK: %[[AGAIN:.*]] = simulation.ref.load %[[T]]
  // CHECK-NEXT: arith.addi %[[AGAIN]], %[[PRIVATE]]
  simulation.func @stores(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) -> i32 <{entry_kind = 8 : i32, code_unit_id = 4 : i64}> {
    %value = arith.constant 3 : i32
    %t = simulation.context.storage %ctx[1] : !simulation.ref<i32>
    %shared = simulation.ref.alloc %value : i32 -> !simulation.ref<i32>
    %writes = simulation.observer.bind @writes values(%shared : !simulation.ref<i32>) captures 1 : !simulation.observer<i1>
    %before = simulation.ref.load %t : !simulation.ref<i32> -> i32
    %private = simulation.ref.alloc %before : i32 -> !simulation.ref<i32>
    simulation.ref.store %value to %shared : i32, !simulation.ref<i32>
    %after = simulation.ref.load %t : !simulation.ref<i32> -> i32
    %kept = simulation.ref.load %private : !simulation.ref<i32> -> i32
    %result = arith.addi %after, %kept : i32
    simulation.return %result : i32
  }
}

// -----

// A net delay evaluator can write static variables during net resolution (IEEE
// 1800-2023 13.4.1, 13.4.2, 28.16), so storage it writes is read again after a
// store rather than forwarded.
simulation.design @net_delay_writes {
  simulation.scope.decl 0
  simulation.storage.decl 0 in 0 : i32 design
  simulation.storage.decl 1 in 0 : i32 static {simulation.subroutine_storage}
  simulation.storage.decl 2 in 0 : i32 design
  simulation.net.decl 0 in 0 : !simulation.logic<1> design
  simulation.code_unit.decl 1 in 0 function hierarchy "latency"
  simulation.code_unit.decl 2 in 0 observer hierarchy "delay"
  simulation.code_unit.decl 3 in 0 root_initializer hierarchy "$root"
  simulation.code_unit.decl 4 in 0 function hierarchy "stores"
  simulation.func private @latency(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) -> i32 <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {
    %seven = arith.constant 7 : i32
    %ret = simulation.context.storage %ctx[1] : !simulation.ref<i32>
    simulation.ref.store %seven to %ret : i32, !simulation.ref<i32>
    simulation.return %seven : i32
  }
  simulation.func private @delay(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) -> i192 <{code_unit_id = 2 : i64, domain = 0 : i32, entry_kind = 14 : i32, home_region = 2 : i32}> {
    %v = simulation.call @latency(%ctx) : (!simulation.context) -> i32
    %t = arith.extui %v : i32 to i192
    simulation.return %t : i192
  }
  simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 3 : i64, entry_kind = 0 : i32}> {
    %net = simulation.context.net %ctx[0] : !simulation.net<!simulation.logic<1>>
    simulation.net.attach_delay_evaluator %ctx, %net using @delay id 2 : !simulation.net<!simulation.logic<1>>
    simulation.return
  }
  // CHECK-LABEL: simulation.design @net_delay_writes
  // CHECK-LABEL: simulation.func @stores
  // CHECK: %[[RET:.*]] = simulation.context.storage %{{.*}}[1]
  // CHECK: simulation.ref.load
  // CHECK: %[[OTHER:.*]] = simulation.ref.load
  // CHECK: simulation.ref.store
  // CHECK: %[[AGAIN:.*]] = simulation.ref.load %[[RET]]
  // CHECK-NEXT: arith.addi %[[AGAIN]], %[[OTHER]]
  simulation.func @stores(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) -> i32 <{entry_kind = 8 : i32, code_unit_id = 4 : i64}> {
    %go = simulation.context.storage %ctx[0] : !simulation.ref<i32>
    %ret = simulation.context.storage %ctx[1] : !simulation.ref<i32>
    %other = simulation.context.storage %ctx[2] : !simulation.ref<i32>
    %before = simulation.ref.load %ret : !simulation.ref<i32> -> i32
    %first = simulation.ref.load %other : !simulation.ref<i32> -> i32
    %sum = arith.addi %before, %first : i32
    simulation.ref.store %sum to %go : i32, !simulation.ref<i32>
    %after = simulation.ref.load %ret : !simulation.ref<i32> -> i32
    %same = simulation.ref.load %other : !simulation.ref<i32> -> i32
    %result = arith.addi %after, %same : i32
    simulation.return %result : i32
  }
}
