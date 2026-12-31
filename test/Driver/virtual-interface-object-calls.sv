// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t && %t | FileCheck %s

// The selected instance supplies the receiver of both calls (25.9).
interface Bus;
  class Item;
    int x = 3;
    function void bump(); x += 4; endfunction
    function int read(); return x; endfunction
  endclass
  Item obj = new;
endinterface

module top;
  Bus a(), b();
  virtual Bus v[2];
  int calls, result;
  function automatic int index();
    calls++;
    return 1;
  endfunction
  initial begin
    v[0] = a;
    v[1] = b;
    v[index()].obj.bump();
    result = v[index()].obj.read();
    $display("%0d %0d %0d %0d", a.obj.x, b.obj.x, result, calls);
  end
endmodule
// CHECK: 3 7 7 2
