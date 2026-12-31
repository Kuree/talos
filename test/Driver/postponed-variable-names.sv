// RUN: not talos -O3 -emit-sim %s -o %t 2>&1 | FileCheck %s --implicit-check-not="note:"

// The spelling of an identifier cannot turn it into random state.
// CHECK: error: function 'count' changes 'top.count.randcount' during $strobe
// CHECK: error: function 'next' changes 'top.next.saved_element_modes' during $strobe
module top;
  function int count();
    static int randcount;
    return ++randcount;
  endfunction
  function int next();
    static int saved_element_modes;
    return ++saved_element_modes;
  endfunction
  initial begin
    $strobe("%0d", count());
    $strobe("%0d", next());
  end
endmodule
