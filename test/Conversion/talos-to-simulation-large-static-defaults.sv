// RUN: talos -emit-sim %s -o - | FileCheck %s

// IEEE 1800-2023 6.17 and 7.2.2: each event of a static array starts as its
// own synchronization object, and each string member as its declared
// default. A small array gets them one store at a time in the root
// initializer. A large array gets them from a loop over its declared range,
// in a helper function that the root initializer calls, so the code does not
// grow with the array and every spawn stays in the root's single block.

typedef struct { string s = "dflt"; int n; } item_t;

module top;
  event few[4];
  event big[99:0];
  item_t items[100];
  initial begin
    -> few[0];
    -> big[0];
    $display("%s", items[3].s);
  end
endmodule

// CHECK-LABEL: simulation.func private @__talos_root.$storage_defaults.1(
// CHECK-DAG: %[[FIRST:.*]] = arith.constant 0 : i64
// CHECK-DAG: %[[BIG:.*]] = simulation.context.storage %arg0[1] : !simulation.ref<!simulation.unpacked_array<99 : 0 x !simulation.event>>
// CHECK: cf.br ^[[HEAD:.*]](%[[FIRST]] : i64)
// CHECK: ^[[HEAD]](%[[INDEX:.*]]: i64):
// CHECK: %[[LAST:.*]] = arith.constant {{.*}}99 : i64
// CHECK: %[[MORE:.*]] = arith.cmpi sle, %[[INDEX]], %[[LAST]] : i64
// CHECK: cf.cond_br %[[MORE]], ^[[BODY:.*]], ^[[EXIT:[^ ]*]]
// CHECK: ^[[BODY]]:
// CHECK: %[[SLOT:.*]] = simulation.ref.array_element %[[BIG]][%[[INDEX]]]
// CHECK: %[[EVENT:.*]] = simulation.event.create
// CHECK: simulation.ref.store %[[EVENT]] to %[[SLOT]]
// CHECK: arith.addi %[[INDEX]]
// CHECK: ^[[EXIT]]:
// CHECK-NEXT: simulation.return

// CHECK-LABEL: simulation.func private @__talos_root.$storage_defaults.2(
// CHECK: %[[ITEMS:.*]] = simulation.context.storage %arg0[2]
// CHECK: simulation.ref.array_element %[[ITEMS]][%{{.*}}]
// CHECK: simulation.string.literal "dflt"
// CHECK-NOT: simulation.string.literal
// CHECK: simulation.return

// CHECK-LABEL: simulation.func @__talos_root(
// CHECK-COUNT-4: simulation.event.create
// CHECK-NOT: simulation.event.create
// CHECK: simulation.call @__talos_root.$storage_defaults.1(%arg0)
// CHECK-NEXT: simulation.call @__talos_root.$storage_defaults.2(%arg0)
// CHECK-NOT: ^bb
// CHECK: simulation.spawn @unit_0(
// CHECK-NEXT: simulation.return
