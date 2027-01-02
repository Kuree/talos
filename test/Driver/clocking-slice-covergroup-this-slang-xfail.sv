// XFAIL: *
// RUN: talos -emit-talos %s -o /dev/null

// IEEE 1800-2023 8.11 permits this in a covergroup embedded in a
// class. Slang diagnoses its use in the clocking event as outside a method.
module top;
  bit clk;
  bit [1:0] data;
  clocking cb @(posedge clk);
    input data;
  endclocking
  class Watcher;
    int idx;
    covergroup cg @(posedge cb.data[this.idx]);
      coverpoint idx;
    endgroup
  endclass
endmodule
