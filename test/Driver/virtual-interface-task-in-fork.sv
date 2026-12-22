// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O0 %s -o %t/native
// RUN: %t/native | FileCheck %s

// A task or function called through a virtual interface in a branch of a fork or
// in an event expression reads the nets of whichever instance the handle
// selects, not only of the first one (IEEE 1800-2023 9.3.2, 9.4.2, 25.9).
interface ifc(input bit clk, inout wire [3:0] n);
  clocking cb @(posedge clk);
    output n;
  endclocking
  task show(int k);
    $display("%m %0t %b %b %0d", $time, clk, n, k);
  endtask
  task drive(logic [3:0] k);
    cb.n <= k;
  endtask
  task tick(int k);
    @(posedge clk) $display("%m %0t %0d", $time, k);
  endtask
  function int sum(int k);
    return clk + n + k;
  endfunction
endinterface
module top;
  bit clk;
  wire [3:0] w0, w1;
  int hits;
  ifc i0(clk, w0), i1(clk, w1);
  virtual ifc vi = i0;
  always #5 clk = !clk;
  initial forever @(vi.sum(2)) hits++;
  initial begin
    fork
      vi.drive(3);
      begin i1.drive(9); end
    join
    #6;
    // CHECK: top.i0.show 6 1 0011 1
    // CHECK-NEXT: top.i1.show 6 1 1001 2
    fork
      begin
        vi.show(1);
        vi = i1;
        vi.show(2);
      end
    join
    // CHECK-NEXT: 110
    fork
      begin
        automatic int q = vi.sum(100);
        $display("%0d", q);
      end
    join
    // CHECK-NEXT: top.i1.tick 15 7
    // CHECK-NEXT: 0100 5
    fork
      begin
        fork vi.drive(4); vi.tick(7); join
        #1 $display("%b %0d", w1, vi.sum(0));
      end
    join
    // The sums are 2, 6, 12 after the handle changed, 11, 12 and 7.
    // CHECK-NEXT: 5
    #1 $display("%0d", hits);
    $finish(0);
  end
endmodule
