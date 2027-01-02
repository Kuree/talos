// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-fold-selection-tests,talos-canonicalize)))' | FileCheck %s

module {
  simulation.design @top {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "inside"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "outside"
    simulation.code_unit.decl 3 in 0 always_comb hierarchy "below"
    simulation.code_unit.decl 4 in 0 always_comb hierarchy "input"
    simulation.storage.decl 0 in 0 : i32 design
    simulation.storage.decl 1 in 0 : i8 design
    simulation.storage.decl 2 in 0 : i4 design
    simulation.storage.decl 3 in 0 : i32 design

// IEEE 1800-2023 11.5.1: y[i * 8 +: 8] of 32 bits for i < 4 never reaches
// outside, so neither the test nor the load of the neighbouring bits stays.
// CHECK-LABEL: simulation.func private @inside(
// CHECK-NOT: arith.cmpi sle
// CHECK: simulation.ref.load %arg2
// CHECK-NOT: arith.cmpi sle
// CHECK-NOT: simulation.ref.load
// CHECK: simulation.ref.store %{{.*}} to %{{.*}} : i8
// CHECK-NOT: simulation.ref.store
// CHECK: simulation.suspend.change
    simulation.func private @inside(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %y: !simulation.ref<i32> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %d: !simulation.ref<i8> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 4 : i32, code_unit_id = 1 : i64}> {
      %c0 = arith.constant 0 : i32
      %c1 = arith.constant 1 : i32
      %c4 = arith.constant 4 : i32
      %c8 = arith.constant 8 : i32
      %z = arith.constant 0 : i66
      %last = arith.constant 24 : i66
      cf.br ^header(%c0 : i32)
    ^restart:
      cf.br ^header(%c0 : i32)
    ^header(%i: i32):
      %more = arith.cmpi ult, %i, %c4 : i32
      cf.cond_br %more, ^body, ^wait
    ^body:
      %v = simulation.ref.load %d : !simulation.ref<i8> -> i8
      %scaled = arith.muli %i, %c8 : i32
      %low = arith.extsi %scaled : i32 to i66
      %ge = arith.cmpi sge, %low, %z : i66
      %le = arith.cmpi sle, %low, %last : i66
      %both = arith.andi %ge, %le : i1
      cf.cond_br %both, ^whole, ^boundary
    ^whole:
      %r = simulation.ref.dyn_extract %y from %low : (!simulation.ref<i32>, i66) -> !simulation.ref<i8>
      simulation.ref.store %v to %r : i8, !simulation.ref<i8>
      cf.br ^next
    ^boundary:
      %w = simulation.ref.extract %y from 24 : !simulation.ref<i32> -> !simulation.ref<i8>
      %old = simulation.ref.load %w : !simulation.ref<i8> -> i8
      %off = arith.subi %low, %last : i66
      %new = simulation.bits.dyn_insert %v into %old at %off : (i8, i8, i66) -> i8
      simulation.ref.store %new to %w : i8, !simulation.ref<i8>
      cf.br ^next
    ^next:
      %n = arith.addi %i, %c1 : i32
      cf.br ^header(%n : i32)
    ^wait:
      simulation.suspend.change %d to ^restart : !simulation.ref<i8>
    }

// The last step of i < 5 is outside: the test and both paths stay.
// CHECK-LABEL: simulation.func private @outside(
// CHECK: arith.cmpi {{sle|ule}}, %{{.*}} : i66
// CHECK: %[[OLD:.*]] = simulation.ref.load
// CHECK: simulation.bits.dyn_insert %{{.*}} into %[[OLD]]
    simulation.func private @outside(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %y: !simulation.ref<i32> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %d: !simulation.ref<i8> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
      %c0 = arith.constant 0 : i32
      %c1 = arith.constant 1 : i32
      %c5 = arith.constant 5 : i32
      %c7 = arith.constant 7 : i32
      %last = arith.constant 24 : i66
      cf.br ^header(%c0 : i32)
    ^restart:
      cf.br ^header(%c0 : i32)
    ^header(%i: i32):
      %more = arith.cmpi ult, %i, %c5 : i32
      cf.cond_br %more, ^body, ^wait
    ^body:
      %v = simulation.ref.load %d : !simulation.ref<i8> -> i8
      %scaled = arith.muli %i, %c7 : i32
      %low = arith.extui %scaled : i32 to i66
      %le = arith.cmpi sle, %low, %last : i66
      cf.cond_br %le, ^whole, ^boundary
    ^whole:
      %r = simulation.ref.dyn_extract %y from %low : (!simulation.ref<i32>, i66) -> !simulation.ref<i8>
      simulation.ref.store %v to %r : i8, !simulation.ref<i8>
      cf.br ^next
    ^boundary:
      %w = simulation.ref.extract %y from 24 : !simulation.ref<i32> -> !simulation.ref<i8>
      %old = simulation.ref.load %w : !simulation.ref<i8> -> i8
      %off = arith.subi %low, %last : i66
      %new = simulation.bits.dyn_insert %v into %old at %off : (i8, i8, i66) -> i8
      simulation.ref.store %new to %w : i8, !simulation.ref<i8>
      cf.br ^next
    ^next:
      %n = arith.addi %i, %c1 : i32
      cf.br ^header(%n : i32)
    ^wait:
      simulation.suspend.change %d to ^restart : !simulation.ref<i8>
    }

// A signed index below zero is outside too: only the upper bound is decided.
// CHECK-LABEL: simulation.func private @below(
// CHECK-NOT: arith.cmpi sle
// CHECK: arith.cmpi sge
// CHECK-NOT: arith.cmpi sle
// CHECK: simulation.return
    simulation.func private @below(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %y: !simulation.ref<i32> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %d: !simulation.ref<i8> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %in: !simulation.ref<i4> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}) <{entry_kind = 4 : i32, code_unit_id = 3 : i64}> {
      %z = arith.constant 0 : i66
      %last = arith.constant 24 : i66
      %v = simulation.ref.load %d : !simulation.ref<i8> -> i8
      %k = simulation.ref.load %in : !simulation.ref<i4> -> i4
      %low = arith.extsi %k : i4 to i66
      %ge = arith.cmpi sge, %low, %z : i66
      %le = arith.cmpi sle, %low, %last : i66
      %both = arith.andi %ge, %le : i1
      cf.cond_br %both, ^whole, ^done
    ^whole:
      %r = simulation.ref.dyn_extract %y from %low : (!simulation.ref<i32>, i66) -> !simulation.ref<i8>
      simulation.ref.store %v to %r : i8, !simulation.ref<i8>
      cf.br ^done
    ^done:
      simulation.return
    }

// Nothing bounds a 32-bit input: both tests stay.
// CHECK-LABEL: simulation.func private @input(
// CHECK-DAG: arith.cmpi sge
// CHECK-DAG: arith.cmpi sle
// CHECK: simulation.return
    simulation.func private @input(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %y: !simulation.ref<i32> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %d: !simulation.ref<i8> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %in: !simulation.ref<i32> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}) <{entry_kind = 4 : i32, code_unit_id = 4 : i64}> {
      %z = arith.constant 0 : i66
      %last = arith.constant 24 : i66
      %v = simulation.ref.load %d : !simulation.ref<i8> -> i8
      %k = simulation.ref.load %in : !simulation.ref<i32> -> i32
      %low = arith.extsi %k : i32 to i66
      %ge = arith.cmpi sge, %low, %z : i66
      %le = arith.cmpi sle, %low, %last : i66
      %both = arith.andi %ge, %le : i1
      cf.cond_br %both, ^whole, ^done
    ^whole:
      %r = simulation.ref.dyn_extract %y from %low : (!simulation.ref<i32>, i66) -> !simulation.ref<i8>
      simulation.ref.store %v to %r : i8, !simulation.ref<i8>
      cf.br ^done
    ^done:
      simulation.return
    }
  }
}
