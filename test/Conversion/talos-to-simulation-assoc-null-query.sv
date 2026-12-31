// RUN: talos -emit-slang %s | talos-opt --convert-slang-to-talos '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// A never-written associative array is stored as null. Querying one allocates
// no empty array: num() reads the null handle, exists() answers 0 on it, and
// traversal finds nothing. A 4-state key still warns about X or Z on an empty
// array without allocating one (IEEE 1800-2023 7.8.4, 7.8.6).
class pool;
  int by_int[int];
  int by_logic[logic [7:0]];
  function int query_int(int key);
    int k;
    query_int = by_int.num() + by_int.exists(key);
    void'(by_int.first(k));
    void'(by_int.next(k));
  endfunction
  function int query_logic(logic [7:0] key);
    logic [7:0] k;
    query_logic = by_logic.num() + by_logic.exists(key);
    void'(by_logic.first(k));
    void'(by_logic.next(k));
  endfunction
endclass

module top;
  pool p = new;
  initial begin
    void'(p.query_int(1));
    void'(p.query_logic(1));
  end
endmodule

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK-NOT: simulation.assoc.create
// CHECK: %[[INT:[0-9]+]] = simulation.managed.load
// CHECK-NEXT: simulation.container.size %[[INT]]
// CHECK-NOT: simulation.assoc.create
// CHECK: %[[NULL:[0-9]+]] = simulation.managed.is_null %[[INT]]
// CHECK-NEXT: cf.cond_br %[[NULL]], ^bb2(%false : i1), ^bb1
// CHECK: ^bb1:
// CHECK-NEXT: %[[FOUND:[0-9]+]] = simulation.assoc.exists %[[INT]], %arg2
// CHECK-NEXT: cf.br ^bb2(%[[FOUND]] : i1)
// CHECK-NEXT: ^bb2(%[[EXISTS:[0-9]+]]: i1):
// CHECK-NEXT: arith.extui %[[EXISTS]] : i1 to i32
// CHECK-NOT: simulation.assoc.create
// CHECK: simulation.assoc.traverse {{.*}}endpoint = true
// CHECK-NOT: simulation.assoc.create
// CHECK: simulation.assoc.traverse {{.*}}endpoint = false
// CHECK-NOT: simulation.assoc.create
// CHECK-LABEL: simulation.func private @unit_1(
// CHECK-NOT: simulation.assoc.create
// CHECK: simulation.container.size
// CHECK-NOT: simulation.assoc.create
// CHECK: simulation.managed.is_null
// CHECK: simulation.logic.compare case_eq
// CHECK: simulation.assoc.exists
// CHECK-NOT: simulation.assoc.create
// CHECK: simulation.assoc.traverse {{.*}}endpoint = true
// CHECK-NOT: simulation.assoc.create
// CHECK: simulation.logic.compare case_eq
// CHECK: simulation.assoc.traverse {{.*}}endpoint = false
// CHECK-NOT: simulation.assoc.create
