// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 8.11, 9.4.4, 9.4.5, 14.15. Both waits arm on bit 1.
// The sequence endpoint expires and the receiver changes before bit 0 rises.
module top;
  bit clk, req = 1;
  bit [1:0] data, result;
  clocking cb @(posedge clk);
    input data;
  endclocking
  sequence s;
    @(posedge clk) req;
  endsequence

  class Watcher;
    int idx = 1;
    static function int pick(Watcher w);
      return w.idx;
    endfunction
    task arm();
      fork
        begin
          @(posedge cb.data[pick(this)]);
          result[1] = 1;
        end
      join
    endtask
  endclass

  always #5 clk = !clk;
  initial begin
    Watcher w;
    w = new;
    @(s);
    result[0] <= @(posedge cb.data[s.triggered]) 1;
    fork
      w.arm();
    join_none
    #1 w.idx = 0;
    #4 req = 0;
    data[0] = 1;
    #6 $display("early=%b", result);
    #4 data[1] = 1;
    #6 $display("late=%b", result);
    $finish;
  end
  // CHECK: early=00
  // CHECK-NEXT: late=11
endmodule
