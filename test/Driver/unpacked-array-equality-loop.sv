// RUN: talos -O3 -emit-sim %s | FileCheck %s --check-prefix=IR
// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// IEEE 1800-2023 7.4.6, 11.4.5. Plain-integral fixed arrays lower to
// simulation.array.compare (vectorized in native code); non-integral element
// arrays retain the early-exit element loop.
// IR: simulation.array.compare case_eq
// IR: simulation.array.compare eq
// IR: simulation.ref.array_element
// IR: simulation.ref.array_element
// IR: simulation.string.compare
// IR: cf.cond_br

module top;
  logic x[128:0], y[-3:125];
  string sx[100], sy[100];
  logic [2:0] px[40], py[-1:38];
  initial begin
    #1 $display("%b %b", x === y, x == y);
    x[0] = 1'bz;
    $display("%b", x !== y);
    y[125] = 1'bz;
    $display("%b", x === y);
    x[111] = 0;
    y[14] = 1;
    $display("%b %b", x === y, x == y);
    sx[11] = "ok";
    sy[11] = "ok";
    $display("%b", sx == sy);
    sy[3] = "diff";
    $display("%b", sx == sy);
    // The bits between the elements take no part. x and z differ.
    py[30] = 3'bxzx;
    $display("%b %b", px === py, px == py);
    px[31] = 3'bxzx;
    $display("%b", px === py);
    px[39] = 3'd4;
    py[38] = 3'd5;
    $display("%b %b", px === py, px == py);
  end
endmodule

// CHECK:      1 x
// CHECK-NEXT: 1
// CHECK-NEXT: 1
// CHECK-NEXT: 0 0
// CHECK-NEXT: 1
// CHECK-NEXT: 0
// CHECK-NEXT: 0 x
// CHECK-NEXT: 1
// CHECK-NEXT: 0 0
