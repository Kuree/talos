// XFAIL: *
// REQUIRES: compiled-sampler
// RUN: talos --std=1800-2023 --execution-tier=native %s -o %t
// RUN: %t | FileCheck %s

// Coupled foreach constraints at the existing array size are parked for 0.4.0.
// IEEE 1800-2023 18.4 and 18.5.7.1, lrm-2023.txt:34423–34426,35141–35157.
class C;
  rand bit value[];
  constraint ordered {
    foreach (value[i])
      if (i > 0) value[i] > value[i-1];
  }
endclass

module top;
  C c = new;
  bit result;
  initial begin
    c.value = '{1, 0};
    result = c.randomize();
    $display("result=%0b size=%0d values=%0d,%0d",
             result, c.value.size(), c.value[0], c.value[1]);
  end
endmodule

// CHECK: result=1 size=2 values=0,1
