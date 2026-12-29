// RUN: not talos -emit-sim -DCLASS %s -o /dev/null 2>&1 | FileCheck %s --check-prefix=CLASS
// RUN: not talos -emit-sim -DNESTED %s -o /dev/null 2>&1 | FileCheck %s --check-prefix=NESTED
// RUN: not talos -emit-sim -DSCOPE %s -o /dev/null 2>&1 | FileCheck %s --check-prefix=SCOPE

// A function in a constraint shall have no side effects (IEEE 1800-2023
// 18.5.11). An imported function promises that only when it is pure (35.5.2).
module top;
  import "DPI-C" function int limit(int n);
  import "DPI-C" context function int relay();
  int v;
  class C;
    rand int n;
`ifdef CLASS
    // CLASS: [[# @LINE + 1]]:{{[0-9]+}}): error: constraint calls non-pure DPI function 'limit'; declare the import 'pure' if it has no side effects
    constraint c { n == limit(3); }
`elsif NESTED
    // NESTED: [[# @LINE + 1]]:{{[0-9]+}}): error: constraint calls non-pure DPI function 'relay'; declare the import 'pure' if it has no side effects
    function automatic int read_top(); return relay(); endfunction
    constraint c { n == read_top(); }
`endif
  endclass
  C obj = new;
  initial begin
    void'(obj.randomize());
`ifdef SCOPE
    // SCOPE: [[# @LINE + 1]]:{{[0-9]+}}): error: constraint calls non-pure DPI function 'limit'; declare the import 'pure' if it has no side effects
    void'(std::randomize(v) with { v == limit(3); });
`endif
  end
endmodule
