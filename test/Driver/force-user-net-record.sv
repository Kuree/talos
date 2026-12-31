// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t && %t | FileCheck %s

module top;
  typedef struct { real r; int n; logic [139:0] v; } S;
  function automatic S pick(input S d[]);
    return '{d[0].r, d[0].n + 1, d[0].v};
  endfunction
  nettype S T with pick;
  nettype shortreal F;
  T w;
  F f;
  S src = '{-0.0, 4, '0};
  assign w = src;
  assign f = 1.0;
  initial begin
    #1 force w = '{1.0, 7, '0};
    force f = -0.0;
    #1 src = '{2.0, 9, '1};
    // CHECK: 1 7 0 80000000
    #1 $display("%g %0d %b %h", w.r, w.n, w.v[139], $shortrealtobits(f));
    release w;
    release f;
    // CHECK-NEXT: 2 10 1 3f800000
    $display("%g %0d %b %h", w.r, w.n, w.v[139], $shortrealtobits(f));
  end
endmodule
