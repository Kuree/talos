// RUN: not talos -emit-sim %s -o - 2>&1 | FileCheck %s

// IEEE 1800-2023 21.2.1.4: %v shows the strength of a scalar net.
module top;
  wire [3:0] w;
  assign w = 4'b1010;
  // CHECK: monitor-vector-strength-error.sv{{"?}}:[[#@LINE+1]]:26{{\)?}}: error: '%v' needs a single bit of a net
  initial $monitor("%v", w);
endmodule
