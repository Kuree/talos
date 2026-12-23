// RUN: talos -O3 --execution-tier=native %s -o %t
// RUN: %t | FileCheck %s

// A skew names the other edge of a clock that is an element or member of an
// unpacked variable or net (IEEE 1800-2023 14.3, 14.4). It samples and drives
// as with a plain clock, where the compiler refused it.
interface bus(input logic d);
  typedef struct { int k; logic [3:0] c[2:3]; } state_t;
  state_t s;
  bit plain;
  logic o = 0, p = 0;
  wire w[2];
  assign w[1] = plain;
  assign w[0] = ~plain;
  clocking member @(posedge s.c[3][2]);
    input negedge d;
    output negedge o;
  endclocking
  clocking signal @(posedge plain);
    input negedge d;
    output negedge p;
  endclocking
  clocking net @(posedge w[1]);
    input negedge d;
  endclocking
endinterface

module top;
  logic d = 0;
  bus b(d);
  virtual bus v = b;
  always #3 d = ~d;
  initial begin
    b.s.c[2] = 0;
    b.s.c[3] = 0;
    forever begin
      #5 b.s.c[3][2] = ~b.s.c[3][2];
      b.s.c[2] = ~b.s.c[2];
      b.plain = ~b.plain;
    end
  end
  always @(b.member)
    #0 $display("%0t %b %b %b %b", $time, b.signal.d, b.member.d, v.member.d,
                b.net.d);
  always @(b.o or b.p) $display("%0t o %b p %b", $time, b.o, b.p);
  // CHECK: 15 1 1 1 1
  // CHECK-NEXT: 20 o 1 p 1
  // CHECK-NEXT: 25 0 0 0 0
  // CHECK-NEXT: 35 0 0 0 0
  // CHECK-NEXT: 40 o 0 p 0
  // CHECK-NEXT: 45 1 1 1 1
  initial begin
    #7 b.member.o <= 1;
    b.signal.p <= 1;
    #20 v.member.o <= 0;
    v.signal.p <= 0;
    #20 $finish(0);
  end
endmodule
