// RUN: talos -O3 %s -o %t.native && %t.native | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// A source that the continuous assignment never reads can still be
// the most recent path input at the update (30.5.3).
module cell_t(input wire en, d, path_only, output wire y);
  assign y = en & d;
  specify
    (path_only => y) = 7;
    (en *> y) = 4;
  endspecify
endmodule
module top;
  bit en, d, p;
  wire y;
  cell_t dut(en,d,p,y);
  initial begin #10 en=1; #10 p=1; #2 d=1; end
  always @(y) if ($time>10) $display("%0d %b",$time,y);
endmodule
// CHECK: 27 1
