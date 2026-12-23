// $ as the value of a parameter without a type (IEEE 1800-2023 6.20.7), in a
// module, an interface, a package and a generate block.
// RUN: talos -O3 %s -o %t.exe
// RUN: %t.exe | FileCheck %s
// RUN: talos --vpi=full %s -o %t.vpi.exe
// RUN: %t.vpi.exe | FileCheck %s

package p;
  parameter LIMIT = $;
endpackage

interface quiet #(parameter max = $);
  if ($isunbounded(max)) initial $display("interface unbounded");
  else initial $display("interface %0d", max);
endinterface

module child #(parameter P = $, parameter Q = P);
  logic clk = 0, a = 1, b = 0;
  if (1) begin : block
    localparam L = $;
  end
  initial begin
    #1 $display("parameters %0d %0d %0d %0d", $isunbounded(P), $isunbounded(Q),
                $isunbounded(p::LIMIT), $isunbounded(block.L));
    #1 clk = 1;
    #1 begin clk = 0; a = 0; end
    #1 clk = 1;
    #1 begin clk = 0; b = 1; end
    #1 clk = 1;
    #1 $finish(0);
  end
  assert property (@(posedge clk) a |-> ##[1:P] b)
    $display("%0t pass", $time);
endmodule

module top;
  quiet q();
  quiet #(.max(4)) r();
  child c();
endmodule

// CHECK-DAG: interface unbounded
// CHECK-DAG: interface 4
// CHECK: parameters 1 1 1 1
// CHECK: 6 pass
