// RUN: not talos --std=1800-2023 -emit-sim %s -o %t 2>&1 | FileCheck %s

// IEEE 1800-2023 10.4.2 (LRM lines 16139–16140) excludes
// dynamically sized array elements from NBA targets.
module top;
  logic [7:0] data[] = '{8'h11, 8'h22};

  initial {>>{data with [0 +: 2]}} <= #1 16'h3344;
endmodule

// CHECK: nonblocking streaming range selects a dynamically sized
