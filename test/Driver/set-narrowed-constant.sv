// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// A constant that a cast or an argument of a function makes narrower loses its
// high bits (IEEE 1800-2023 6.24.1, 10.7, 13.5) also as a member of a set.
module top;
  bit [2:0] three = 3'b101;
  bit [15:0] w = 16'hc278;
  int n;

  function automatic bit same(bit signed [15:0] u);
    return u inside {u};
  endfunction
  function automatic bit [15:0] low(bit [15:0] u);
    return u;
  endfunction

  class Values;
    rand bit signed [2:0] z;
    rand bit [15:0] y;
    constraint holds { same(1041285752) inside {z}; }
    constraint bits { y inside {low(1041285752)}; }
  endclass
  Values v = new;

  initial begin
    // CHECK: cast 1 0 1 0 1 0
    $write("cast %b", three inside {3'(1041285757)});
    three = 3'b100;
    $write(" %b", three inside {3'(1041285757)});
    $write(" %b %b", w inside {16'(shortint'(1041285752))},
           w inside {shortint'(1041285753)});
    // The sign of the narrower value extends.
    n = -15752;
    $write(" %b", n inside {shortint'(1041285752)});
    n = 32'hc278;
    $display(" %b", n inside {shortint'(1041285752)});
    // CHECK: case 1
    case (w) inside
      16'(1041285752): $display("case 1");
      default: $display("case 0");
    endcase
    // CHECK: constraint 1 1 c278
    $display("constraint %0d %0d %h", v.randomize(), v.z, v.y);
  end
endmodule
