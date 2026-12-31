// RUN: not talos -O0 %s -o %t 2>&1 | FileCheck %s

// A resolution function must have no side effects (6.6.7), even through
// a handle selected by a virtual interface.
class Box;
  int value;
endclass

interface Bus;
  Box obj = new;
endinterface

module top;
  Bus bus();
  virtual Bus sel = bus;
  function automatic int resolve(input int drivers[]);
    sel.obj.value = 1;
    return drivers[0];
  endfunction
  nettype int resolved with resolve;
  resolved x;
  assign x = 1;
  // CHECK: error: user-defined net resolution function 'top.resolve' preserves state or has side effects through design storage
endmodule
