// RUN: talos -O0 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t && %t | FileCheck %s

// An automatic array lives as long as a reference to one of its elements
// (IEEE 1800-2023 6.21, 7.8.7, 13.5.2).
// CHECK: 7
module top;
  function automatic int see(const ref int v);
    return v + 7;
  endfunction
  initial begin
    automatic int map[int];
    automatic int result = see(map[3]);
    $display("%0d", result);
  end
endmodule
