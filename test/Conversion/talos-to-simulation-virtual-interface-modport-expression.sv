// RUN: talos -O0 -emit-sim %s -o - | FileCheck %s

// IEEE 1800-2023 25.5.4, 25.9: a port of a modport denotes its expression, also
// through a virtual interface and where the interface has another item with the
// name of the port. A parameter is a value, not an item of the instance.
interface bus #(parameter int WIDTH = 5);
  int a, b;
  bit [7:0] data;
  modport reader(input .a(b), .width(WIDTH), .high(data[7:4]));
  modport writer(output .a(b), .pair({a, data}));
endinterface

module top;
  bus only();
  virtual bus.reader r;
  virtual bus.writer w;
  int value, width;
  bit [3:0] high;
  initial value = r.a;
  initial w.a = 6;
  initial high = r.high;
  initial w.pair = 40'h1234;
  initial width = r.width;
  initial @(r.a) value = 0;
endmodule

// CHECK-DAG: simulation.storage.decl [[A:[0-9]+]] in {{.*}}hierarchy "top.only.a"
// CHECK-DAG: simulation.storage.decl [[B:[0-9]+]] in {{.*}}hierarchy "top.only.b"
// CHECK-DAG: simulation.storage.decl [[DATA:[0-9]+]] in {{.*}}hierarchy "top.only.data"

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK: %[[SOURCE:.*]] = simulation.context.storage %arg0{{\[}}[[B]]{{\]}}
// CHECK: %[[VALUE:.*]] = simulation.ref.load %[[SOURCE]]
// CHECK: simulation.ref.store %[[VALUE]] to %arg2

// CHECK-LABEL: simulation.func private @unit_1(
// CHECK: %[[TARGET:.*]] = simulation.context.storage %arg0{{\[}}[[B]]{{\]}}
// CHECK: simulation.ref.store %{{.*}} to %[[TARGET]]

// CHECK-LABEL: simulation.func private @unit_2(
// CHECK: %[[SOURCE:.*]] = simulation.context.storage %arg0{{\[}}[[DATA]]{{\]}}
// CHECK: simulation.ref.load %[[SOURCE]]

// CHECK-LABEL: simulation.func private @unit_3(
// CHECK-DAG: %[[LOW:.*]] = simulation.context.storage %arg0{{\[}}[[DATA]]{{\]}}
// CHECK-DAG: %[[HIGH:.*]] = simulation.context.storage %arg0{{\[}}[[A]]{{\]}}
// CHECK: simulation.ref.store %{{.*}} to %[[HIGH]]
// CHECK: simulation.ref.store %{{.*}} to %[[LOW]]

// CHECK-LABEL: simulation.func private @unit_4(
// CHECK: %[[H:.*]] = simulation.ref.load %arg1
// CHECK: %[[NULL:.*]] = simulation.virtual_interface.equal %[[H]],
// CHECK: cf.cond_br %[[NULL]], ^[[BAD:bb[0-9]+]], ^[[OK:bb[0-9]+]]
// CHECK: ^[[OK]]:
// CHECK: simulation.ref.store %c5_i32{{.*}} to %arg2
// CHECK: ^[[BAD]]:
// CHECK: simulation.fatal

// CHECK-LABEL: simulation.func private @unit_5(
// CHECK: %[[WATCHED:.*]] = simulation.context.storage %arg0{{\[}}[[B]]{{\]}}
// CHECK: simulation.suspend.change %[[WATCHED]] to
