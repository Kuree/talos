// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O0 %s -o %t/o0
// RUN: %t/o0 | FileCheck %s
// RUN: talos --execution-tier=native -O3 %s -o %t/o3
// RUN: %t/o3 | FileCheck %s

// A default setter, a replication and a few index setters of a large array
// (IEEE 1800-2023 10.9.1). The compile time does not grow with one conversion
// of the value for each element.
module top;
  logic [31:0] words[600000];
  logic [3:0] unknown[600000];
  int ones[600000], keyed[600000], down[599999:0];
  logic [3:0] grid[600][1000];
  logic clk = 0;
  always_ff @(posedge clk) words <= '{default: 7};
  initial begin
    #1;
    unknown = '{default: 'x};
    ones = '{default: '1};
    grid = '{default: 5};
    // CHECK: x x -1 -1 5
    $display("%h %h %0d %0d %0d", unknown[0], unknown[599999], ones[0],
             ones[599999], grid[599][999]);
    keyed = '{5: 4, 599999: 3, default: 9};
    down = '{5: 4, 599999: 3, default: 8};
    // CHECK-NEXT: 9 4 9 3
    $display("%0d %0d %0d %0d", keyed[4], keyed[5], keyed[6], keyed[599999]);
    // CHECK-NEXT: 8 4 8 3
    $display("%0d %0d %0d %0d", down[0], down[5], down[599998], down[599999]);
    unknown = '{600000{4'hc}};
    // CHECK-NEXT: c c
    $display("%h %h", unknown[0], unknown[599999]);
    clk = 1;
    #1;
    // CHECK-NEXT: 7 7
    $display("%0d %0d", words[0], words[599999]);
  end
endmodule
