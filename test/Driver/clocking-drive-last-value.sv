// RUN: talos -O3 --vpi=off %s -o %t.exe
// RUN: %t.exe | FileCheck %s

// IEEE 1800-2023 4.6(b), 14.16.2: a class-handle and a string clockvar are
// each driven twice in one slot, and processes wait on both. Each output is
// driven once, with the value of its last drive, whatever the symbol names
// of the helpers that carry the drives.
module clocking_drive_last_value;
  class C;
    int x;
    function new(int y);
      x = y;
    endfunction
  endclass
  logic clk = 0;
  C c;
  string s;
  int changes = 0, schanges = 0;
  always #5 clk = ~clk;
  default clocking cb @(posedge clk);
    output c, s;
  endclocking
  always @(c) changes++;
  always @(s) schanges++;
  initial begin
    ##2;
    cb.c <= new(1);
    cb.c <= new(2);
    cb.s <= "first";
    cb.s <= "second";
    ##2;
    $display("c=%0d changes=%0d s=%s schanges=%0d", c.x, changes, s, schanges);
    $finish;
  end
endmodule

// CHECK: c=2 changes=1 s=second schanges=1
