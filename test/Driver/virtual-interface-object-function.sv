// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: not --status=19 %t +null 2>&1 | FileCheck %s --check-prefix=NULL
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

interface Bus;
  class Cell;
    int x;
    function int add(int y); return x + y; endfunction
  endclass
  Cell o = new;
endinterface
module top;
  Bus a(), b();
  virtual Bus v;
  int calls, result;
  initial begin
    a.o.x = 10;
    b.o.x = 20;
    if (!$test$plusargs("null")) v = b;
    result = v.o.add(++calls);
    $display("%0d %0d", result, calls);
    v = a;
    result = v.o.add(++calls);
    $display("%0d %0d", result, calls);
  end
endmodule
// CHECK: 21 1
// CHECK-NEXT: 12 2
// NULL: virtual interface member access used a null or invalid handle.
