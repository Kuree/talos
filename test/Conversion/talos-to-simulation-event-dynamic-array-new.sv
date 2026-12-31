// RUN: talos -emit-sim %s -o - | FileCheck %s

// IEEE 1800-2023 7.5.1, Table 6-7: new[] without an initializer gives each
// element the default value of its type, a new event for an event element.
// The lowering writes a created event into every element of the new array,
// bounded by the size the array got.

module top;
  event d[];
  initial begin
    d = new[2];
    -> d[1];
  end
endmodule

// CHECK: %[[ZERO:.*]] = arith.constant 0 : i64
// CHECK: %[[ARRAY:.*]] = simulation.container.create
// CHECK-NEXT: %[[SIZE:.*]] = simulation.container.size %[[ARRAY]]
// CHECK-NEXT: cf.br ^[[HEADER:.*]](%[[ZERO]] : i64)
// CHECK: ^[[HEADER]](%[[INDEX:.*]]: i64):
// CHECK-NEXT: %[[MORE:.*]] = arith.cmpi ult, %[[INDEX]], %[[SIZE]] : i64
// CHECK-NEXT: cf.cond_br %[[MORE]], ^[[BODY:bb[0-9]+]], ^[[EXIT:bb[0-9]+]]
// CHECK: ^[[BODY]]:
// CHECK-NEXT: %[[EVENT:.*]] = simulation.event.create
// CHECK-NEXT: simulation.container.write %[[ARRAY]], %[[INDEX]], %[[EVENT]]
// CHECK: ^[[EXIT]]:
// CHECK-NOT: simulation.container.clone
// CHECK: simulation.container.read %[[ARRAY]]
