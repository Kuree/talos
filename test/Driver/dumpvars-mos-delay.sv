// RUN: mkdir -p %t && cd %t && talos %s -o sim && ./sim | FileCheck %s
// RUN: FileCheck %s --check-prefix=VCD --input-file=%t/mos.vcd

// A dump observes the delay function's result and its argument (21.7.1.2).
`timescale 1ns/1ns
module top;
  bit d;
  int k = 1;
  function int lag(int n);
    return n + 1;
  endfunction
  wire src = d, y;
  nmos #(lag(k)) g(y, src, 1'b1);
  initial begin
    $dumpfile("mos.vcd");
    $dumpvars;
    #5 d = 1;
    #3 k = 2;
    #2 d = 0;
    #4;
  end
  always @(y) if ($time >= 5) $display("%0d %b", $time, y);
endmodule
// CHECK: 7 1
// CHECK-NEXT: 13 0
// VCD-DAG: $var integer 32 [[R:[^ ]+]] lag.lag [31:0]
// VCD-DAG: $var integer 32 [[N:[^ ]+]] lag.n [31:0]
// VCD: #10
// VCD-DAG: b11 [[R]]
// VCD-DAG: b10 [[N]]
