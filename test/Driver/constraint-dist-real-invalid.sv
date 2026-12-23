// RUN: not talos %s -o %t 2>&1 | FileCheck %s

// CHECK: error: dist on a real value is not supported yet
module top;
  class W;
    rand real r;
    constraint a { r dist {[3.2:3.4] :/ 13, [4.5:5.5] :/ 7}; }
  endclass
  W w = new;
  initial $display("%0d", w.randomize());
endmodule
