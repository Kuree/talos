// RUN: not talos -emit-sim %s -o %t 2>&1 | FileCheck %s

// A static function's argument keeps its value after the call (13.4.2).
module top;
  bit request;
  int lag = 2;
  wire src = request, y;
  function static int setting(input int d);
    d = d + 1;
    return d;
  endfunction
  // CHECK: error: the delay of a MOS switch can't call code that changes a variable
  nmos #(setting(lag)) sw(y, src, 1'b1);
endmodule
