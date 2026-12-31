// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --debug-check-wakeups %s -o %t && %t | FileCheck %s

// The later rise is redundant until a fall is inserted between the two
// rises. The last two assignments form a short pulse (30.7).
// CHECK: 8 1
// CHECK-NEXT: 18 0
// CHECK-NEXT: 28 1
// CHECK-NEXT: done

module dut(input wire a, d, output logic y = 0);
  task automatic send();
    y <= #23 d;
    y <= #3 d;
    y <= #13 0;
    y <= #31 d;
    y <= #30 0;
  endtask
  always @(posedge a) send();
  specify (posedge a => (y : d)) = 2; endspecify
endmodule

module top;
  bit a;
  wire y;
  dut u(a, 1'b1, y);
  always @(y) if ($time) $display("%0d %b", $time, y);
  initial begin
    #5 a = 1;
    #35 $display("done");
  end
endmodule
