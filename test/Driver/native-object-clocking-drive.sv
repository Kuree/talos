// RUN: talos -O3 --vpi=off %s -o %t.exe
// RUN: env TALOS_RT_GC_THRESHOLD=1 %t.exe | FileCheck %s

// IEEE 1800-2023 14.16.2: of two synchronous drives of one clocking output
// maturing in the same Re-NBA region, only the last value is driven. For a
// class handle the earlier drive takes the later drive's object, which its
// queued record then keeps reachable (4.9.4, 8.29). Here the last drive
// restores the current object, so the handle never changes.
module native_object_clocking_drive;
  class C;
    int x;
    function new(int y);
      x = y;
    endfunction
  endclass
  logic clk = 0;
  C c, keep;
  int changes = 0, start = 0;
  always #5 clk = ~clk;
  default clocking cb @(posedge clk);
    output c;
  endclocking
  always @(c) changes++;
  initial begin
    keep = new(7);
    c = keep;
    ##2;
    start = changes;
    cb.c <= new(2);
    cb.c <= keep;
    ##2;
    $display("c=%0d same=%0d changes=%0d", c.x, c == keep, changes - start);
    $finish;
  end
endmodule

// CHECK: c=7 same=1 changes=0
