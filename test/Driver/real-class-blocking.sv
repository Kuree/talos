// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

module top;
  typedef struct { int id; real x; } sample_t;
  class C;
    sample_t s;
    real x;
  endclass
  C h = new;
  int count, fields, bits;
  real nan = $bitstoreal(64'h7ff8000000000005);
  initial begin #1; forever @(h.x) count++; end
  initial begin #1; forever @(h.s.x) fields++; end
  initial begin #1; forever @($realtobits(h.x)) bits++; end
  initial begin
    #2 h.x = -0.0; h.s = '{0, -0.0};
    #1 $display("%0d %0d %0d", count, fields, bits);
    repeat (2) begin
      h.x = nan; h.s = '{0, nan};
      #1 $display("%0d %0d %0d", count, fields, bits);
    end
  end
endmodule

// CHECK: 1 1 1
// CHECK-NEXT: 2 2 2
// CHECK-NEXT: 2 2 2
