// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O0 %s -o %t.o0 && %t.o0 | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s
// RUN: talos -O3 --debug-check-wakeups %s -o %t.chk && %t.chk | FileCheck %s

module pass(input var real x, output var real y);
  assign y = x;
endmodule

class Box;
  real q;
endclass

module top;
  typedef union { real r; longint i; } U;

  real q, routed;
  pass p(q, routed);
  wire [63:0] routed_bits = $realtobits(routed);

  function automatic bit [63:0] read_bits(real v);
    return $realtobits(v);
  endfunction

  int n_star, n_comb, n_latch;
  bit [63:0] b_star, b_comb, b_latch, b_fn;
  always @* if (q == 0.0) n_star++;
  always_comb if (q == 0.0) n_comb++;
  always_latch if (q == 0.0) n_latch++;
  always @* b_star = $realtobits(q);
  always_comb b_comb = $realtobits(q);
  always_latch b_latch = $realtobits(q);
  always_comb b_fn = read_bits(q);

  U u;
  int u_num, u_int_ev, u_int_star;
  always @(u.r) u_num++;
  always @(u.i) u_int_ev++;
  always @* if (u.i != 0) u_int_star++;

  Box box = new;
  int c_num;
  bit [63:0] c_bits;
  always @(box.q) if (box.q == 0.0) c_num++;
  always @($realtobits(box.q)) c_bits = $realtobits(box.q);

  initial begin
    #1 q = -0.0; u.r = -0.0; box.q = -0.0;
    #1 $display("%0d %0d %0d %h %h %h %h %h %0d %0d %0d %0d %h",
                n_star, n_comb, n_latch, b_star, b_comb, b_latch, b_fn,
                routed_bits, u_num, u_int_ev, u_int_star, c_num, c_bits);
    q <= 0.0; u.r <= 0.0; box.q <= 0.0;
    #1 $display("%0d %0d %0d %h %h %h %h %h %0d %0d %0d %0d %h",
                n_star, n_comb, n_latch, b_star, b_comb, b_latch, b_fn,
                routed_bits, u_num, u_int_ev, u_int_star, c_num, c_bits);
    q = 2.0;
    #1 q = 0.0;
    #1 q = -0.0;
    #1 $display("%0d %0d %0d %h %h", n_star, n_comb, n_latch, b_star, routed_bits);
  end
endmodule

// CHECK: 1 2 2 8000000000000000 8000000000000000 8000000000000000 8000000000000000 8000000000000000 1 1 1 1 8000000000000000
// CHECK-NEXT: 2 3 3 0000000000000000 0000000000000000 0000000000000000 0000000000000000 0000000000000000 2 2 1 2 0000000000000000
// CHECK-NEXT: 4 5 5 8000000000000000 8000000000000000
