// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t && %t | FileCheck %s

// Active precedes NBA regardless of statement order (4.4.2, 4.9.4).
// Without a matching path both changes are visible. With a matching path
// the pulse has zero width and is rejected. A future NBA still takes effect.
// CHECK: 5 1
// CHECK-NEXT: 5 0
// CHECK-NEXT: 20 1
// CHECK-NEXT: 28 0
// CHECK-NEXT: done

module dut(input wire a, b, d, output logic y = 0);
  always @(posedge b) begin y <= 0; y = d; end
  always @(posedge a) begin y <= #(b ? 0 : 10) 0; y = d; end
  specify (posedge a => (y : d)) = 2; endspecify
endmodule

module top;
  bit a, b;
  wire y;
  dut u(a, b, 1'b1, y);
  always @(y) if ($time) $display("%0d %b", $time, y);
  initial begin
    #5 b = 1;
    #5 a = 1;
    #5 {a, b} = 0;
    #3 a = 1;
    #12 $display("done");
  end
endmodule
