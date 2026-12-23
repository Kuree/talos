// RUN: talos -O3 --execution-tier=native %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 23.3.3.1, 23.3.3.3: an input port that the instance also
// drives, here through the inout port of a child, is an inout port only where
// it is connected to a net. Where it is connected to a variable or another
// expression it keeps the continuous assignment of an input port, and the
// child's drivers join it on the net of the port.
module child (inout wire net);
  always @(posedge net) $display("%0t %m posedge", $time);
endmodule

module parent (input net);
  child inner(net);
endmodule

module driven (input net);
  assign net = 0;
  always @(net) $display("%0t %m %b", $time, net);
endmodule

module top;
  logic clock = 0;
  wire bidirectional;
  assign bidirectional = clock;
  parent variable(clock);
  parent expression(!clock);
  parent net(bidirectional);
  driven fight(clock);
  initial begin
    #5 clock = 1;
    #5 clock = 0;
    #5 $finish(0);
  end
endmodule

// CHECK-DAG: {{^}}5 top.variable.inner posedge
// CHECK-DAG: {{^}}5 top.net.inner posedge
// CHECK-DAG: {{^}}5 top.fight x
// CHECK-DAG: {{^}}10 top.expression.inner posedge
// CHECK-DAG: {{^}}10 top.fight 0
