// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --vpi=full %s -o %t.full && %t.full | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// Each specialization in each interface instance has its own static
// property, even if the classes share a name (8.9, 25.9).
interface Bus;
  class Cell #(int W);
    static bit [W-1:0] total;
    bit [W-1:0] x;
  endclass
  Cell#(2) a = new;
  Cell#(10) b = new;
endinterface
module top;
  Bus first(), second();
  virtual Bus v;
  initial begin
    v = second;
    v.a.x = 2;
    v.b.x = 258;
    v.a.total = v.a.x;
    v.b.total = v.b.x;
    v.a.total++;
    v.b.total++;
    $display("%0d %0d %0d %0d", second.a.total, second.b.total,
             first.a.total, first.b.total);
  end
endmodule
// CHECK: 3 259 0 0
