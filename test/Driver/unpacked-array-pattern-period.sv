// RUN: talos -O0 -emit-sim %s | FileCheck %s --check-prefix=SIM
// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos -O0 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// IEEE 1800-2023 10.9.1. A repeated group fills the array in declaration
// order. Preserve one group, including the unknown plane and element padding.
// SIM: simulation.aggregate.construct
// SIM: simulation.aggregate.splat
// CHECK: 11 22 33 11 33
// CHECK-NEXT: 10z 01x 10z 01x

module top;
  int a[768];
  logic [2:0] b[129:0];
  int i = 766;
  initial begin
    a = '{256{11, 22, 33}};
    b = '{65{3'b10z, 3'b01x}};
    #1;
    $display("%0d %0d %0d %0d %0d", a[0], a[i], a[2], a[3], a[767]);
    $display("%b %b %b %b", b[129], b[128], b[1], b[0]);
  end
endmodule
