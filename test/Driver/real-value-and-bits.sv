// RUN: talos -O0 %s -o %t.o0 && %t.o0 | FileCheck %s
// RUN: talos -O3 %s -o %t.o3 && %t.o3 | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// A change of sign at zero changes the conversion but leaves the real
// event expression equal (IEEE 1800-2023 6.12, 9.4.2, 20.5).
module top;
  class C;
    real x;
  endclass
  C h = new;
  typedef struct { real x; int tag; } S;
  S s;
  real q;
  wire [63:0] mirror = $realtobits(q);
  bit [63:0] star, comb;
  int values, bits, fields, objects, object_bits;

  always @* star = $realtobits(q);
  always_comb comb = $realtobits(q);
  always @(q) values++;
  always @($realtobits(q)) bits++;
  always @($realtobits(s.x)) fields++;
  initial begin #1; forever @(h.x) objects++; end
  initial begin #1; forever @($realtobits(h.x)) object_bits++; end

  initial begin
    #2 q <= -0.0; s <= '{-0.0, 0}; h.x <= -0.0;
    #1 $display("%h %h %h %0d %0d %0d %0d %0d",
                mirror, star, comb, values, bits, fields, objects, object_bits);
    q = 0.0; h.x = 0.0;
    #1 $display("%h %h %h %0d %0d %0d %0d",
                mirror, star, comb, values, bits, objects, object_bits);
    q = 1.0; q = -0.0;
    #1 $display("pulse %0d", values);
  end
endmodule

// CHECK: 8000000000000000 8000000000000000 8000000000000000 0 1 1 0 1
// CHECK-NEXT: 0000000000000000 0000000000000000 0000000000000000 0 2 0 2
// CHECK-NEXT: pulse 1
