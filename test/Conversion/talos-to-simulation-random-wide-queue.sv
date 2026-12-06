// RUN: talos --std=1800-2023 -emit-talos %s -o - | talos-opt '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// A queue may randomize integral elements wider than one RNG word, both
// when constrained and when unconstrained (lrm-2023.txt:34395–34405,35141–35157).
module top;
  class C;
    rand bit [79:0] values[$];
    rand bit [79:0] free_values[$] = '{0};
    constraint rules {
      values.size() == 2;
      foreach (values[i]) values[i] == 80'h1_2345_6789_abcd_ef00 + i;
    }
  endclass

  C c = new;
  initial void'(c.randomize());
endmodule

// CHECK: simulation.random.solve_wide
// CHECK: simulation.container.write {{.*}} : (!simulation.queue<!simulation.packed_array<79 : 0 x i1>
// CHECK: %[[LOW:.*]] = arith.extui {{.*}} : i64 to i80
// CHECK: %[[HIGH:.*]] = arith.extui {{.*}} : i16 to i80
// CHECK: %[[SHIFT:.*]] = arith.constant {{.*}}64 : i80
// CHECK-NEXT: %[[TOP:.*]] = arith.shli %[[HIGH]], %[[SHIFT]] : i80
// CHECK-NEXT: %[[BITS:.*]] = arith.ori %[[LOW]], %[[TOP]] : i80
// CHECK-NEXT: %[[ELEMENT:.*]] = simulation.packed.unflatten %[[BITS]]
// CHECK-NEXT: simulation.container.write {{.*}}, %[[ELEMENT]] :
