// RUN: talos -O1 --execution-tier=bytecode %s -o %t
// RUN: %t | FileCheck %s

// A ref argument reaches a member of a tagged union that follows a nested
// union whose width is not a whole number of bytes (IEEE 1800-2023 7.3.2,
// 13.5.2).
module top;
  typedef struct { bit [3:0] a; logic [3:0] b; } struct_t;
  typedef union tagged { void V; int I; } inner_t;
  typedef union { logic [4:0] l; bit [2:0] b; } shared_t;
  typedef union tagged {
    inner_t T;
    struct_t S;
    shared_t U;
    bit [4:0] m;
    inner_t W;
  } outer_t;
  class holder; outer_t u; endclass

  function automatic void write_struct(ref outer_t t); t.S.a = 9; endfunction
  function automatic void write_bits(ref outer_t t); t.m = 19; endfunction
  function automatic void write_shared(ref outer_t t); t.U.b = 6; endfunction
  function automatic void write_inner(ref outer_t t); t.W.I = 7; endfunction

  outer_t u;
  shared_t shared;
  holder h = new;
  initial begin
    // CHECK: '{S:'{a:9, b:2}}
    u = tagged S '{1, 2};
    write_struct(u);
    $display("%p", u);
    // CHECK-NEXT: '{m:19}
    u = tagged m 1;
    write_bits(u);
    $display("%p", u);
    // CHECK-NEXT: 1x110
    shared.l = 5'b1x0z1;
    u = tagged U shared;
    write_shared(u);
    $display("%b", u.U.l);
    // CHECK-NEXT: '{W:'{I:7}}
    u = tagged W tagged I 3;
    write_inner(u);
    $display("%p", u);
    // CHECK-NEXT: '{S:'{a:9, b:2}}
    h.u = tagged S '{1, 2};
    write_struct(h.u);
    $display("%p", h.u);
  end
endmodule
