// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

interface Bus;
  class Cell; int x; endclass
  Cell tab[int];
endinterface
module top;
  Bus a(), b();
  virtual Bus v;
  int i;
  initial begin
    a.tab[1] = new;
    b.tab[1] = new;
    v = b;
    v.tab[++i] = null;
    $display("%0d %0d %0d", i, a.tab[1] != null, b.tab[1] == null);
  end
endmodule
// CHECK: 1 1 1
