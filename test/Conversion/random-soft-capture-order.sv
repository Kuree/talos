// RUN: talos --std=1800-2023 -emit-talos %s -o %t.talos.mlir
// RUN: talos-opt %t.talos.mlir '--lower-talos-to-sim=opt-level=0 vpi=off' --mlir-disable-threading -o %t.first
// RUN: talos-opt %t.talos.mlir '--lower-talos-to-sim=opt-level=0 vpi=off' --mlir-disable-threading -o %t.second
// RUN: diff %t.first %t.second
// RUN: FileCheck %s --input-file=%t.first

// IEEE 1800-2023 18.5.13.1–2 (lrm-2023.txt:35827–35830,35930–35933).
// The ordinary solve needs no disable captures. For a state-selected
// disable, capture each element's mask predicate in declaration order.
// CHECK-LABEL: simulation.func private @unit_1(
// CHECK-COUNT-2: simulation.random.solve {{.*}} captures()
// CHECK: [[LAST_MASK:%[a-z0-9_]+]] = arith.constant {simulation.rematerialized} 15 : i64
// CHECK: [[LAST_SELECT:%[0-9]+]] = arith.select {{%[0-9]+}}, [[LAST_MASK]], %c0_i64{{[0-9_]*}} : i64
// CHECK-NEXT: [[SELECTED:%[0-9]+]] = arith.ori {{%[0-9]+}}, [[LAST_SELECT]] : i64
// CHECK-NEXT: [[MASK0:%[a-z0-9_]+]] = arith.constant {simulation.rematerialized} 61440 : i64
// CHECK-NEXT: [[BITS0:%[0-9]+]] = arith.andi [[SELECTED]], [[MASK0]] : i64
// CHECK: [[DISABLED0:%[0-9]+]] = arith.cmpi ne, [[BITS0]], %c0_i64{{[0-9_]*}} : i64
// CHECK-NEXT: [[CAP0:%[0-9]+]] = arith.extui [[DISABLED0]] : i1 to i64
// CHECK-NEXT: [[MASK1:%[a-z0-9_]+]] = arith.constant {simulation.rematerialized} 3840 : i64
// CHECK-NEXT: [[BITS1:%[0-9]+]] = arith.andi [[SELECTED]], [[MASK1]] : i64
// CHECK: [[DISABLED1:%[0-9]+]] = arith.cmpi ne, [[BITS1]], %c0_i64{{[0-9_]*}} : i64
// CHECK-NEXT: [[CAP1:%[0-9]+]] = arith.extui [[DISABLED1]] : i1 to i64
// CHECK-NEXT: [[MASK2:%[a-z0-9_]+]] = arith.constant {simulation.rematerialized} 240 : i64
// CHECK-NEXT: [[BITS2:%[0-9]+]] = arith.andi [[SELECTED]], [[MASK2]] : i64
// CHECK: [[DISABLED2:%[0-9]+]] = arith.cmpi ne, [[BITS2]], %c0_i64{{[0-9_]*}} : i64
// CHECK-NEXT: [[CAP2:%[0-9]+]] = arith.extui [[DISABLED2]] : i1 to i64
// CHECK-NEXT: [[MASK3:%[a-z0-9_]+]] = arith.constant {simulation.rematerialized} 15 : i64
// CHECK-NEXT: [[BITS3:%[0-9]+]] = arith.andi [[SELECTED]], [[MASK3]] : i64
// CHECK: [[DISABLED3:%[0-9]+]] = arith.cmpi ne, [[BITS3]], %c0_i64{{[0-9_]*}} : i64
// CHECK-NEXT: [[CAP3:%[0-9]+]] = arith.extui [[DISABLED3]] : i1 to i64
// CHECK: simulation.random.solve {{.*}} captures([[CAP0]], [[CAP1]], [[CAP2]], [[CAP3]])

module top;
  class C;
    rand bit [3:0] item[4];
    int selected;
    constraint defaults {
      foreach (item[i]) soft item[i] == 11;
    }
  endclass

  C c = new;
  initial begin
    if (!c.randomize()) $fatal(1, "defaults failed");
    c.selected = 2;
    if (!c.randomize() with { disable soft item[selected]; })
      $fatal(1, "disable soft failed");
  end
endmodule
