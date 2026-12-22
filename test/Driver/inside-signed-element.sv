// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// An element of an array in the set of an inside operator extends its sign when
// it and the other operands are signed, as in an equality (IEEE 1800-2023
// 11.4.13, 11.8.2).
module top;
  byte queue[$] = '{-3}, fixed[1] = '{-3};
  logic signed [7:0] wild[] = '{8'sb1111_110x};
  int y = -3;
  int unsigned u = 253;
  initial begin
    // CHECK: signed 111
    $display("signed %b%b%b", y inside {queue}, y inside {fixed},
             y inside {wild});
    y = 253;
    // CHECK: positive 000
    $display("positive %b%b%b", y inside {queue}, y inside {fixed},
             y inside {wild});
    // An unsigned operand makes the comparison unsigned.
    // CHECK: unsigned 111
    $display("unsigned %b%b%b", u inside {queue}, u inside {fixed},
             u inside {wild});
  end
endmodule
