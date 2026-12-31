// RUN: talos --std=1800-2023 -O0 %s -o %t.o0
// RUN: %t.o0 | FileCheck %s
// RUN: talos --std=1800-2023 -O3 %s -o %t.o3
// RUN: %t.o3 | FileCheck %s
// RUN: talos --std=1800-2023 -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

module top;
  int q[$]='{5,6};
  initial begin
    q.push_back(1);
    $strobe("%0d", $sampled(q.size()));
    #2 q.push_back(1);
    $strobe("%0d", $sampled(q.size()));
    #3 $display("%0d",$sampled(q.size()));
  end
endmodule
// CHECK: 2
// CHECK-NEXT: 3
// CHECK-NEXT: 4
