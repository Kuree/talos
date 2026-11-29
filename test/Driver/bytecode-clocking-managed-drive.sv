// RUN: talos -O0 --execution-tier=bytecode %s -o %t.exe
// RUN: %t.exe | FileCheck %s

// IEEE 1800-2023 14.3, 14.16, 14.16.2: a clocking signal is any net or
// variable. The design bytecode carries a synchronous drive of a string or a
// class handle like an ordinary NBA of one, and of two drives of one output
// in a slot only the last is driven.
module bytecode_clocking_managed_drive;
  class C;
    int x;
    function new(int y);
      x = y;
    endfunction
  endclass
  logic clk = 0;
  C c;
  string s;
  always #5 clk = ~clk;
  default clocking cb @(posedge clk);
    output c, s;
  endclocking
  initial begin
    ##2;
    cb.c <= new(4);
    cb.c <= new(3);
    cb.s <= "a";
    cb.s <= "b";
    ##2;
    $display("c=%0d s=%s", c.x, s);
    $finish;
  end
endmodule

// CHECK: c=3 s=b
