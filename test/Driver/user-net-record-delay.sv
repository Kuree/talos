// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

module top;
  typedef struct {
    real r;
    shortreal f;
    bit [135:0] n = 7;
    logic [19:0] v;
  } record_t;
  nettype record_t T;
  T w;
  record_t src;
  assign #2 w = src;
  initial begin
    src.r = -0.0;
    src.n = 8;
    // CHECK: 0000000000000000 00000000 7 xxxxx
    #1 $display("%h %h %0d %h", $realtobits(w.r), $shortrealtobits(w.f), w.n, w.v);
    // CHECK: 8000000000000000 8
    #2 $display("%h %0d", $realtobits(w.r), w.n);
  end
endmodule
