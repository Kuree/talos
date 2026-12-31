// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s

// A declaration initializer can change the counter before the first test
// or in the body. Bits skipped on the second call still hold ones
// (IEEE 1800-2023 12.7.1, 13.4.2, 13.5.2).
module top;
  function automatic int advance(ref int k, input bit skip);
    k += skip;
    return k;
  endfunction

  function void fill(bit skip, output bit [7:0] a, b, c);
    automatic int i = 0;
    automatic int start = (i = skip);
    for (; i < 8; i++) a[i] = !skip;
    for (int j = 0, k = (j = skip ? 2 : 0); j < 8; j++) b[j] = !skip;
    for (int n = 0; n < 8; n++) begin
      automatic int v = advance(n, skip);
      c[n] = !skip;
    end
  endfunction

  bit [7:0] a, b, c, d, e, f;
  initial begin
    fill(0, a, b, c);
    fill(1, d, e, f);
    $display("%h %h %h / %h %h %h", a, b, c, d, e, f);
    // CHECK: ff ff ff / 01 03 55
  end
endmodule
