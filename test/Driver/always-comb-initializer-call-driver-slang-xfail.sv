// XFAIL: *
// RUN: %talos -emit-slang %s -o /dev/null

// IEEE 1800-2023 9.2.2.2: no other process may assign a variable that an
// always_comb assigns. Slang v12.2 takes the call in an initializer of an
// automatic variable of the block for a second process, although the same call
// in an assignment is accepted.
module top(input logic [3:0] d, output logic [3:0] q);
  logic [3:0] acc;
  function automatic logic [3:0] bump();
    acc = d + 1;
    return acc;
  endfunction
  always_comb begin
    automatic logic [3:0] t = bump();
    q = t;
  end
endmodule
