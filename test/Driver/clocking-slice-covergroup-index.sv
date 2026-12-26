// RUN: talos --execution-tier=bytecode %s -o %t.exe
// RUN: %t.exe | FileCheck %s

// The clocking event is armed when the covergroup is constructed.
// Its index must survive registration (IEEE 1800-2023 14.15, 19.3).
module top;
  bit clk, active = 1;
  bit [3:0] data = 4'b0100;
  int idx = 1;
  clocking cb @(posedge clk);
    input data;
  endclocking

  covergroup cg @(posedge cb.data[idx]);
    cp: coverpoint active { bins hit = {1}; }
  endgroup
  cg inst;

  always #5 clk = !clk;
  initial begin
    #6 inst = new;
    #1 idx = 2;
    #2 $display("between=%0.1f", inst.cp.get_inst_coverage());
    #3 data[1] = 1;
    #5 $display("after=%0.1f", inst.cp.get_inst_coverage());
    $finish(0);
  end
  // CHECK: between=0.0
  // CHECK-NEXT: after=100.0
endmodule
