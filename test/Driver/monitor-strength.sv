// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic %s -o %t.gen && %t.gen | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// IEEE 1800-2023 21.2.1.4, 21.2.3: %v prints the strength of a net, so a
// monitor displays when the strength changes and the value stays.
module top;
  bit enable;
  wire [1:0] w;
  assign (weak1, weak0) w = 2'b11;
  assign (strong1, strong0) w[1] = enable ? 1'b1 : 1'bz;
  initial begin
    $monitor("%0d %v %b", $time, w[1], w);
    #1 enable = 1;
    #1;
    #1 enable = 0;
    #1 enable = 1;
    enable = 0;
    #1 $finish(0);
  end
endmodule

// CHECK: {{^}}0 We1 11
// CHECK-NEXT: {{^}}1 St1 11
// CHECK-NEXT: {{^}}3 We1 11
// CHECK-NOT: {{^[0-9]}}
