// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t && %t | FileCheck %s

module top;
  typedef struct { real r; logic [129:0] q[$]; } entry_t;
  entry_t a[2];
  int hits;
  int j = 1;
  always @* if ($time && a[1].q.size()) hits++;
  initial begin
    a[1].q = {130'd3};
    #1 a[j] = a[1];
    #1 a[1].q = a[1].q;
    #1 a = a;
    #1 a[1:1] = a[1:1];
    #1 a[1].q[0] = 130'd4;
    // CHECK: 1 4
    #1 $display("%0d %0d", hits, a[1].q[0]);
  end
endmodule
