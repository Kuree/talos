// The wait of always @* watches each object that the statement can select. The
// objects of a chain of handles are loaded once for each way to select them,
// 2 + 4 + 8 fields, and not again for each object behind them; the statement has
// 7 loads (IEEE 1800-2023 9.4.2.2).
// RUN: talos -O0 --vpi=off -emit-sim %s -o - | FileCheck %s --check-prefix=SIM
// RUN: talos -O3 %s -o %t.exe
// RUN: %t.exe | FileCheck %s
// SIM-COUNT-21: = simulation.managed.load
// SIM-NOT: = simulation.managed.load

class node;
  node l, r;
  int v;
  function new; l = this; r = this; endfunction
endclass

module top;
  node root = new;
  bit s[3];
  int y;
  always @* begin
    automatic node n0 = root;
    automatic node n1;
    automatic node n2;
    automatic node n3;
    if (s[0]) n1 = n0.l; else n1 = n0.r;
    if (s[1]) n2 = n1.l; else n2 = n1.r;
    if (s[2]) n3 = n2.l; else n3 = n2.r;
    y = n3.v;
  end
  initial begin
    #1 root.v = 5;
    // CHECK: 5
    #1 $display("%0d", y);
    $finish(0);
  end
endmodule
