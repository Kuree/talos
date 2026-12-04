// RUN: not talos --vpi=full -emit-sim %s -o /dev/null 2>&1 | FileCheck %s

module top;
  initial begin : blk
    automatic int x = 9;
    fork
      $t(x);
    join
  end
endmodule

// CHECK: error: automatic variable 'top.blk.x' in an argument of user-defined system task '$t' is outside the calling activation
