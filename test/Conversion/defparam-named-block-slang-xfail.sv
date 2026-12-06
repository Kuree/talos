// XFAIL: *
// IEEE 1800-2023 23.10.2 (lrm-2023.txt:50442–50444): defparam may directly redefine a parameter declared in a named block.
// Slang 12.2.0+0 reports that P is a localparam and cannot be a defparam target.
// RUN: talos --std=1800-2023 -emit-slang %s -o %t

module top;
  initial begin : worker
    parameter int P = 1;
    if (P != 5) $fatal;
  end
  defparam worker.P = 5;
endmodule
