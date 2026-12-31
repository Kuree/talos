// RUN: talos -O0 %s -o %t.o0 && %t.o0 | FileCheck %s
// RUN: talos -O3 %s -o %t.o3 && %t.o3 | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t.two && %t.two | FileCheck %s
// RUN: talos -O3 --vpi=full %s -o %t.full && %t.full | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// A static function whose return variable only its own next call can read does
// not publish state that other processes observe, so a net delay can call it
// (IEEE 1800-2023 13.4.1, 13.4.2, 28.16).
// CHECK: 0
// CHECK-NEXT: 0
// CHECK-NEXT: 1

`timescale 1ns/1ns
module top;
  int n = 2;
  bit src;
  function int latency(input int x);
    if (x > 0) return x;
    return latency;
  endfunction
  wire #(latency(n)) y;
  assign y = src;
  initial begin
    #4 $display("%b", y);
    #1 src = 1;
    #1 $display("%b", y);
    #2 $display("%b", y);
  end
endmodule
