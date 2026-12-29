// RUN: talos -O0 %s -o %t.o0
// RUN: %t.o0 | FileCheck %s
// RUN: talos -O3 %s -o %t.o3
// RUN: %t.o3 | FileCheck %s
// RUN: talos -O1 --native-scheduler=generic %s -o %t.generic
// RUN: %t.generic | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bytecode
// RUN: %t.bytecode | FileCheck %s

// IEEE 1800-2023 28.8, 28.12.1, 28.13, 28.16: nets with different delays that
// one drive reaches on separate one-way paths hold different values for a time.
// Switches from them to one net give it one drive each, with its own strength.
module top;
  logic pulse = 0, d = 0;
  bit on;

  // The pulse passes the fast net only. The slow net still drives a strong 0.
  wire from_pulse, held;
  wire #4 fast;
  wire #12 slow;
  assign from_pulse = pulse;
  nmos (fast, from_pulse, 1'b1);
  nmos (slow, from_pulse, 1'b1);
  rnmos (held, fast, on);
  nmos (held, slow, on);
  pulldown (held);

  // Two strong paths, and a resistive one against a strong one.
  wire from_d, equal, weaker;
  wire #2 a;
  wire #8 b;
  assign from_d = d;
  nmos (a, from_d, 1'b1);
  nmos (b, from_d, 1'b1);
  nmos (equal, a, 1'b1);
  nmos (equal, b, 1'b1);
  rnmos (weaker, a, 1'b1);
  nmos (weaker, b, 1'b1);

  // Two nets of a ring that drive a net outside of it.
  wire #2 p;
  wire #3 q;
  wire outside;
  assign p = d;
  tran (p, q);
  nmos (outside, p, 1'b1);
  nmos (outside, q, 1'b1);

  initial begin
    #30;
    // CHECK: 000 0000 000
    $display("%b%b%b %b%b%b%b %b%b%b", fast, slow, held, a, b, equal, weaker, p,
             q, outside);
    pulse = 1;
    d = 1;
    #4;
    // CHECK-NEXT: 10x0 10x
    $display("%b%b%b%b %b%b%b", a, b, equal, weaker, p, q, outside);
    #2 pulse = 1'bz;
    #1 on = 1;
    // CHECK-NEXT: 100
    #2 $display("%b%b%b", fast, slow, held);
    // CHECK-NEXT: 1111 111
    #2 $display("%b%b%b%b %b%b%b", a, b, equal, weaker, p, q, outside);
    // CHECK-NEXT: zz0
    #30 $display("%b%b%b", fast, slow, held);
  end
endmodule
