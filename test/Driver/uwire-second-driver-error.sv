// RUN: not talos %s -o %t 2>&1 | FileCheck %s

// IEEE 1800-2023 6.6.2: a uwire net has one driver. The net merges with the net
// of the output port (23.3.3.7), which has two. The error names the uwire net
// and both drivers, and does not print the module.

module Two(output wire x, input logic a, b);
  assign x = a;
  assign x = b;
endmodule

module top;
  logic a, b;
  uwire u;
  Two two(u, a, b);
endmodule

// CHECK-NOT: see current operation
// CHECK: uwire-second-driver-error.sv":9:{{.*}}error: 'uwire' net 'top.u' cannot have multiple drivers
// CHECK-NEXT: uwire-second-driver-error.sv":8:{{.*}}note: also driven here
// CHECK-NOT: see current operation
