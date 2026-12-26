// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// IEEE 1800-2023 9.6.2, 14.15. Disabling arm ends the wait in both
// activations. Each then executes the same @ with a new, distinct index.
module top;
  bit clk;
  bit [1:0] data;
  int first, second;
  clocking cb @(posedge clk);
    input data;
  endclocking

  task automatic watch(input integer idx, ref int seen);
    repeat (2) begin
      begin : arm
        @(posedge cb.data[idx]);
        seen = $time;
      end
      idx = !idx;
    end
  endtask

  always #5 clk = !clk;
  initial begin
    #6;
    fork
      watch(1, first);
      watch(0, second);
    join
  end
  initial begin
    #8 disable watch.arm;
    #4 data = 1;
    #10 data = 3;
    #5 $display("first=%0d second=%0d", first, second);
    $finish;
  end
  // CHECK: first=15 second=25
endmodule
