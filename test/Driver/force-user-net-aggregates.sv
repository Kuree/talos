// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t && %t | FileCheck %s

module top;
  typedef struct packed { logic [68:0] hi; logic [17:0] lo; } S;
  typedef union packed { bit [151:0] v; bit [1:0][75:0] a; } U;
  typedef logic [1:0][19:0] P;
  typedef bit [16:0] A[2];
  typedef union { bit [73:0] v; int n; } R;
  nettype S TS;
  nettype U TU;
  nettype P TP;
  nettype A TA;
  nettype R TR;
  TS s;
  TU u;
  TP p;
  TA a;
  TR r;
  R source, other;
  assign s = '0;
  assign u = '0;
  assign p = '0;
  assign a = '{0, 0};
  assign r = source;
  initial begin
    source.v = 0;
    other.v = 3;
    #1 force s = '1;
    force u = '1;
    force p = '1;
    force a = '{1, 1};
    force r = other;
    // CHECK: 1 1 1 1 3
    #1 $display("%b %b %b %0d %0d", s.hi[68], u.v[151], p[1][12], a[1], r.v);
    release s;
    release u;
    release p;
    release a;
    release r;
    // CHECK-NEXT: 0 0 0 0 0
    $display("%b %b %b %0d %0d", s.hi[68], u.v[151], p[1][12], a[1], r.v);
  end
endmodule
