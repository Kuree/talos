// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t
// RUN: %t | FileCheck %s

// Each use selects one key, including a read-modify-write (11.4.1).
interface Bus;
  class Cell;
    int x;
  endclass
  Cell map[int];
endinterface
module top;
  Bus a(), b();
  virtual Bus v;
  int calls, result;
  function automatic int key();
    return ++calls;
  endfunction
  initial begin
    v = b;
    for (int i = 1; i <= 3; i++) begin
      b.map[i] = new;
      b.map[i].x = 10 * i;
    end
    v.map[key()].x += 2;
    $display("%0d %0d %0d", calls, b.map[1].x, b.map[2].x);
    // CHECK: 1 12 20
    calls = 0;
    result = v.map[key()].x;
    $display("%0d %0d", calls, result);
    // CHECK-NEXT: 1 12
  end
endmodule
