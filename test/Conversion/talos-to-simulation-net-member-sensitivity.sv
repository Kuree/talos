// RUN: talos -emit-sim %s -o - | FileCheck %s

// IEEE 1800-2023 9.2.2.2.1, 11.5.3: the implicit sensitivity of always_comb
// is the longest static prefix of what it reads. A chain of constant member
// selects of a net names one part of it, so the process watches a view of
// that part, not the whole net.

module top;
  typedef struct packed {
    logic a, b;
  } pair_t;
  typedef union packed {
    logic [3:0] w;
    struct packed {
      logic [1:0] h, l;
    } p;
  } word_t;
  wire pair_t n;
  wire word_t u;
  int c1, c2;
  function void count1(logic value); c1++; endfunction
  function void count2(logic [1:0] value); c2++; endfunction
  always_comb count1(n.a);
  always_comb count2(u.p.l);
endmodule

// CHECK-LABEL: simulation.func private @unit_2(
// CHECK: %[[A:.*]] = simulation.net.extract %arg1 from 1 : {{.*}} -> !simulation.net<!simulation.logic<1>>
// CHECK: simulation.suspend.change %[[A]] to

// CHECK-LABEL: simulation.func private @unit_3(
// CHECK: %[[L:.*]] = simulation.net.extract %arg1 from 0 : {{.*}} -> !simulation.net<!simulation.packed_array<1 : 0 x !simulation.logic<1>>>
// CHECK: simulation.suspend.change %[[L]] to
