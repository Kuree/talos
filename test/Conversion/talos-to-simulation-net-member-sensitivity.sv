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
  // A 2-state member of a 4-state struct lies in four-state bits (7.2.1).
  typedef struct packed {
    bit a;
    bit [1:0] b;
    logic c;
  } mixed_t;
  wire pair_t n;
  wire word_t u;
  wire mixed_t m;
  int c1, c2, c3;
  function void count1(logic value); c1++; endfunction
  function void count2(logic [1:0] value); c2++; endfunction
  function void count3(bit [1:0] value); c3++; endfunction
  always_comb count1(n.a);
  always_comb count2(u.p.l);
  always_comb count3(m.b);
endmodule

// CHECK-LABEL: simulation.func private @unit_3(
// CHECK: %[[A:.*]] = simulation.net.extract %arg1 from 1 : {{.*}} -> !simulation.net<!simulation.logic<1>>
// CHECK: simulation.suspend.change %[[A]] to

// CHECK-LABEL: simulation.func private @unit_4(
// CHECK: %[[L:.*]] = simulation.net.extract %arg1 from 0 : {{.*}} -> !simulation.net<!simulation.packed_array<1 : 0 x !simulation.logic<1>>>
// CHECK: simulation.suspend.change %[[L]] to

// X and Z read as zero through b. Compare after that conversion (7.2.1).
// CHECK-LABEL: simulation.func private @unit_5.$changed_argument(
// CHECK: %[[RAW:.*]] = simulation.net.read %arg1 : !simulation.net<!simulation.logic<2>> -> !simulation.logic<2>
// CHECK: %[[BITS:.*]] = simulation.logic.to_bits %[[RAW]] : !simulation.logic<2> -> i2
// CHECK: simulation.return %[[BITS]] : i2

// CHECK-LABEL: simulation.func private @unit_5(
// CHECK: %[[B:.*]] = simulation.net.extract %arg1 from 1 : {{.*}} -> !simulation.net<!simulation.logic<2>>
// CHECK: %[[R:.*]] = simulation.net.read %[[B]] : !simulation.net<!simulation.logic<2>> -> !simulation.logic<2>
// CHECK: %[[V:.*]] = simulation.logic.to_bits %[[R]] : !simulation.logic<2> -> i2
// CHECK: simulation.packed.unflatten %[[V]] : (i2) -> !simulation.packed_array<1 : 0 x i1>
// CHECK: %[[NOW:.*]] = simulation.net.read %[[B]] : !simulation.net<!simulation.logic<2>> -> !simulation.logic<2>
// CHECK: %[[INITIAL:.*]] = simulation.logic.to_bits %[[NOW]] : !simulation.logic<2> -> i2
// CHECK: %[[OBS:.*]] = simulation.observer.bind @unit_5.$changed_argument values(%[[B]], %[[B]] :
// CHECK: simulation.suspend.observe %[[OBS]], %[[INITIAL]] conditions 0 edges [0] indices [-1]
