// RUN: talos -O3 --compile-threads=1 --mlir-timing %s -o %t 2>&1 | FileCheck %s
// RUN: %t | FileCheck %s --check-prefix=OUT

// The first and the last operand of the OR are one word that is nine levels
// deep. The plan of the whole word passes the limit of 4,096 operations only
// when the second one reuses the plan of the first. The word is then built in
// halves, which examines more lanes than the 6,521 of the whole word.
// CHECK: talos coalesce-drivers: candidates=704 merged=704 runs=1 lane-sets=8505
// OUT: 3
`define D6 d[i], d[i], d[i], d[i], d[i], d[i]
module top;
  bit [63:0] a, b, d;
  bit [703:0] y;
  initial @(y);
  for (genvar i = 0; i < 64; i++) begin
    assign y[i] = a[i] | b[i];
    for (genvar j = 64 + i; j < 640; j += 64)
      assign y[j] = (a[i] ^ y[j-64]) & y[j-64];
    assign y[640+i] = |{y[576+i], `D6, `D6, `D6, `D6, `D6, `D6, `D6, `D6, `D6,
                        y[576+i]};
  end
  initial begin
    #1 a = 12;
    b = 15;
    #1 $display("%0h", y[703:640]);
  end
endmodule
