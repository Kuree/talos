// RUN: not talos -emit-sim %s -o %t 2>&1 | FileCheck %s

// Each call binds its own ref (13.5.2). The second one reaches state.
module top;
  int state, lag = 1;
  wire src = 1'b1, y;
  function automatic void put(ref int dst);
    dst = lag;
  endfunction
  function automatic void forward(ref int value);
    put(value);
  endfunction
  function automatic int setting();
    int tmp;
    forward(tmp);
    forward(state);
    return tmp;
  endfunction
  // CHECK: error: MOS delay function writes shared variable 'state'
  nmos #(setting()) sw(y, src, 1'b1);
endmodule
