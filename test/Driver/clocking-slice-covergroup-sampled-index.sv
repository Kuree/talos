// RUN: talos --two-state --execution-tier=bytecode %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 14.13, 14.15, 19.3. The fork registers the group when
// the sampled index is still 1. Both the raw index and the next sample
// select bit 0, which rises one clock too soon.
module top;
  bit clk, idx = 1, active = 1;
  bit [1:0] data;
  int calls;
  clocking cb @(posedge clk);
    input data, idx;
  endclocking

  function automatic bit pick(bit sampled);
    calls++;
    return sampled;
  endfunction

  covergroup cg @(posedge cb.data[pick(cb.idx)]);
    cp: coverpoint active { bins hit = {1}; }
  endgroup
  cg inst;

  always #5 clk = !clk;
  initial begin
    #6 idx = 0;
    fork
      inst = new;
    join
    #4 data[0] = 1;
    #6 $display("early=%0.1f", inst.cp.get_inst_coverage());
    #4 data[1] = 1;
    #6 $display("late=%0.1f calls=%0d", inst.cp.get_inst_coverage(), calls);
    $finish;
  end
  // CHECK: early=0.0
  // CHECK-NEXT: late=100.0 calls=1
endmodule
