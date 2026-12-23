// RUN: not talos -O0 --execution-tier=bytecode %s -o %t 2>&1 | FileCheck %s

// A property that is too large to execute is refused with the limit it exceeds,
// and quickly: two nested ranges of this size have too many states to compute
// (IEEE 1800-2023 16.7).
module top;
  bit clk, a, b, c;
  // CHECK: sva-delay-range-limit-error.sv":[[#@LINE+1]]:{{[0-9]+}}): error: this property is too large to execute, as its states take too long to compute
  assert property (@(posedge clk) not (a ##[1:400] (b ##[1:400] c)));
  // CHECK: [[#@LINE+1]]:{{[0-9]+}}): error: this property is too large to execute, as it needs 601 states and the limit is 256
  assert property (@(posedge clk) not (a ##600 b));
  // CHECK: [[#@LINE+1]]:{{[0-9]+}}): error: a delay of more than 1024 ticks in this property is not supported
  assert property (@(posedge clk) not (a ##2000 b));
endmodule
