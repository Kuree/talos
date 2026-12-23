// RUN: not talos %s -o %t 2>&1 | FileCheck %s

// CHECK: error: items of the distribution of a real value that overlap are not supported yet
// CHECK: error: the items of the distribution of a real value must be constants
module top;
  class W;
    rand real r;
    constraint a { r dist {[3.0:4.0] :/ 13, 3.5 := 7}; }
  endclass
  class V;
    rand real r;
    real low = 1.0;
    constraint a { r dist {[low:2.0] :/ 13, 3.5 := 7}; }
  endclass
  W w = new;
  V v = new;
  initial $display("%0d %0d", w.randomize(), v.randomize());
endmodule
