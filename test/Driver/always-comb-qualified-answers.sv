// RUN: talos -O3 --vpi=full %s -o %t && %t | FileCheck %s

// A rise of x selects just one writer. Their assignments alternate if
// each one waits again before the next rise. They may both still be
// running when the third rise occurs (IEEE 1800-2023 4.7, 9.4.2).
// CHECK: 0 0
module top;
  bit start, enable, x, y, g, result;
  always_comb begin
    automatic bit first;
    first = g;
    x = 0;
    if (start) x = 1;
    result = first ^ y;
  end
  always_comb begin
    y = 0;
    if (enable & x) y = 1;
  end
  always @(posedge x iff g) g = 0;
  always @(posedge x iff !g) g = 1;
  initial begin
    #1 start = 1;
    #1 $display("%b %b", result, g);
    $finish(0);
  end
endmodule
