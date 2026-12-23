// RUN: not talos -O1 --execution-tier=bytecode --top=both %s -o %t 2>&1 | FileCheck %s
// RUN: not talos -O1 --execution-tier=bytecode --top=part %s -o %t 2>&1 | FileCheck %s

// The path delays every driver of its output in the module (IEEE 1800-2023
// 30.4.1). One that joins the output bit by bit would switch without a delay.
module inv(input a, output y);
  assign y = ~a;
endmodule
module both(input a, output y);
  inv child(~a, y);
  assign y = a;
  // CHECK: error: specify path to an output that an instance in the module drives through a connection to part of a net, or to an inout port, is not supported
  specify (a => y) = 3; endspecify
endmodule
module part(input a, output [1:0] y);
  inv child(~a, y[0]);
  assign y = a ? 2'bzz : 2'b00;
  specify (a *> y) = 3; endspecify
endmodule
