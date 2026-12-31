// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// A release through either name of a ref port finds the same driver (10.6.2).
`timescale 1ns/1ns
module child(ref int a, b);
  initial assign b = 2 + $time;
  initial begin
    #2 force a = 99;
    #3 release a;
  end
endmodule

module top;
  int x, y;
  child u(x, y);
  assign x = 1 + $time;
  wire [7:0] n = $time;
  int z;
  initial begin
    #2 force n = 99;
    force z = 13;
    #3 release n;
    release z;
    $display("net %0d held %0d", n, z);
  end
  initial begin
    #2 force y = 99;
    #1 $display("%0d %0d", x, y);
    #2 release y;
    #1 $display("%0d %0d", x, y);
  end
endmodule

// CHECK: 99 99
// CHECK-NEXT: net 0 held 13
// CHECK-NEXT: 6 7
