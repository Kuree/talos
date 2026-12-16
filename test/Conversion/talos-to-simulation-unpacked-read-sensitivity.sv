// RUN: talos -emit-sim %s -o - | FileCheck %s

// IEEE 1800-2023 9.2.2.2.1, 11.5.3: the implicit sensitivity of always_comb
// is the longest static prefix of what it reads. A process that reads but
// does not write an unpacked array or struct watches the part it reads, not
// the whole variable, so a change of another element or field does not wake
// it.

module top;
  typedef struct {
    logic [3:0] a;
    logic [3:0] b;
  } s_t;
  logic [3:0] m[3];
  s_t s;
  int n, k;
  function void count_m(logic value); n++; endfunction
  function void count_s(logic value); k++; endfunction
  always_comb count_m(m[1][0]);
  always_comb count_s(s.b[2]);
endmodule

// CHECK-LABEL: simulation.func private @unit_2(
// CHECK: %[[ELEMENT:.*]] = simulation.ref.subelement %arg1{{\[}}[1]]
// CHECK-NEXT: %[[BIT:.*]] = simulation.ref.extract %[[ELEMENT]] from 0
// CHECK-NEXT: simulation.suspend.change %[[BIT]] to

// CHECK-LABEL: simulation.func private @unit_3(
// CHECK: %[[FIELD:.*]] = simulation.ref.subelement %arg1{{\[}}[1]]
// CHECK-NEXT: %[[FIELD_BIT:.*]] = simulation.ref.extract %[[FIELD]] from 2
// CHECK-NEXT: simulation.suspend.change %[[FIELD_BIT]] to
