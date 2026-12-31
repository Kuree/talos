// RUN: talos --std=1800-2023 -O0 %s -o %t.o0
// RUN: %t.o0 | FileCheck %s
// RUN: talos --std=1800-2023 -O3 %s -o %t.o3
// RUN: %t.o3 | FileCheck %s
// RUN: talos --std=1800-2023 -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// IEEE 1800-2023 16.5.1, 16.9.3. The string at the declaration supplies
// missing ticks. Each stored value must remain reachable after replacement.
module top;
  bit c;
  string text = "old";
  always #2 c = !c;
  always @(posedge c)
    $display("%s %s", $past(text), $past(text, 2));
  initial begin
    #1 text = "first";
    #3 text = "next";
    #3 text = "last";
    #8 $finish(0);
  end
endmodule
// CHECK: old old
// CHECK-NEXT: first old
// CHECK-NEXT: next first
// CHECK-NEXT: last next
