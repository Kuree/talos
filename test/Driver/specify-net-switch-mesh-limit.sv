// RUN: talos -O1 %s -o %t.native
// RUN: not %t.native 2>&1 | FileCheck %s
// RUN: talos -O1 --execution-tier=bytecode %s -o %t.bc
// RUN: not %t.bc 2>&1 | FileCheck %s
// RUN: talos -O1 --execution-tier=bytecode -GINIT_Z=1 %s -o %t.bc.store
// RUN: not %t.bc.store 2>&1 | FileCheck %s
// RUN: talos -O1 -GN=5 %s -o %t.small
// RUN: %t.small 2>&1 | FileCheck %s --check-prefix=SMALL

// A drive counts once for each route over nets with a delay by which it reaches
// a net (IEEE 1800-2023 28.8, 30.6). The number of routes through a mesh has no
// useful bound, so the simulation ends with an error where there are too many.
// A switch with an unknown control can conduct and counts.
// CHECK-NOT: done
// CHECK: error: net 'top.{{.*}}' is reached by too many routes through switches with delays (status 6)
// CHECK-NOT: done
// SMALL: done 11111

`timescale 1ns/1ns
module cell_ (inout wire a, inout wire y, input wire e);
  tranif1 (y, a, e);
  specify
    (a, e *> y) = 3;
    (y, e *> a) = 4;
  endspecify
endmodule
module top #(int N = 11, bit INIT_Z = 0);
  logic v = INIT_Z ? 1'bz : 1'b0;
  wire [N-1:0] n;
  assign n[0] = v;
  for (genvar i = 0; i < N; i++)
    for (genvar j = i + 1; j < N; j++) begin : g
      cell_ u (n[i], n[j], 1'b1);
    end
  initial begin
    #50 v = 1;
    #50 $display("done %b", n);
    $finish(0);
  end
endmodule
