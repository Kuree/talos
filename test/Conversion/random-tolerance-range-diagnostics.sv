// RUN: not talos -emit-sim %s 2>&1 | FileCheck %s
// RUN: not talos -DSTATE -emit-sim %s 2>&1 | FileCheck %s
// RUN: not talos -DDIST -emit-sim %s 2>&1 | FileCheck %s
// RUN: not talos -DFUNCTION -emit-sim %s 2>&1 | FileCheck %s

// The solver has no tolerance ranges (IEEE 1800-2023 11.4.13, 18.5.3).
// CHECK: error: a tolerance range is not supported in a constraint
module top;
  class Values;
    rand bit [3:0] x;
    bit [3:0] k = 5;
    function bit near(bit [3:0] value);
      return value inside {[5 +/- 1]};
    endfunction
`ifdef STATE
    constraint c { if (k inside {[5 +/- 1]}) x == 3; }
`elsif DIST
    constraint c { x dist {[4'd9 +/- 4'd2] := 1}; }
`elsif FUNCTION
    constraint c { near(x); }
`else
    constraint c { x inside {[k +%- 20]}; }
`endif
  endclass
  Values v = new;
  initial void'(v.randomize());
endmodule
