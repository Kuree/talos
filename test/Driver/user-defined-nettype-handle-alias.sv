// RUN: not talos -O3 -DALIAS %s -o %t.a 2>&1 | FileCheck %s
// RUN: not talos -O3 -DFORMAL %s -o %t.f 2>&1 | FileCheck %s
// RUN: not talos -O3 -DTHIS %s -o %t.t 2>&1 | FileCheck %s
// RUN: not talos -O3 -DIMPLICIT %s -o %t.i 2>&1 | FileCheck %s
// RUN: not talos -O3 -DRETURNED %s -o %t.r 2>&1 | FileCheck %s
// RUN: not talos -O3 -DREBOUND %s -o %t.b 2>&1 | FileCheck %s
// RUN: talos -O3 %s -o %t && %t | FileCheck %s --check-prefix=LOCAL

// A local handle can still name an object outside the resolution
// function. Updating the object is a side effect (6.6.7).
class Box;
  int x;
  function void put(); this.x = 4; endfunction
  function void bump(); x++; endfunction
endclass

module top;
  Box h = new;
  function automatic Box get(); return h; endfunction
  function automatic void set(Box p); p.x = 4; endfunction
  function automatic int resolve(input int drivers[]);
`ifdef ALIAS
    Box tmp = h;
    tmp.x = 4;
`elsif FORMAL
    set(h);
`elsif THIS
    h.put();
`elsif IMPLICIT
    h.bump();
`elsif RETURNED
    get().x = 4;
`elsif REBOUND
    Box tmp = new;
    tmp = h;
    tmp.x = 4;
`else
    // Only the new object is updated. Reading h does not make it an alias.
    Box tmp = new;
    tmp.x = drivers[0] + h.x;
    return tmp.x;
`endif
    return drivers[0];
  endfunction
  nettype int resolved with resolve;
  resolved n;
  assign n = 7;
  initial #1 $display("resolved %0d", n);
  // LOCAL: resolved 7
  // CHECK: error: user-defined net resolution function 'top.resolve' preserves state or has side effects through design storage
endmodule
