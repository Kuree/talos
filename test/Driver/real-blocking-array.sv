// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

module top;
  typedef struct { shortreal r; logic [7:0] tag; } item_t;
  item_t a[8], b[8];
  int reals, others, bits;
  always @(a[6].r) reals++;
  always @(a[5].r) others++;
  always @($shortrealtobits(a[6].r)) bits++;
  initial begin
    #1 b[6].r = $bitstoshortreal(32'h7fc00001);
    a = b;
    #1 a = b;
    #1 $display("%0d %0d %0d", reals, others, bits);
  end
endmodule
// CHECK: 2 0 1
