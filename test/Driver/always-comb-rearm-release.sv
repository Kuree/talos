// RUN: talos -O3 %s -o %t.native && %t.native | FileCheck %s
// RUN: talos -O3 --debug-check-wakeups %s -o %t.check && %t.check | FileCheck %s

// Release leaves value at zero. The pulse on x after release must restore it
// before the next Inactive iteration (IEEE 1800-2023 4.4.2, 10.6.2).
// CHECK: missed 0
module top;
  bit [7:0] x, y, result, value, base = 3, alt = 5;
  bit tick, active;
  int missed;
  always_comb begin
    x = base;
    if (active) x = alt;
    result = tick ? y : base;
  end
  always_comb begin
    y = base;
    if (x == 99) y = alt;
    value = x ? alt : base;
  end
  initial begin
    #1 active = 1;
    #1 repeat (100) begin
      force value = 0;
      #0 release value;
      #0 tick = !tick;
      #0 if (value != 5) missed++;
    end
    $display("missed %0d", missed);
    $finish(0);
  end
endmodule
