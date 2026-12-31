// RUN: talos %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// An assertion samples the handle of a virtual interface like any other
// variable: a write in the time step of the tick comes too late (IEEE
// 1800-2023 16.5.1, 25.9).
interface ifc;
endinterface
module top;
  ifc a();
  virtual ifc object;
  bit clk;

  assert property (@(posedge clk) object == null)
    $display("%0t null", $time);
  else
    $display("%0t set", $time);
  initial begin
    #1 object = a;
    clk = 1;
    #1 clk = 0;
    #1 clk = 1;
    #1 clk = 0;
    #1 clk = 1;
  end
endmodule

// CHECK: 1 null
// CHECK: 3 set
// CHECK: 5 set
