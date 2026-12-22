// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 -Wno-multiple-always-assigns %s -o %t/native
// RUN: %t/native | FileCheck %s

// A combinational process keeps a private copy of the variables it writes. An
// index that is out of range or X reads X from the copy too, also once every
// variable that the process reads is known (IEEE 1800-2023 7.4.5).
module top;
  typedef struct { logic [20:0] a; bit [6:0] b; } inner_t;
  typedef struct { inner_t a; logic [5:5][7:0] b; logic [64:0] c; } middle_t;
  typedef struct { logic [11:0] a; logic [11:0] b [0:2]; middle_t c; } outer_t;
  integer index = 3;
  int step;
  outer_t in;
  outer_t out;
  function automatic bit setup();
    in.b[1] = 12'h912;
    in.c.a.a = 21'h0a8e74;
    in.c.b = 8'h62;
    return 1;
  endfunction
  bit ready = setup();
  function automatic void dump();
    $write("%b\n", out.b[0]);
  endfunction
  always_comb begin
    automatic outer_t copy;
    copy = in;
    out = in;
    out.a[0] = 4'(out.b[2]) | 4'(copy.b[1]);
    if (3'(out.a[0]) & 3'(out.b[index][7 -: 2])) out = out;
    in.b[0] = 12'(copy.c.b[5]) & 12'(out.b[index]);
  end
  // The process stores its result in the variable it copies next time.
  initial begin
    // CHECK: start 0 xxxxxxxxxxxx
    #1; $write("start %0d ", step); dump();
    // CHECK-NEXT: out of range 0 00000xx000x0
    in.b[2] = 12'h62e; #1; $write("out of range %0d ", step); dump();
    // CHECK-NEXT: unknown 0 00000xx000x0
    index = 'x; #1; $write("unknown %0d ", step); dump();
    // CHECK-NEXT: unknown 0 00000xx000x0
    index = 1; #1; $write("unknown %0d ", step); dump();
    // CHECK-NEXT: valid 0 000000000010
    in.a = 12'hab9; #1; $write("valid %0d ", step); dump();
    // CHECK-NEXT: valid 0 000000000010
    in.c.c = 65'h160d5925480c81374; #1; $write("valid %0d ", step); dump();
    // CHECK-NEXT: valid 0 000000000010
    index = 3; #1; $write("valid %0d ", step); dump();
    // CHECK-NEXT: out of range, all known 0 00000xx000x0
    index = 0; #1; $write("out of range, all known %0d ", step); dump();
  end
endmodule
